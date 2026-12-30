// Fiber scheduler for arm64 macOS, with one scheduler per thread. A prototype.
//
// A team is the set of schedulers that serve one run. Once a fiber starts, it belongs to one scheduler
// for life, so only that thread touches its stack and timer. Threads share three things:
//   - the wait table, whose buckets each have a lock;
//   - each scheduler's inbox, where other threads leave the fibers they wake;
//   - in a shared run, each scheduler's `fresh` queue of fibers that have not started. A thread with
//     nothing to do takes some from another's queue. That is safe because they have no stack and no
//     per-thread state yet.
// No counter is written by every thread, because such a counter would slow all of them down.
// `body` is lent for the length of fib_run_part, which returns only when all its fibers have finished.
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <os/lock.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/event.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>
#define STACK (256 * 1024)
#define BUCKETS 1024
#define SLICES_PER_SECOND 1000
#define TEAMS 64
#define PARTS 64
#define MOST_STOLEN 32
// Wait keys for sockets have this bit set, then the scheduler's id. The other keys count up from 1.
#define SOCKET_KEY (1ull << 63)
#if __has_feature(thread_sanitizer)
#include <sanitizer/tsan_interface.h>
#define TSAN(x) x
#else
#define TSAN(x)
#endif
// Saves the callee-saved registers on the current stack, stores sp in *from, loads sp from to.
void fib_switch(void **from, void *to);
__asm__(".text\n.globl _fib_switch\n.p2align 2\n_fib_switch:\n"
  "sub sp, sp, #160\n"
  "stp x19, x20, [sp, #0]\nstp x21, x22, [sp, #16]\nstp x23, x24, [sp, #32]\nstp x25, x26, [sp, #48]\n"
  "stp x27, x28, [sp, #64]\nstp x29, x30, [sp, #80]\nstp d8, d9, [sp, #96]\nstp d10, d11, [sp, #112]\n"
  "stp d12, d13, [sp, #128]\nstp d14, d15, [sp, #144]\n"
  "mov x9, sp\nstr x9, [x0]\nmov sp, x1\n"
  "ldp x19, x20, [sp, #0]\nldp x21, x22, [sp, #16]\nldp x23, x24, [sp, #32]\nldp x25, x26, [sp, #48]\n"
  "ldp x27, x28, [sp, #64]\nldp x29, x30, [sp, #80]\nldp d8, d9, [sp, #96]\nldp d10, d11, [sp, #112]\n"
  "ldp d12, d13, [sp, #128]\nldp d14, d15, [sp, #144]\n"
  "add sp, sp, #160\nret\n");

typedef struct Sched Sched;
typedef struct Fiber {
  void *sp; struct Fiber *next; char *stack; Sched *home;
  uint64_t key, wake_at; uint32_t index, slot; int done, expired, fresh;
  TSAN(void *tsan;)
} Fiber;
typedef struct { Fiber *head, *tail; } Queue;
typedef struct {
  Sched *part[PARTS]; uint32_t parts; int used, shared;
  _Atomic uint32_t quiet; _Atomic int ended;
} Team;
struct Sched {
  Team *team; Fiber *current; void *sp; uint64_t id, last_start;
  void (*body)(uint32_t, void *); void *ctx;
  uint64_t arena; // Where the thread's next arena allocation would go when its part of the run began.
  Queue ready;
  Queue busy; // Fibers that used up a slice. They run when none is ready, and get at least half the time.
  uint64_t slice, slice_end, busy_end; int overran; // Times are in ticks().
  Fiber **timers; uint32_t timed, room; // A heap from slot 1, earliest `wake_at` first. A fiber's `slot` is 0 if it has no timer.
  int kq; uint64_t on_sockets; // `on_sockets` counts the fibers waiting for a socket.
  char *spare; // Stacks of finished fibers, linked through their first usable word.
  TSAN(void *tsan;)
  _Atomic uint32_t owned, calculating; // Fibers that started here, and those of them in `busy`. Others may read these.
  // CPUs share memory in lines of 128 bytes. Every spawn reads every thread's `asleep`, so that must not
  // share a line with anything a thread writes for each fiber, such as the two counters below.
  // Other threads use only these, and hold `lock` for all but a first look at `mail` and `asleep`.
  _Alignas(128) os_unfair_lock lock; Queue inbox; _Atomic int mail;
  _Atomic int asleep; int quiet; // `quiet`: only another thread can give this one something to do.
  // Written only by this thread, and read by one that looks for the end of the run.
  _Alignas(128) _Atomic uint64_t created, finished;
  // Fibers that have not started, in a ring from `oldest` to `newest`. Only this thread adds some. Any
  // thread can take some. All hold `fresh_lock`, except for a first look at `fresh_count`.
  _Alignas(128) os_unfair_lock fresh_lock; Fiber **fresh; uint32_t oldest, newest, ring; _Atomic uint32_t fresh_count;
  uint32_t takes;
};
typedef struct Lock { uint64_t key; void *owner; struct Lock *next; } Lock;
// `version` counts wakes, so a fiber can tell whether one came between its last try and its wait.
static struct { os_unfair_lock lock; _Atomic uint32_t version, count; Queue waiting; Lock *locks; } table[BUCKETS];
static Team teams[TEAMS]; static os_unfair_lock teams_lock = OS_UNFAIR_LOCK_INIT;
static _Thread_local Sched *S;
static _Atomic uint64_t next_key;

