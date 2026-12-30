// Two-thread fiber scheduler for arm64 macOS. Every pause resumes on the other thread. A prototype.
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>
#define MAX 64
#define STACK (256 * 1024)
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

typedef struct { void *sp; uint32_t id, kind; int done, last; uint64_t moves; } Fiber;
typedef struct { void *sp; int id; Fiber *fiber; } Worker;
static Fiber fibers[MAX]; static Worker workers[2];
static Fiber *ready[MAX]; static int nready; static uint32_t count, live;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t wake = PTHREAD_COND_INITIALIZER;
static uint64_t results[MAX];
static _Thread_local Worker *tls;
// Never inlined: a compiler may otherwise reuse a thread-local address after the fiber has moved.
__attribute__((noinline)) static Worker *self(void) { __asm__ volatile(""); return tls; }
static void entry(void) {
  Fiber *f = self()->fiber;
  blood_fiber_main(f->id, f->kind);
  f->done = 1;
  void *unused; fib_switch(&unused, self()->sp);
  abort();
}
uint32_t fib_spawn(uint32_t kind) {
  if (count == MAX) return UINT32_MAX;
  long page = sysconf(_SC_PAGESIZE);
  char *m = mmap(0, STACK + page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
  if (m == MAP_FAILED || mprotect(m, page, PROT_NONE)) return UINT32_MAX;
  uint64_t *sp = (uint64_t *)(m + page + STACK - 160);
  sp[11] = (uint64_t)entry;
  fibers[count] = (Fiber){ .sp = sp, .id = count, .kind = kind, .last = -1 };
  ready[nready++] = &fibers[count]; live++;
  return count++;
}
void fib_yield(void) { Worker *w = self(); fib_switch(&w->fiber->sp, w->sp); }
uint32_t fib_worker(void) { return self()->id; }
uint64_t fib_moves(uint32_t id) { return fibers[id].moves; }
void fib_report(uint32_t id, uint64_t v) { results[id] = v; }
uint64_t fib_result(uint32_t id) { return results[id]; }
static void *work(void *a) {
  Worker *w = tls = a;
  pthread_mutex_lock(&lock);
  while (live) {
    int at = -1;
    for (int i = 0; i < nready && at < 0; i++) if (ready[i]->last != w->id) at = i;
    if (at < 0) { pthread_cond_wait(&wake, &lock); continue; }
    Fiber *f = ready[at];
    for (int i = at + 1; i < nready; i++) ready[i - 1] = ready[i];
    nready--;
    if (f->last >= 0) f->moves++;
    f->last = w->id; w->fiber = f;
    pthread_mutex_unlock(&lock);
    fib_switch(&w->sp, f->sp);
    pthread_mutex_lock(&lock);
    // Queued only now, after its registers are saved, so the other thread cannot resume it early.
    if (f->done) live--; else ready[nready++] = f;
    pthread_cond_broadcast(&wake);
  }
  pthread_mutex_unlock(&lock);
  return 0;
}
void fib_run(void) {
  alarm(10); // Ends the process if it hangs.
  pthread_t t[2];
  for (int i = 0; i < 2; i++) { workers[i].id = i; pthread_create(&t[i], 0, work, &workers[i]); }
  for (int i = 0; i < 2; i++) pthread_join(t[i], 0);
}
