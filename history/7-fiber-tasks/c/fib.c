// One-thread fiber scheduler for arm64 macOS. A prototype.
//
// fib_run lends `body` to every fiber it starts and returns only when all of them have finished, so
// whatever `body` borrowed from its caller outlives every fiber.
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/event.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#define STACK (64 * 1024)
#define BUCKETS 1024
#define SLICES_PER_SECOND 1000
// Wait keys for sockets have this bit set. The other keys count up from 1.
#define SOCKET_KEY (1ull << 63)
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



typedef struct Fiber { void *sp; struct Fiber *next; char *stack; uint64_t key, wake_at; uint32_t index, slot; int done, expired; } Fiber;
typedef struct { Fiber *head, *tail; } Queue;
static _Thread_local struct {
  Fiber *current; void *sp; uint64_t live;
  void (*body)(uint32_t, void *); void *ctx;
  Queue ready, waiting[BUCKETS];
  Queue busy; // Fibers that used up a slice. They run when none is ready, and get at least half the time.
  uint64_t slice, slice_end, busy_end; int overran; // Times are in ticks().
  Fiber **timers; uint32_t timed; // A heap from slot 1, earliest `wake_at` first. A fiber's `slot` is 0 if it has no timer.
  int kq; uint64_t on_sockets; // `on_sockets` counts the fibers waiting for a socket.
  char *spare; // Stacks of finished fibers, linked through their first usable word.
} S;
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
static void place(Fiber *f, uint32_t i) { S.timers[i] = f; f->slot = i; }
static void settle(Fiber *f, uint32_t i) {
  for (; i > 1 && S.timers[i / 2]->wake_at > f->wake_at; i /= 2) place(S.timers[i / 2], i);
  for (uint32_t c; (c = i * 2) <= S.timed; i = c) {
    if (c < S.timed && S.timers[c + 1]->wake_at < S.timers[c]->wake_at) c++;
    if (S.timers[c]->wake_at >= f->wake_at) break;
    place(S.timers[c], i);
  }
  place(f, i);
}
static void set_timer(Fiber *f, uint64_t at) { f->wake_at = at; settle(f, ++S.timed); }
static void clear_timer(Fiber *f) {
  if (!f->slot) return;
  uint32_t i = f->slot; Fiber *last = S.timers[S.timed--];
  f->slot = 0; if (last != f) settle(last, i);
}
static void pause_fiber(void) { fib_switch(&S.current->sp, S.sp); }
static void entry(void) {
  S.body(S.current->index, S.ctx);
  S.current->done = 1;
  pause_fiber();
  abort();
}
static void give_stack(Fiber *f) {
  char *m = S.spare;
  if (m) S.spare = *(char **)(m + page() + STACK - 8);
  else {
    m = mmap(0, STACK + page(), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (m == MAP_FAILED || mprotect(m, page(), PROT_NONE)) stop("no memory for a stack");
  }
  f->stack = m;
  uint64_t *sp = (uint64_t *)(m + page() + STACK - 160);
  sp[10] = 0; sp[11] = (uint64_t)entry;
  f->sp = sp;
}
void fib_wake(uint64_t key, uint32_t most);
static uint32_t take_waiters(uint64_t key, Fiber *only, uint32_t most);
// Makes every fiber whose time has come ready. One that was waiting for a key stops waiting for it.
static void expire(void) {
  if (!S.timed) return;
  for (uint64_t t = now(); S.timed && S.timers[1]->wake_at <= t;) {
    Fiber *f = S.timers[1]; f->expired = 1;
    if (f->key) take_waiters(f->key, f, 1); else { clear_timer(f); push(&S.ready, f); }
  }
}
static uint64_t socket_key(int fd, int to_write) { return SOCKET_KEY | (uint64_t)fd << 1 | (to_write != 0); }
// Asks for one event when the socket is ready. `poll_sockets` picks the fibers to wake.
static int arm(uint64_t key) {
  struct kevent e;
  EV_SET(&e, (key & ~SOCKET_KEY) >> 1, key & 1 ? EVFILT_WRITE : EVFILT_READ, EV_ADD | EV_ONESHOT, 0, 0, (void *)key);
  return kevent(S.kq, &e, 1, 0, 0, 0);
}
static int has_waiter(uint64_t key) {
  for (Fiber *f = S.waiting[key % BUCKETS].head; f; f = f->next) if (f->key == key) return 1;
  return 0;
}
// Wakes fibers whose sockets are ready. Waits for up to `d` if none is, or forever if `d` is null.
static void poll_sockets(const struct timespec *d) {
  struct kevent e[64];
  int n = kevent(S.kq, 0, 0, e, 64, d);
  for (int i = 0; i < n; i++) {
    uint64_t key = (uint64_t)e[i].udata;
    // For a listener, `data` is the number of queued connections: wake a fiber for each. A fiber
    // woken with nothing to do waits again.
    fib_wake(key, key & 1 || e[i].data < 1 ? 1 : e[i].data > 128 ? 128 : (uint32_t)e[i].data);
    // An event is sent once, so ask again while fibers still wait.
    if (has_waiter(key) && arm(key)) fib_wake(key, UINT32_MAX);
  }
}
// Returns 0, having run nothing, if this thread is already running fibers.
uint32_t fib_run(uint32_t n, void (*body)(uint32_t, void *), void *ctx) {
  if (S.body) return 0;
  Fiber *all = calloc(n ? n : 1, sizeof *all); if (!all) stop("no memory for the fibers");
  if ((S.kq = kqueue()) < 0) stop("no kqueue");
  if (!(S.timers = calloc((size_t)n + 1, sizeof *S.timers))) stop("no memory for the timers");
  S.body = body; S.ctx = ctx; S.live = n; S.on_sockets = 0; S.timed = 0;
  S.slice = ticks_per_second() / SLICES_PER_SECOND; S.busy_end = ticks(); S.overran = 0;
  for (uint32_t i = 0; i < n; i++) { all[i].index = i; push(&S.ready, &all[i]); }
  for (uint32_t turn = 1; S.live; turn++) {
    // Fibers that never wait must not keep the others from their sockets.
    if (S.on_sockets && (S.overran || turn % 64 == 0)) poll_sockets(&(struct timespec){ 0, 0 });
    S.overran = 0;
    expire();
    Fiber *f = !S.ready.head || ticks() - S.busy_end >= S.slice ? pop(&S.busy) : 0;
    int was_busy = f != 0;
    if (!f) f = pop(&S.ready);
    if (!f) {
      // Returning would free what the paused fibers borrow, so there is no way to continue.
      if (!S.timed && !S.on_sockets) stop("every remaining fiber is waiting, and nothing is left to wake one");
      if (!S.timed) { poll_sockets(0); continue; }
      uint64_t t = now(), left = S.timers[1]->wake_at > t ? S.timers[1]->wake_at - t : 0;
      if (left > 3600000000000) left = 3600000000000; // The system refuses very long waits. This one just repeats.
      struct timespec d = { left / 1000000000, left % 1000000000 }; poll_sockets(&d); continue;
    }
    if (!f->stack) give_stack(f);
    S.current = f; S.slice_end = ticks() + S.slice; fib_switch(&S.sp, f->sp); S.current = 0;
    if (was_busy || S.overran) S.busy_end = ticks();
    if (f->done) { *(char **)(f->stack + page() + STACK - 8) = S.spare; S.spare = f->stack; S.live--; }
  }
  while (S.spare) { char *m = S.spare; S.spare = *(char **)(m + page() + STACK - 8); munmap(m, page() + STACK); }
  close(S.kq); free(S.timers); free(all); S.body = 0;
  return 1;
}
static void need_fiber(void) { if (!S.current) stop("only code inside fibers.run can wait"); }
void fib_yield(void) { need_fiber(); push(&S.ready, S.current); pause_fiber(); }
// Lets others run if this fiber has used up its slice. Does nothing outside a fiber.
void fib_pause_if_due(void) {
  if (!S.current || ticks() < S.slice_end) return;
  S.overran = 1; push(&S.busy, S.current); pause_fiber();
}
// The time `ms` from now. 0 means no deadline, and this never returns it.
uint64_t fib_deadline(uint64_t ms) { return ms > UINT64_MAX / 2000000 ? UINT64_MAX : now() + ms * 1000000; }
void fib_sleep_ms(uint64_t ms) { need_fiber(); S.current->key = 0; set_timer(S.current, fib_deadline(ms)); pause_fiber(); }
// A key names something to wait for. Nothing else runs between a failed try and this call, because
// there is one thread and fibers change only where they pause, so no wake can be missed.
uint64_t fib_new_keys(uint32_t n) { return next_key += n; }
// Waits for a wake or for `deadline`, whichever is first. Returns 0 if the deadline was. A caller
// should then try once more, because what it wanted can arrive before it runs again.
uint32_t fib_wait(uint64_t key, uint64_t deadline) {
  need_fiber(); Fiber *f = S.current;
  f->key = key; f->expired = 0;
  if (deadline) set_timer(f, deadline);
  push(&S.waiting[key % BUCKETS], f); pause_fiber();
  return !f->expired;
}
// Makes up to `most` fibers that wait for `key` ready, longest wait first, or just `only` if given.
static uint32_t take_waiters(uint64_t key, Fiber *only, uint32_t most) {
  Queue *q = &S.waiting[key % BUCKETS]; Fiber *before = 0, *f = q->head; uint32_t taken = 0;
  while (f && taken < most) {
    Fiber *after = f->next;
    if (f->key != key || (only && f != only)) before = f;
    else {
      if (before) before->next = after; else q->head = after;
      if (q->tail == f) q->tail = before;
      clear_timer(f); push(&S.ready, f); taken++;
      if (key & SOCKET_KEY) S.on_sockets--;
    }
    f = after;
  }
  return taken;
}
void fib_wake(uint64_t key, uint32_t most) { take_waiters(key, 0, most); }
// A number for the current fiber, never 0. Code outside a fiber gets a number that no fiber has.
static uint32_t number(Fiber *f) { return f ? f->index + 1 : UINT32_MAX; }
uint32_t fib_current(void) { return number(S.current); }
// Wakes the fiber that has waited longest for `key` and returns its number, or 0 if there is none.
uint32_t fib_wake_one(uint64_t key) { return take_waiters(key, 0, 1) ? number(S.ready.tail) : 0; }

// Sockets. Each call tries first and pauses the fiber only if the system says it would block. A
// negative result means errno holds the reason.
static int would_block(void) { return errno == EAGAIN || errno == EWOULDBLOCK; }
static int wait_socket(int fd, int to_write, uint64_t deadline) {
  need_fiber();
  if (deadline && deadline <= now()) { errno = ETIMEDOUT; return -1; }
  uint64_t key = socket_key(fd, to_write);
  if (arm(key)) return -1;
  S.on_sockets++; fib_wait(key, deadline); return 0; // If time ran out, the next call says so.
}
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
int32_t fib_accept(int32_t l) {
  for (;;) {
    int fd = accept(l, 0, 0);
    if (fd >= 0) {
      if (set_up(fd) >= 0) return fd;
      if (errno == EINVAL) continue; // This client has already gone. The listener is fine.
      return -1;
    }
    if (would_block()) { if (!wait_socket(l, 0, 0)) errno = EAGAIN; return -1; }
    if (errno != EINTR && errno != ECONNABORTED) return -1;
  }
}
void fib_stop_accepting(int32_t l) { fib_wake(socket_key(l, 0), UINT32_MAX); }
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
