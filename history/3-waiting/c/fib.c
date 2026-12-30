// Fibers that wait without blocking their thread. arm64 macOS, two threads. A prototype.
//
// One lock, G, guards every queue. A fiber that must wait takes G, adds itself to a waiting list and
// switches to its worker, which releases G. Nobody can wake the fiber before it has fully stopped,
// because waking it also needs G.
#include <dispatch/dispatch.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>
#define MAX 10000
#define WORKERS 2
#define STACK (64 * 1024)
#define CAP 16
extern void blood_fiber_main(uint32_t id, uint32_t kind);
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

typedef struct Fiber { void *sp; struct Fiber *next; uint64_t wake_at; uint32_t id, kind; int done; } Fiber;
typedef struct { Fiber *head, *tail; } Queue;
typedef struct { void *sp; int id; Fiber *fiber; } Worker;
static Fiber fibers[MAX]; static Worker workers[WORKERS]; static uint32_t count, live;
static Queue ready, sleeping; // `sleeping` is ordered by wake_at.
static pthread_mutex_t G = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t work_ready = PTHREAD_COND_INITIALIZER;
static uint64_t total;
static _Thread_local Worker *tls;
__attribute__((noinline)) static Worker *self(void) { __asm__ volatile(""); return tls; }
static uint64_t now(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static void push(Queue *q, Fiber *f) { f->next = 0; if (q->tail) q->tail->next = f; else q->head = f; q->tail = f; }
static Fiber *pop(Queue *q) { Fiber *f = q->head; if (f && !(q->head = f->next)) q->tail = 0; return f; }
static void make_ready(Fiber *f) { push(&ready, f); pthread_cond_signal(&work_ready); }
// Call with G held and the current fiber on a list. Returns, without G, once something made it ready.
static void stop_here(void) { Worker *w = self(); fib_switch(&w->fiber->sp, w->sp); }
static void entry(void) {
  Fiber *f = self()->fiber;
  blood_fiber_main(f->id, f->kind);
  pthread_mutex_lock(&G); f->done = 1;
  void *unused; fib_switch(&unused, self()->sp);
  abort();
}
uint32_t fib_spawn(uint32_t kind) {
  if (count == MAX) abort();
  long page = sysconf(_SC_PAGESIZE);
  char *m = mmap(0, STACK + page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
  if (m == MAP_FAILED || mprotect(m, page, PROT_NONE)) abort();
  uint64_t *sp = (uint64_t *)(m + page + STACK - 160);
  sp[11] = (uint64_t)entry;
  Fiber *f = &fibers[count]; f->sp = sp; f->id = count; f->kind = kind;
  push(&ready, f); live++;
  return count++;
}
static void *work(void *a) {
  Worker *w = tls = a;
  pthread_mutex_lock(&G);
  while (live) {
    for (uint64_t t = now(); sleeping.head && sleeping.head->wake_at <= t;) make_ready(pop(&sleeping));
    Fiber *f = pop(&ready);
    if (!f && sleeping.head) {
      uint64_t t = now(), left = sleeping.head->wake_at > t ? sleeping.head->wake_at - t : 0;
      struct timespec d = { left / 1000000000, left % 1000000000 };
      pthread_cond_timedwait_relative_np(&work_ready, &G, &d); continue;
    }
    if (!f) { pthread_cond_wait(&work_ready, &G); continue; }
    w->fiber = f;
    pthread_mutex_unlock(&G);
    fib_switch(&w->sp, f->sp); // Comes back with G held.
    if (f->done && !--live) pthread_cond_broadcast(&work_ready);
  }
  pthread_mutex_unlock(&G);
  return 0;
}
void fib_run(void) {
  alarm(5); // Ends the process if it hangs.
  pthread_t t[WORKERS];
  for (int i = 0; i < WORKERS; i++) { workers[i].id = i; pthread_create(&t[i], 0, work, &workers[i]); }
  for (int i = 0; i < WORKERS; i++) pthread_join(t[i], 0);
}
uint32_t fib_worker(void) { return self()->id; }
void fib_yield(void) { pthread_mutex_lock(&G); make_ready(self()->fiber); stop_here(); }
void fib_sleep_ms(uint64_t ms) {
  pthread_mutex_lock(&G); Fiber *f = self()->fiber; f->wake_at = now() + ms * 1000000;
  if (!sleeping.tail || sleeping.tail->wake_at <= f->wake_at) push(&sleeping, f);
  else { Fiber **p = &sleeping.head; while ((*p)->wake_at <= f->wake_at) p = &(*p)->next; f->next = *p; *p = f; }
  stop_here();
}
// A lock that pauses the fiber. Unlocking hands it directly to the first waiter.
static int locked; static Queue lock_waiters;
void fib_lock(void) {
  pthread_mutex_lock(&G);
  if (!locked) { locked = 1; pthread_mutex_unlock(&G); return; }
  push(&lock_waiters, self()->fiber); stop_here();
}
void fib_unlock(void) {
  pthread_mutex_lock(&G); Fiber *f = pop(&lock_waiters);
  if (f) make_ready(f); else locked = 0;
  pthread_mutex_unlock(&G);
}
// A lock that blocks the thread, for comparison.
static dispatch_semaphore_t sem;
__attribute__((constructor)) static void init(void) { sem = dispatch_semaphore_create(1); }
void fib_thread_lock(void) { dispatch_semaphore_wait(sem, DISPATCH_TIME_FOREVER); }
void fib_thread_unlock(void) { dispatch_semaphore_signal(sem); }
// A channel that holds CAP values.
static uint64_t ring[CAP], sent, received; static Queue senders, receivers;
void fib_send(uint64_t v) {
  pthread_mutex_lock(&G);
  while (sent - received == CAP) { push(&senders, self()->fiber); stop_here(); pthread_mutex_lock(&G); }
  ring[sent++ % CAP] = v; Fiber *f = pop(&receivers); if (f) make_ready(f);
  pthread_mutex_unlock(&G);
}
uint64_t fib_recv(void) {
  pthread_mutex_lock(&G);
  while (sent == received) { push(&receivers, self()->fiber); stop_here(); pthread_mutex_lock(&G); }
  uint64_t v = ring[received++ % CAP]; Fiber *f = pop(&senders); if (f) make_ready(f);
  pthread_mutex_unlock(&G); return v;
}
uint64_t fib_total(void) { return __atomic_load_n(&total, __ATOMIC_RELAXED); }
void fib_set_total(uint64_t v) { __atomic_store_n(&total, v, __ATOMIC_RELAXED); }
uint64_t fib_peak_mb(void) { struct rusage r; getrusage(RUSAGE_SELF, &r); return r.ru_maxrss >> 20; }
