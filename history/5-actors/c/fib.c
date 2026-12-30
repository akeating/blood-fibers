// Actors on fibers: mailboxes, exit notices and 10 ms time slices. arm64 macOS. A prototype.
//
// One lock, G, guards every queue and mailbox. A fiber that must wait takes G, records what it waits
// for and switches to its worker, which releases G. Waking a fiber also needs G, so nobody can wake
// it before it has fully stopped.
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#define MAX 20000
#define WORKERS 2
#define STACK (64 * 1024)
#define SLICE_US 10000
#define NOBODY UINT32_MAX
#define MSG_EXIT 0
extern uint32_t blood_actor_main(uint32_t kind, uint64_t arg);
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


typedef struct { uint32_t kind, from; uint64_t tag, value; } Msg;
typedef struct Fiber {
  void *sp; struct Fiber *next; char *stack; Msg *box; uint64_t arg, wake_at;
  uint32_t id, kind, watcher, status, cap, head, len; int done, waiting;
} Fiber;
typedef struct { Fiber *head, *tail; } Queue;
typedef struct { void *sp; Fiber *fiber; atomic_uint due; } Worker;
static Fiber fibers[MAX]; static Worker workers[WORKERS]; static uint32_t count, live, names[16];
static Queue ready, sleeping; // `sleeping` is ordered by wake_at.
static pthread_mutex_t G = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t work_ready = PTHREAD_COND_INITIALIZER;
static _Thread_local Worker *tls;
// Never inlined: a compiler may otherwise reuse a thread-local address after the fiber has moved.
__attribute__((noinline)) static Worker *self(void) { __asm__ volatile(""); return tls; }
static uint64_t now(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static size_t stack_bytes(void) { return STACK + sysconf(_SC_PAGESIZE); }
static void push(Queue *q, Fiber *f) { f->next = 0; if (q->tail) q->tail->next = f; else q->head = f; q->tail = f; }
static Fiber *pop(Queue *q) { Fiber *f = q->head; if (f && !(q->head = f->next)) q->tail = 0; return f; }
static void make_ready(Fiber *f) { push(&ready, f); pthread_cond_signal(&work_ready); }
static void stop_here(void) { Worker *w = self(); fib_switch(&w->fiber->sp, w->sp); }
static void sleep_until(Fiber *f, uint64_t at) {
  f->wake_at = at; Fiber *before = 0, *p = sleeping.head;
  while (p && p->wake_at <= at) before = p, p = p->next;
  f->next = p; if (before) before->next = f; else sleeping.head = f; if (!p) sleeping.tail = f;
  pthread_cond_signal(&work_ready);
}
static void stop_sleeping(Fiber *f) {
  Fiber *before = 0, *p = sleeping.head;
  while (p != f) before = p, p = p->next;
  if (before) before->next = f->next; else sleeping.head = f->next;
  if (sleeping.tail == f) sleeping.tail = before;
  f->wake_at = 0;
}
static void deliver(uint32_t to, Msg m) { // Call with G held. Messages to finished actors are dropped.
  if (to >= count || fibers[to].done) return;
  Fiber *f = &fibers[to];
  if (f->len == f->cap) {
    uint32_t cap = f->cap ? f->cap * 2 : 4; Msg *box = malloc(cap * sizeof *box); if (!box) abort();
    for (uint32_t i = 0; i < f->len; i++) box[i] = f->box[(f->head + i) % f->cap];
    free(f->box); f->box = box; f->cap = cap; f->head = 0;
  }
  f->box[(f->head + f->len++) % f->cap] = m;
  if (f->waiting) { f->waiting = 0; if (f->wake_at) stop_sleeping(f); make_ready(f); }
}
static void entry(void) {
  Fiber *f = self()->fiber;
  uint32_t status = blood_actor_main(f->kind, f->arg);
  pthread_mutex_lock(&G); f->done = 1; f->status = status;
  void *unused; fib_switch(&unused, self()->sp);
  abort();
}
uint32_t act_spawn(uint32_t kind, uint64_t arg, uint32_t watcher) {
  char *m = mmap(0, stack_bytes(), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
  if (m == MAP_FAILED || mprotect(m, sysconf(_SC_PAGESIZE), PROT_NONE)) abort();
  uint64_t *sp = (uint64_t *)(m + stack_bytes() - 160);
  sp[11] = (uint64_t)entry;
  pthread_mutex_lock(&G);
  if (count == MAX) abort();
  uint32_t id = count++; live++;
  fibers[id] = (Fiber){ .sp = sp, .stack = m, .id = id, .kind = kind, .arg = arg, .watcher = watcher };
  make_ready(&fibers[id]);
  pthread_mutex_unlock(&G);
  return id;
}
static void *work(void *a) {
  Worker *w = tls = a;
  pthread_mutex_lock(&G);
  while (live) {
    for (uint64_t t = now(); sleeping.head && sleeping.head->wake_at <= t;) {
      Fiber *f = pop(&sleeping); f->wake_at = 0; f->waiting = 0; make_ready(f);
    }
    Fiber *f = pop(&ready);
    if (!f && sleeping.head) {
      uint64_t t = now(), left = sleeping.head->wake_at > t ? sleeping.head->wake_at - t : 0;
      struct timespec d = { left / 1000000000, left % 1000000000 };
      pthread_cond_timedwait_relative_np(&work_ready, &G, &d); continue;
    }
    if (!f) { pthread_cond_wait(&work_ready, &G); continue; }
    w->fiber = f; atomic_store(&w->due, 0);
    pthread_mutex_unlock(&G);
    fib_switch(&w->sp, f->sp); // Comes back with G held.
    if (f->done) {
      munmap(f->stack, stack_bytes()); free(f->box); f->box = 0;
      if (f->watcher != NOBODY) deliver(f->watcher, (Msg){ .kind = MSG_EXIT, .from = f->id, .value = f->status });
      if (!--live) pthread_cond_broadcast(&work_ready);
    }
  }
  pthread_mutex_unlock(&G);
  return 0;
}
static void *tick(void *a) { for (;;) { usleep(SLICE_US); for (int i = 0; i < WORKERS; i++) atomic_store(&workers[i].due, 1); } return a; }
static uint64_t started;
uint64_t act_ms(void) { return (now() - started) / 1000000; }
void act_run(void) {
  started = now();
  alarm(10); // Ends the process if it hangs.
  pthread_t t[WORKERS], timer; pthread_create(&timer, 0, tick, 0); // Ends with the process.
  for (int i = 0; i < WORKERS; i++) pthread_create(&t[i], 0, work, &workers[i]);
  for (int i = 0; i < WORKERS; i++) pthread_join(t[i], 0);
}
uint32_t act_self(void) { return self()->fiber->id; }
// Lets another actor run if this one has used its time slice.
void act_check(void) {
  if (!atomic_load_explicit(&self()->due, memory_order_relaxed)) return;
  pthread_mutex_lock(&G); make_ready(self()->fiber); stop_here();
}
void act_send(uint32_t to, const Msg *m) { pthread_mutex_lock(&G); deliver(to, *m); pthread_mutex_unlock(&G); }
// Waits for a message. Returns 0 if `ms` passes first; an `ms` of 0 waits for as long as it takes.
uint32_t act_receive(uint64_t ms, Msg *out) {
  pthread_mutex_lock(&G); Fiber *f = self()->fiber;
  if (!f->len) {
    f->waiting = 1; if (ms) sleep_until(f, now() + ms * 1000000);
    stop_here(); pthread_mutex_lock(&G);
  }
  uint32_t got = f->len > 0;
  if (got) { *out = f->box[f->head]; f->head = (f->head + 1) % f->cap; f->len--; }
  pthread_mutex_unlock(&G); return got;
}
void act_set_name(uint32_t name, uint32_t id) { pthread_mutex_lock(&G); names[name] = id; pthread_mutex_unlock(&G); }
uint32_t act_find(uint32_t name) { pthread_mutex_lock(&G); uint32_t id = names[name]; pthread_mutex_unlock(&G); return id; }
void act_note(const uint8_t *p, size_t n, uint64_t v) { fprintf(stderr, "  %.*s %llu\n", (int)n, (const char *)p, v); }