static uint64_t now(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
// The CPU's own time counter. Reading it needs no system call.
static uint64_t ticks(void) { uint64_t t; __asm__ volatile("mrs %0, cntvct_el0" : "=r"(t)); return t; }
static uint64_t ticks_per_second(void) { uint64_t t; __asm__("mrs %0, cntfrq_el0" : "=r"(t)); return t; }
static size_t page(void) { return sysconf(_SC_PAGESIZE); }
static void stop(const char *why) { fprintf(stderr, "fibers: %s\n", why); abort(); }
void fib_broken(void) { stop("a lock and its value do not match"); }
static void push(Queue *q, Fiber *f) { f->next = 0; if (q->tail) q->tail->next = f; else q->head = f; q->tail = f; }
static Fiber *pop(Queue *q) { Fiber *f = q->head; if (f && !(q->head = f->next)) q->tail = 0; return f; }

// Timers. Only a fiber's own thread uses them.
static void place(Fiber *f, uint32_t i) { S->timers[i] = f; f->slot = i; }
static void settle(Fiber *f, uint32_t i) {
  for (; i > 1 && S->timers[i / 2]->wake_at > f->wake_at; i /= 2) place(S->timers[i / 2], i);
  for (uint32_t c; (c = i * 2) <= S->timed; i = c) {
    if (c < S->timed && S->timers[c + 1]->wake_at < S->timers[c]->wake_at) c++;
    if (S->timers[c]->wake_at >= f->wake_at) break;
    place(S->timers[c], i);
  }
  place(f, i);
}
static void set_timer(Fiber *f, uint64_t at) { f->wake_at = at; settle(f, ++S->timed); }
static void clear_timer(Fiber *f) {
  if (!f->slot) return;
  uint32_t i = f->slot; Fiber *last = S->timers[S->timed--];
  f->slot = 0; if (last != f) settle(last, i);
}

// Switching.
// In fibers.blood. Blood keeps one arena position per thread. If a fiber paused with data in an arena, others
// on its thread could overwrite that data. An arena that is still empty is not noticed, and does no harm:
// another fiber has to pause with data in its own arena before anything is overwritten.
uint64_t fib_arena_position(void);
uint64_t fib_address_of(const uint8_t *p, size_t n) { (void)n; return (uint64_t)p; }
uint32_t fib_arena_in_use(void) { return S && fib_arena_position() != S->arena; }
// Every pause goes through here.
static void pause_fiber(void) {
  if (fib_arena_in_use()) stop("a fiber paused inside provide { std.mem.Arena }, where others could overwrite its data");
  TSAN(__tsan_switch_to_fiber(S->tsan, 0);) 
  fib_switch(&S->current->sp, S->sp);
}
static void entry(void) {
  S->body(S->current->index, S->ctx);
  S->current->done = 1;
  pause_fiber();
  abort();
}
static void give_stack(Fiber *f) {
  char *m = S->spare;
  if (m) S->spare = *(char **)(m + page() + STACK - 8);
  else {
    m = mmap(0, STACK + page(), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (m == MAP_FAILED || mprotect(m, page(), PROT_NONE)) stop("no memory for a stack");
  }
  f->stack = m;
  uint64_t *sp = (uint64_t *)(m + page() + STACK - 160);
  sp[10] = 0; sp[11] = (uint64_t)entry;
  f->sp = sp;
  TSAN(f->tsan = __tsan_create_fiber(0);)
}

// Makes this thread the fiber's home. Every fiber here could need a timer at once.
static void adopt(Sched *s, Fiber *f) {
  f->home = s;
  if (++s->owned >= s->room) {
    s->room = s->room ? s->room * 2 : 64;
    if (!(s->timers = realloc(s->timers, s->room * sizeof *s->timers))) stop("no memory for the timers");
  }
}

// Waking. `arrive` runs on the fiber's own thread; `deliver` can run on any.
static void arrive(Fiber *f) {
  if (f->fresh) { f->fresh = 0; adopt(S, f); }
  clear_timer(f); if (f->key & SOCKET_KEY) S->on_sockets--;
  push(&S->ready, f);
}
// Returns whether that thread was asleep. If `only_asleep` and it was not, this leaves nothing.
static int send_mail(Sched *h, Fiber *f, int only_asleep) {
  os_unfair_lock_lock(&h->lock);
  int was_asleep = h->asleep;
  if (only_asleep && !was_asleep) { os_unfair_lock_unlock(&h->lock); return 0; }
  if (f) push(&h->inbox, f);
  h->mail = 1;
  if (h->quiet) { h->quiet = 0; h->team->quiet--; }
  if (h->asleep) {
    h->asleep = 0;
    struct kevent e; EV_SET(&e, 0, EVFILT_USER, 0, NOTE_TRIGGER, 0, 0); kevent(h->kq, &e, 1, 0, 0, 0);
  }
  os_unfair_lock_unlock(&h->lock);
  return was_asleep;
}
static void deliver(Fiber *f) { if (f->home == S) arrive(f); else send_mail(f->home, f, 0); }
static void read_mail(void) {
  if (!S->mail) return;
  os_unfair_lock_lock(&S->lock); Queue q = S->inbox; S->inbox = (Queue){ 0, 0 }; S->mail = 0; os_unfair_lock_unlock(&S->lock);
  for (Fiber *f; (f = pop(&q));) arrive(f);
}
// Removes the fiber that has waited longest for `key`, or just `only` if given. Call with the bucket locked.
static Fiber *take(uint64_t key, Fiber *only) {
  Queue *q = &table[key % BUCKETS].waiting; Fiber *before = 0, *f = q->head;
  while (f && (f->key != key || (only && f != only))) { before = f; f = f->next; }
  if (!f) return 0;
  if (before) before->next = f->next; else q->head = f->next;
  if (q->tail == f) q->tail = before;
  table[key % BUCKETS].count--;
  return f;
}
#define IN_BUCKET(key, code) do { os_unfair_lock *l_ = &table[(key) % BUCKETS].lock; os_unfair_lock_lock(l_); code; os_unfair_lock_unlock(l_); } while (0)
// The version first, then the count: a fiber about to wait does these in the opposite order, so
// either this sees the fiber or the fiber sees the new version.
void fib_wake(uint64_t key, uint32_t most) {
  table[key % BUCKETS].version++;
  if (!table[key % BUCKETS].count) return;
  Queue taken = { 0, 0 };
  IN_BUCKET(key, for (Fiber *f; most && (f = take(key, 0)); most--) push(&taken, f));
  for (Fiber *f; (f = pop(&taken));) deliver(f);
}
// Makes every fiber whose time has come ready, unless another thread has just woken it.
static void expire(void) {
  if (!S->timed) return;
  for (uint64_t t = now(); S->timed && S->timers[1]->wake_at <= t;) {
    Fiber *f = S->timers[1], *mine = f; clear_timer(f);
    if (f->key) IN_BUCKET(f->key, mine = take(f->key, f));
    if (mine) { f->expired = 1; arrive(f); }
  }
}

// Sockets, as the scheduler sees them. Each scheduler has its own kqueue and its own keys.
static uint64_t socket_key(Sched *s, int fd, int to_write) { return SOCKET_KEY | s->id << 40 | (uint64_t)fd << 1 | (to_write != 0); }
// Asks for one event when the socket is ready. `poll_sockets` picks the fibers to wake.
static int arm(uint64_t key) {
  struct kevent e;
  EV_SET(&e, (key & 0xffffffffff) >> 1, key & 1 ? EVFILT_WRITE : EVFILT_READ, EV_ADD | EV_ONESHOT, 0, 0, (void *)key);
  return kevent(S->kq, &e, 1, 0, 0, 0);
}
static int has_waiter(uint64_t key) {
  int found = 0;
  IN_BUCKET(key, for (Fiber *f = table[key % BUCKETS].waiting.head; f && !found; f = f->next) found = f->key == key);
  return found;
}
// Wakes fibers whose sockets are ready. Waits for up to `d` if none is, or forever if `d` is null.
static void poll_sockets(const struct timespec *d) {
  struct kevent e[64];
  int n = kevent(S->kq, 0, 0, e, 64, d);
  for (int i = 0; i < n; i++) {
    if (e[i].filter == EVFILT_USER) continue; // Another thread left mail.
    uint64_t key = (uint64_t)e[i].udata;
    // For a listener, `data` is the number of queued connections: wake a fiber for each. A fiber
    // woken with nothing to do waits again.
    fib_wake(key, key & 1 || e[i].data < 1 ? 1 : e[i].data > 128 ? 128 : (uint32_t)e[i].data);
    // An event is sent once, so ask again while fibers still wait.
    if (has_waiter(key) && arm(key)) fib_wake(key, UINT32_MAX);
  }
}

// Whether every fiber has finished. Both counts only grow, and a fiber is counted as created before it
// can finish. So if all the `finished` read first add up to all the `created` read afterwards, nothing
// was left in between, and nothing can create more.
static int all_done(Team *m) {
  uint64_t finished = 0, created = 0;
  for (uint32_t p = 0; p < m->parts; p++) finished += m->part[p]->finished;
  for (uint32_t p = 0; p < m->parts; p++) created += m->part[p]->created;
  return finished == created;
}

// Fibers that have not started.
static int any_fresh(Team *m) { for (uint32_t p = 0; p < m->parts; p++) if (m->part[p]->fresh_count) return 1; return 0; }
// Makes one sleeping thread look for work, if any is asleep. One that has just woken does not count: it
// may be busy with something else already.
static void wake_a_sleeper(Team *m) { for (uint32_t p = 0; p < m->parts; p++) if (m->part[p]->asleep && send_mail(m->part[p], 0, 1)) return; }
static void add_fresh(Sched *s, Fiber **f, uint32_t n) {
  os_unfair_lock_lock(&s->fresh_lock);
  if (s->newest - s->oldest + n > s->ring) {
    uint32_t ring = s->ring ? s->ring * 2 : 64; Fiber **bigger = malloc(ring * sizeof *bigger);
    if (!bigger) stop("no memory for a queue");
    for (uint32_t i = s->oldest; i != s->newest; i++) bigger[i & (ring - 1)] = s->fresh[i & (s->ring - 1)];
    free(s->fresh); s->fresh = bigger; s->ring = ring;
  }
  for (uint32_t i = 0; i < n; i++) s->fresh[s->newest++ & (s->ring - 1)] = f[i];
  s->fresh_count = s->newest - s->oldest;
  os_unfair_lock_unlock(&s->fresh_lock);
}
// Takes one of this thread's own. The newest is the likeliest to be in the CPU's cache, and taking it
// keeps the queue short when fibers start others. Now and then the oldest, so that it is not left behind.
static Fiber *take_own(int oldest) {
  if (!S->fresh_count) return 0;
  Fiber *f = 0;
  os_unfair_lock_lock(&S->fresh_lock);
  if (S->newest != S->oldest) f = S->fresh[(oldest ? S->oldest++ : --S->newest) & (S->ring - 1)];
  S->fresh_count = S->newest - S->oldest;
  os_unfair_lock_unlock(&S->fresh_lock);
  return f;
}
// Takes half of another thread's, oldest first. Returns one and keeps the rest.
static Fiber *steal(void) {
  Team *m = S->team; Fiber *got[MOST_STOLEN]; uint32_t n = 0, me = S->id % PARTS;
  for (uint32_t i = 1; i < m->parts && !n; i++) {
    Sched *from = m->part[(me + i) % m->parts];
    if (!from->fresh_count) continue;
    os_unfair_lock_lock(&from->fresh_lock);
    n = (from->newest - from->oldest + 1) / 2; if (n > MOST_STOLEN) n = MOST_STOLEN;
    for (uint32_t k = 0; k < n; k++) got[k] = from->fresh[from->oldest++ & (from->ring - 1)];
    from->fresh_count = from->newest - from->oldest;
    os_unfair_lock_unlock(&from->fresh_lock);
  }
  if (!n) return 0;
  // For a moment these were in no queue, and a thread may have fallen asleep because of that.
  if (n > 1) { add_fresh(S, got + 1, n - 1); wake_a_sleeper(m); }
  return got[0];
}
static Fiber *take_fresh(int oldest) {
  Fiber *f = take_own(oldest || ++S->takes % 64 == 0);
  if (!f && S->team->shared) f = steal();
  if (f) adopt(S, f);
  return f;
}

// Counts this scheduler as unable to continue alone. If they all are, no fiber can ever run again.
static void go_quiet(void) {
  if (++S->team->quiet == S->team->parts && !all_done(S->team)) stop("every remaining fiber is waiting, and nothing is left to wake one");
}
static void sleep_until_needed(void) {
  struct timespec d; uint64_t left = 0;
  if (S->timed) {
    uint64_t t = now(); left = S->timers[1]->wake_at > t ? S->timers[1]->wake_at - t : 0;
    if (left > 3600000000000) left = 3600000000000; // The system refuses very long waits. This one just repeats.
    d = (struct timespec){ left / 1000000000, left % 1000000000 };
  }
  os_unfair_lock_lock(&S->lock);
  // Says it is asleep before the last look for work. `fib_spawn` adds work before it looks for a
  // sleeper, so one of the two always notices the other. The same goes for the end of the run.
  S->asleep = 1;
  int mail = S->mail || any_fresh(S->team) || all_done(S->team);
  if (mail) S->asleep = 0; else { if (!S->timed && !S->on_sockets) { S->quiet = 1; go_quiet(); } }
  os_unfair_lock_unlock(&S->lock);
  if (mail) return;
  poll_sockets(S->timed ? &d : 0);
  os_unfair_lock_lock(&S->lock);
  S->asleep = 0; if (S->quiet) { S->quiet = 0; S->team->quiet--; }
  os_unfair_lock_unlock(&S->lock);
}

static Fiber *new_fiber(Sched *s, uint32_t index) {
  Fiber *f = calloc(1, sizeof *f); if (!f) stop("no memory for a fiber");
  f->index = index; s->created++;
  return f;
}
// Whether to start a fiber although others can run here. Starting late is better, because a fiber can't
// change threads once it has started. So only when none has started for 10 slices, so that a waiting one
// is never held up for long. In that case it goes to the thread with the fewest unfinished
// calculations, unless that one doesn't respond.
static int should_start(void) {
  Team *m = S->team; uint64_t waited = ticks() - S->last_start;
  if (waited < 10 * S->slice || !any_fresh(m)) return 0;
  if (waited < 100 * S->slice) for (uint32_t p = 0; p < m->parts; p++) if (m->part[p]->calculating < S->calculating) return 0;
  return 1;
}
// Sets up `parts` schedulers and fibers 0 to n - 1, which the threads get in turn. If `shared`, a free
// thread can take fibers from another. Returns a number for the team, or 0 inside a
// fiber, where waiting for a team would stop the fiber's whole thread.
uint32_t fib_new_team(uint32_t parts, uint32_t n, uint32_t shared) {
  if (S && S->current) return 0;
  if (!parts || parts > PARTS) stop("a run can use 1 to 64 threads");
  uint32_t t = 0;
  os_unfair_lock_lock(&teams_lock);
  while (t < TEAMS && teams[t].used) t++;
  if (t < TEAMS) teams[t].used = 1;
  os_unfair_lock_unlock(&teams_lock);
  if (t == TEAMS) stop("too many runs at once");
  Team *m = &teams[t]; m->parts = parts; m->shared = shared != 0; m->quiet = 0; m->ended = 0;
  for (uint32_t p = 0; p < parts; p++) {
    Sched *s = m->part[p];
    if (!s && !(s = m->part[p] = aligned_alloc(_Alignof(Sched), sizeof *s))) stop("no memory for a scheduler"); // Kept for the next team.
    *s = (Sched){ .team = m, .id = t * PARTS + p, .lock = OS_UNFAIR_LOCK_INIT, .fresh_lock = OS_UNFAIR_LOCK_INIT, .kq = kqueue() };
    struct kevent e; EV_SET(&e, 0, EVFILT_USER, EV_ADD | EV_CLEAR, 0, 0, 0);
    if (s->kq < 0 || kevent(s->kq, &e, 1, 0, 0, 0)) stop("no kqueue");
  }
  // In a shared run the last one goes in first, because each thread starts with its newest.
  for (uint32_t k = 0; k < n; k++) {
    uint32_t i = shared ? n - 1 - k : k; Sched *s = m->part[i % parts]; Fiber *f = new_fiber(s, i);
    if (shared) add_fresh(s, &f, 1); else { adopt(s, f); push(&s->ready, f); }
  }
  return t + 1;
}
static Team *team(uint32_t t) { if (!t || t > TEAMS || !teams[t - 1].used) stop("no such team"); return &teams[t - 1]; }
// Runs one scheduler on this thread until all the team's fibers have finished.
void fib_run_part(uint32_t t, uint32_t p, void (*body)(uint32_t, void *), void *ctx) {
  Team *m = team(t); if (p >= m->parts || m->part[p]->body) stop("no such part of a team");
  Sched *outer = S; S = m->part[p];
  S->body = body; S->ctx = ctx; S->arena = fib_arena_position(); TSAN(S->tsan = __tsan_get_current_fiber();)
  S->slice = ticks_per_second() / SLICES_PER_SECOND; S->busy_end = S->last_start = ticks();
  for (uint32_t turn = 1; !m->ended; turn++) {
    // Fibers that never wait must not keep the others from their sockets.
    if (S->on_sockets && (S->overran || turn % 64 == 0)) poll_sockets(&(struct timespec){ 0, 0 });
    S->overran = 0;
    read_mail();
    expire();
    int idle = !S->ready.head && !S->busy.head;
    Fiber *f = idle || should_start() ? take_fresh(!idle) : 0;
    int started = f != 0;
    int was_busy = 0;
    if (!f && (!S->ready.head || ticks() - S->busy_end >= S->slice)) if ((was_busy = (f = pop(&S->busy)) != 0)) S->calculating--;
    if (!f) f = pop(&S->ready);
    if (!f) {
      // The thread that finishes the last fiber gets here next, so at least one notices the end.
      if (!all_done(m)) { sleep_until_needed(); continue; }
      if (!atomic_exchange(&m->ended, 1)) for (uint32_t i = 0; i < m->parts; i++) if (m->part[i] != S) send_mail(m->part[i], 0, 0);
      break;
    }
    if (!f->stack) give_stack(f);
    S->current = f; S->slice_end = ticks() + S->slice;
    TSAN(__tsan_switch_to_fiber(f->tsan, 0);)
    fib_switch(&S->sp, f->sp); S->current = 0;
    if (was_busy || S->overran) S->busy_end = ticks();
    // One that finished at once cost nothing, so the next can start straight away.
    if (started && !f->done) S->last_start = ticks();
    if (f->done) {
      TSAN(__tsan_destroy_fiber(f->tsan);)
      *(char **)(f->stack + page() + STACK - 8) = S->spare; S->spare = f->stack; S->owned--; free(f); S->finished++;
    }
  }
  while (S->spare) { char *s = S->spare; S->spare = *(char **)(s + page() + STACK - 8); munmap(s, page() + STACK); }
  S = outer;
}
// Call once every part has returned.
void fib_end_team(uint32_t t) {
  Team *m = team(t); if (!all_done(m)) stop("a team ended early");
  for (uint32_t p = 0; p < m->parts; p++) { close(m->part[p]->kq); free(m->part[p]->timers); free(m->part[p]->fresh); }
  os_unfair_lock_lock(&teams_lock); m->used = 0; os_unfair_lock_unlock(&teams_lock);
}

// Pausing.
static void need_fiber(void) { if (!S || !S->current) stop("only code inside fibers.run can wait"); }
// Adds a fiber that runs the same body with another number. In a shared run any thread can start it.
void fib_spawn(uint32_t index) {
  need_fiber(); Team *m = S->team; Fiber *f = new_fiber(S, index);
  if (!m->shared) { adopt(S, f); push(&S->ready, f); return; }
  // A sleeping thread can start it now. Prefer the one with the fewest fibers, which spreads out those
  // that live long but mostly wait, such as connections.
  Sched *idle = 0;
  for (uint32_t p = 0; p < m->parts; p++) if (m->part[p]->asleep && (!idle || m->part[p]->owned < idle->owned)) idle = m->part[p];
  if (idle) {
    f->fresh = 1; f->home = idle;
    if (send_mail(idle, f, 1)) return;
    f->fresh = 0; // It woke in the meantime and may be busy, and nobody could take the fiber from there.
  }
  add_fresh(S, &f, 1);
  // One may have fallen asleep since. It looked for work after saying so, or it is seen here.
  wake_a_sleeper(m);
}
// Which of the team's threads this is, from 0.
uint32_t fib_thread(void) { return S ? S->id % PARTS : 0; }
void fib_yield(void) { need_fiber(); push(&S->ready, S->current); pause_fiber(); }
// Lets others run if this fiber has used up its slice. Does nothing outside a fiber.
void fib_pause_if_due(void) {
  if (!S || !S->current || ticks() < S->slice_end) return;
  S->overran = 1; S->calculating++; push(&S->busy, S->current); pause_fiber();
}
// The time `ms` from now. 0 means no deadline, and this never returns it.
uint64_t fib_deadline(uint64_t ms) { return ms > UINT64_MAX / 2000000 ? UINT64_MAX : now() + ms * 1000000; }
uint64_t fib_deadline_ns(uint64_t ns) { uint64_t t = now(); return ns > UINT64_MAX - t ? UINT64_MAX : t + ns; }
void fib_sleep_ns(uint64_t ns) {
  if (!S || !S->current) { struct timespec t = { ns / 1000000000, ns % 1000000000 }; nanosleep(&t, 0); return; }
  S->current->key = 0; set_timer(S->current, fib_deadline_ns(ns)); pause_fiber();
}
void fib_sleep_ms(uint64_t ms) { need_fiber(); S->current->key = 0; set_timer(S->current, fib_deadline(ms)); pause_fiber(); }

// Waiting for a key. To wait without missing a wake from another thread: read `fib_version`, try
// once more, then pass that version to `fib_wait`, which returns at once if a wake came in between.
uint64_t fib_new_keys(uint32_t n) { return atomic_fetch_add(&next_key, n) + 1; }
uint32_t fib_version(uint64_t key) { return table[key % BUCKETS].version; }
// Adds the current fiber to the bucket, which must be locked.
static void enqueue(uint64_t key) { Fiber *f = S->current; f->key = key; f->expired = 0; push(&table[key % BUCKETS].waiting, f); }
static uint32_t pause_until(uint64_t deadline) { Fiber *f = S->current; if (deadline) set_timer(f, deadline); pause_fiber(); return !f->expired; }
// Returns 0 if the deadline came first. The caller should then try once more, because what it wanted
// can arrive before it runs again.
uint32_t fib_wait(uint64_t key, uint32_t version, uint64_t deadline) {
  need_fiber(); int waits = 0;
  IN_BUCKET(key, table[key % BUCKETS].count++; waits = table[key % BUCKETS].version == version; if (waits) enqueue(key); else table[key % BUCKETS].count--);
  if (waits && key & SOCKET_KEY) S->on_sockets++;
  return waits ? pause_until(deadline) : 1;
}

// Locks. The bucket's lock covers the owner, so passing a lock on and waiting for it can't overlap.
static void *me(void) { static char outside; return S && S->current ? (void *)S->current : &outside; }
static Lock **find_lock(uint64_t key) { Lock **l = &table[key % BUCKETS].locks; while (*l && (*l)->key != key) l = &(*l)->next; if (!*l) stop("no such lock"); return l; }
uint64_t fib_new_lock(void) {
  Lock *l = malloc(sizeof *l); if (!l) stop("no memory for a lock");
  uint64_t key = fib_new_keys(1); l->key = key; l->owner = 0;
  IN_BUCKET(key, l->next = table[key % BUCKETS].locks; table[key % BUCKETS].locks = l);
  return key;
}
void fib_end_lock(uint64_t key) { Lock *old; IN_BUCKET(key, Lock **l = find_lock(key); old = *l; *l = old->next); free(old); }
// Returns 1 once this fiber has the lock, 0 if the deadline came first, or 2 if it already had it.
uint32_t fib_lock(uint64_t key, uint64_t deadline) {
  uint32_t got = 3;
  IN_BUCKET(key,
    Lock *l = *find_lock(key);
    if (!l->owner) { l->owner = me(); got = 1; }
    else if (l->owner == me()) got = 2;
    else { need_fiber(); table[key % BUCKETS].count++; enqueue(key); });
  return got < 3 ? got : pause_until(deadline);
}
// Passes the lock to the fiber that has waited longest, if any.
void fib_unlock(uint64_t key) {
  Fiber *next;
  IN_BUCKET(key, Lock *l = *find_lock(key); if (l->owner != me()) stop("only the holder can release a lock"); next = take(key, 0); l->owner = next);
  if (next) deliver(next);
}

// Sockets. Each call tries first and pauses the fiber only if the system says it would block. A
// negative result means errno holds the reason.
static int would_block(void) { return errno == EAGAIN || errno == EWOULDBLOCK; }
static int wait_from(int fd, int to_write, uint32_t version, uint64_t deadline) {
  need_fiber();
  if (deadline && deadline <= now()) { errno = ETIMEDOUT; return -1; }
  uint64_t key = socket_key(S, fd, to_write);
  if (arm(key)) return -1;
  fib_wait(key, version, deadline); return 0; // If time ran out, the next call says so.
}
// Only this thread wakes the key, so nothing can come between reading the version and waiting.
static int wait_socket(int fd, int to_write, uint64_t deadline) { need_fiber(); return wait_from(fd, to_write, fib_version(socket_key(S, fd, to_write)), deadline); }
static int set_up(int fd) {
  int on = 1;
  // Without SO_NOSIGPIPE, writing to a closed connection would end the program.
  if (fd >= 0 && (fcntl(fd, F_SETFL, O_NONBLOCK) || setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on))) { int e = errno; close(fd); errno = e; return -1; }
  return fd;
}
static struct sockaddr_in local(uint16_t port) {
  return (struct sockaddr_in){ .sin_len = sizeof(struct sockaddr_in), .sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
}
int32_t fib_listen(uint16_t port) {
  int fd = set_up(socket(AF_INET, SOCK_STREAM, 0)); struct sockaddr_in a = local(port);
  if (fd < 0) return -1;
  if (bind(fd, (void *)&a, sizeof a) || listen(fd, 1024)) { int e = errno; close(fd); errno = e; return -1; }
  return fd;
}
int32_t fib_port(int32_t fd) { struct sockaddr_in a; socklen_t n = sizeof a; return getsockname(fd, (void *)&a, &n) ? -1 : ntohs(a.sin_port); }
// Fails with EAGAIN after waiting, so the caller can check whether the listener was stopped.
// Another thread can stop a listener, so read this version before checking whether it was stopped.
uint32_t fib_accept_version(int32_t l) { need_fiber(); return fib_version(socket_key(S, l, 0)); }
int32_t fib_accept(int32_t l, uint32_t version) {
  for (;;) {
    int fd = accept(l, 0, 0);
    if (fd >= 0) {
      if (set_up(fd) >= 0) return fd;
      if (errno == EINVAL) continue; // This client has already gone. The listener is fine.
      return -1;
    }
    if (would_block()) { if (!wait_from(l, 0, version, 0)) errno = EAGAIN; return -1; }
    if (errno != EINTR && errno != ECONNABORTED) return -1;
  }
}
void fib_stop_accepting(int32_t l) {
  if (S) for (uint32_t p = 0; p < S->team->parts; p++) fib_wake(socket_key(S->team->part[p], l, 0), UINT32_MAX);
}
static int connect_once(uint16_t port) {
  int fd = set_up(socket(AF_INET, SOCK_STREAM, 0)); struct sockaddr_in a = local(port);
  if (fd < 0) return -1;
  int e = connect(fd, (void *)&a, sizeof a) ? errno : 0; socklen_t n = sizeof e;
  if (e == EINPROGRESS && (wait_socket(fd, 1, 0) || getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &n))) e = errno;
  if (e) { close(fd); errno = e; return -1; }
  return fd;
}
// macOS can give a client the same port number that it is connecting to, and then fails with EINVAL.
// Another socket gets another number.
int32_t fib_connect(uint16_t port) {
  int fd = -1;
  for (int tries = 0; tries < 5 && (fd = connect_once(port)) < 0 && errno == EINVAL; tries++);
  return fd;
}
int64_t fib_read(int32_t fd, uint8_t *p, size_t n, uint64_t deadline) {
  for (;;) {
    ssize_t r = read(fd, p, n);
    if (r >= 0) return r;
    if (would_block()) { if (wait_socket(fd, 0, deadline)) return -1; } else if (errno != EINTR) return -1;
  }
}
int64_t fib_write(int32_t fd, const uint8_t *p, size_t n, uint64_t deadline) {
  for (size_t done = 0; done < n;) {
    ssize_t r = write(fd, p + done, n - done);
    if (r >= 0) done += r;
    else if (would_block()) { if (wait_socket(fd, 1, deadline)) return -1; } else if (errno != EINTR) return -1;
  }
  return n;
}
int32_t fib_end_writing(int32_t fd) { return shutdown(fd, SHUT_WR); }
void fib_close(int32_t fd) { close(fd); }
void fib_abort(int32_t fd) { struct linger l = { 1, 0 }; setsockopt(fd, SOL_SOCKET, SO_LINGER, &l, sizeof l); close(fd); }
int32_t fib_allow_open_files(uint32_t n) {
  struct rlimit r; if (getrlimit(RLIMIT_NOFILE, &r)) return -1;
  if (r.rlim_cur >= n) return 0;
  r.rlim_cur = n; return setrlimit(RLIMIT_NOFILE, &r);
}
uint64_t fib_peak_mb(void) { struct rusage r; getrusage(RUSAGE_SELF, &r); return r.ru_maxrss >> 20; }

// A `std.sys.Poller` for `FiberPoll`: a kqueue of its own. A kqueue can be watched like a socket, so a
// fiber waits for one as it waits for a socket. Each function returns 0 or an errno, unless it says more.
// `known` has the token of each descriptor watched, because every change to a filter replaces its token. A
// closed descriptor stays in the list until the list is full.
typedef struct { int fd; uint64_t token; } Known;
typedef struct { int kq, count, room; Known *known; } Poller;
static Known *find(Poller *p, int fd) { for (int i = 0; i < p->count; i++) if (p->known[i].fd == fd) return &p->known[i]; return 0; }
uint64_t fib_poll_open(void) {
  int kq = kqueue(); if (kq < 0) return 0;
  fcntl(kq, F_SETFD, FD_CLOEXEC);
  Poller *p = calloc(1, sizeof *p); p->kq = kq; return (uint64_t)p;
}
void fib_poll_close(uint64_t h) { Poller *p = (Poller *)h; close(p->kq); free(p->known); free(p); }
static int change(int kq, int fd, int filter, int flags, uint64_t token) {
  struct kevent e; EV_SET(&e, fd, filter, flags, 0, 0, (void *)token);
  return kevent(kq, &e, 1, 0, 0, 0) ? errno : 0;
}
// Enabling a filter that is enabled changes nothing but its token, and fails if the kernel has no such filter.
static int is_watched(Poller *p, int fd) {
  Known *k = find(p, fd); uint64_t token = k ? k->token : 0;
  return !change(p->kq, fd, EVFILT_READ, EV_ENABLE, token) || !change(p->kq, fd, EVFILT_WRITE, EV_ENABLE, token);
}
void fib_poll_forget(uint64_t h, int32_t fd) {
  int kq = ((Poller *)h)->kq; change(kq, fd, EVFILT_READ, EV_DELETE, 0); change(kq, fd, EVFILT_WRITE, EV_DELETE, 0);
}
int32_t fib_poll_watch(uint64_t h, int32_t fd, uint64_t token, uint32_t want, uint32_t again) {
  Poller *p = (Poller *)h;
  if (!(want & 3)) return EINVAL;
  if (is_watched(p, fd) != (again != 0)) return again ? ENOENT : EEXIST;
  if (again) fib_poll_forget(h, fd);
  int flags = EV_ADD | (want & 4 ? EV_CLEAR : 0), e = 0;
  if (want & 1) e = change(p->kq, fd, EVFILT_READ, flags, token);
  if (!e && want & 2) e = change(p->kq, fd, EVFILT_WRITE, flags, token);
  if (e) { fib_poll_forget(h, fd); return e; }
  Known *k = find(p, fd);
  if (!k) {
    if (p->count == p->room) {
      int kept = 0;
      for (int i = 0; i < p->count; i++) if (is_watched(p, p->known[i].fd)) p->known[kept++] = p->known[i];
      p->count = kept;
      if (kept * 2 >= p->room && !(p->known = realloc(p->known, (p->room = p->room * 2 + 4) * sizeof *p->known))) stop("no memory for a poller");
    }
    k = &p->known[p->count++]; k->fd = fd;
  }
  k->token = token; return 0;
}
// Fills `out` with a token and flags for each event, and returns how many events. `deadline` is 0 to wait
// for as long as it takes, and 1 not to wait. Outside a fiber it blocks the thread, as std does.
int64_t fib_poll_wait(uint64_t h, uint64_t *out, size_t room, uint64_t deadline) {
  int kq = ((Poller *)h)->kq;
  struct kevent e[64]; int most = room / 2 < 64 ? (int)(room / 2) : 64;
  for (;;) {
    struct timespec t = { 0, 0 }, *wait = &t;
    if (!S || !S->current) {
      uint64_t n = now(), left = deadline > n ? deadline - n : 0;
      t = (struct timespec){ left / 1000000000, left % 1000000000 }; if (!deadline) wait = 0;
    }
    int n = kevent(kq, 0, 0, e, most, wait);
    if (n < 0) return errno == EINTR ? 0 : -1;
    for (int i = 0; i < n; i++) {
      int bad = (e[i].flags & EV_ERROR) != 0, end = (e[i].flags & EV_EOF) != 0;
      out[2 * i] = (uint64_t)e[i].udata;
      out[2 * i + 1] = (bad || end || e[i].filter == EVFILT_READ) | (bad || e[i].filter == EVFILT_WRITE) << 1 | end << 2 | bad << 3;
    }
    if (n || !S || !S->current) return n;
    if (wait_socket(kq, 0, deadline)) return errno == ETIMEDOUT ? 0 : -1;
  }
}

// For `FiberNet`. The sockets stay in the mode their owner gave them. A socket in blocking mode is only
// used once it is ready, or with a flag that makes the call return at once. For sending, macOS ignores
// MSG_DONTWAIT. This flag works, and std uses it too, but Apple does not document it.
#define DARWIN_MSG_NBIO 0x20000
uint32_t fib_in_fiber(void) { return S && S->current; }
// Whether an operation on `fd` should pause the fiber: a non-blocking socket fails at once instead.
uint32_t fib_may_pause(int32_t fd) { int f = fib_in_fiber() ? fcntl(fd, F_GETFL) : -1; return f >= 0 && !(f & O_NONBLOCK); }
static int is_ready(int fd, int to_write) { struct pollfd p = { fd, to_write ? POLLOUT : POLLIN, 0 }; return poll(&p, 1, 0) != 0; }
int32_t fib_until_ready(int32_t fd, uint32_t to_write, uint64_t deadline) {
  while (!is_ready(fd, to_write)) if (wait_socket(fd, to_write, deadline)) return -1;
  return 0;
}
// Returns when `l` has a connection, and keeps fibers on other threads from taking it until
// fib_accept_done. The fiber must not pause in between.
static pthread_mutex_t accepting = PTHREAD_MUTEX_INITIALIZER;
int32_t fib_accept_turn(int32_t l) {
  for (;;) {
    pthread_mutex_lock(&accepting);
    if (is_ready(l, 0)) return 0;
    pthread_mutex_unlock(&accepting);
    if (wait_socket(l, 0, 0)) return -1;
  }
}
void fib_accept_done(void) { pthread_mutex_unlock(&accepting); }
// Sends `a` and then `b`: all of them, or what the socket takes at once.
int64_t fib_send(int32_t fd, const uint8_t *a, size_t an, const uint8_t *b, size_t bn, uint32_t all) {
  size_t done = 0, n = an + bn;
  while (done < n) {
    struct iovec v[2]; struct msghdr m = { .msg_iov = v };
    if (done < an) v[m.msg_iovlen++] = (struct iovec){ (void *)(a + done), an - done };
    size_t from = done > an ? done - an : 0;
    if (from < bn) v[m.msg_iovlen++] = (struct iovec){ (void *)(b + from), bn - from };
    ssize_t r = sendmsg(fd, &m, DARWIN_MSG_NBIO);
    if (r >= 0) { done += r; if (!all && r) break; }
    else if (would_block()) { if (wait_socket(fd, 1, 0)) return -1; }
    else if (errno != EINTR) return -1;
  }
  return done;
}
