// One-thread fiber scheduler for arm64 macOS. A prototype: no error recovery.
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>
#include <time.h>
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
static struct { void *sp; uint32_t kind; int done; } fibers[MAX];
static uint32_t count, current; static void *scheduler; static uint64_t switches;
static atomic_uint due; static atomic_uint ticking; static uint32_t slice;
static uint64_t results[MAX], finished[MAX], started;
static uint64_t us(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000; }
void fib_report(uint32_t id, uint64_t v) { results[id] = v; }
uint64_t fib_result(uint32_t id) { return results[id]; }
uint64_t fib_finished_us(uint32_t id) { return finished[id]; }
static void entry(void) {
  blood_fiber_main(current, fibers[current].kind);
  fibers[current].done = 1; finished[current] = us() - started;
  void *unused; fib_switch(&unused, scheduler);
  abort();
}
uint32_t fib_spawn(uint32_t kind) {
  if (count == MAX) return UINT32_MAX;
  long page = sysconf(_SC_PAGESIZE);
  char *m = mmap(0, STACK + page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
  if (m == MAP_FAILED || mprotect(m, page, PROT_NONE)) return UINT32_MAX; // Guard page.
  uint64_t *sp = (uint64_t *)(m + page + STACK - 160);
  sp[11] = (uint64_t)entry; // x30, the address `ret` jumps to.
  fibers[count].sp = sp; fibers[count].kind = kind; fibers[count].done = 0;
  return count++;
}
void fib_yield(void) { switches++; fib_switch(&fibers[current].sp, scheduler); }
uint32_t fib_due(void) { return atomic_load_explicit(&due, memory_order_relaxed); }
uint64_t fib_switches(void) { return switches; }
void fib_slice_us(uint32_t us) { slice = us; } // 0 turns the timer off.
static void *ticker(void *a) { while (atomic_load(&ticking)) { usleep(slice); atomic_store_explicit(&due, 1, memory_order_relaxed); } return a; }
void fib_run(void) {
  pthread_t t; if (slice) { atomic_store(&ticking, 1); pthread_create(&t, 0, ticker, 0); }
  switches = 0; started = us();
  for (uint32_t live = count; live;) {
    live = 0;
    for (uint32_t i = 0; i < count; i++) if (!fibers[i].done) {
      current = i; atomic_store_explicit(&due, 0, memory_order_relaxed);
      fib_switch(&scheduler, fibers[i].sp);
      if (!fibers[i].done) live++;
    }
  }
  if (slice) { atomic_store(&ticking, 0); pthread_join(t, 0); }
  atomic_store(&due, 0); count = 0; // Stacks are left mapped.
}
