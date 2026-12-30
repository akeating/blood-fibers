// Fibers that wait without blocking their thread. arm64 macOS, two threads. A prototype.
//
// One lock, G, guards every queue. A fiber that must wait takes G, adds itself to a waiting list and
// switches to its worker, which releases G. Nobody can wake the fiber before it has fully stopped,
// because waking it also needs G.
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/event.h>
#include <sys/socket.h>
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
extern void blood_fiber_main(uint32_t kind, int32_t fd);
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

typedef struct Fiber { void *sp; struct Fiber *next; uint64_t wake_at; uint32_t kind; int fd, done; char *stack; } Fiber;
typedef struct { Fiber *head, *tail; } Queue;
typedef struct { void *sp; int id; Fiber *fiber; } Worker;
static Fiber fibers[MAX]; static Worker workers[WORKERS]; static uint32_t count, live;
static Queue ready, sleeping; // `sleeping` is ordered by wake_at.
static pthread_mutex_t G = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t work_ready = PTHREAD_COND_INITIALIZER;
static uint32_t most; static int kq; static uint64_t waits;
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
  blood_fiber_main(f->kind, f->fd);
  pthread_mutex_lock(&G); f->done = 1;
  void *unused; fib_switch(&unused, self()->sp);
  abort();
}
static size_t stack_bytes(void) { return STACK + sysconf(_SC_PAGESIZE); }
void fib_spawn(uint32_t kind, int32_t fd) {
  long page = sysconf(_SC_PAGESIZE);
  char *m = mmap(0, stack_bytes(), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
  if (m == MAP_FAILED || mprotect(m, page, PROT_NONE)) abort();
  uint64_t *sp = (uint64_t *)(m + stack_bytes() - 160);
  sp[11] = (uint64_t)entry;
  pthread_mutex_lock(&G);
  if (count == MAX) abort();
  Fiber *f = &fibers[count++]; f->sp = sp; f->kind = kind; f->fd = fd; f->stack = m;
  live++; if (live > most) most = live;
  make_ready(f);
  pthread_mutex_unlock(&G);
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
    if (f->done) { munmap(f->stack, stack_bytes()); if (!--live) pthread_cond_broadcast(&work_ready); }
  }
  pthread_mutex_unlock(&G);
  return 0;
}
// Watches every socket that a fiber waits for.
static void *watch(void *a) {
  struct kevent e[64];
  for (;;) {
    int n = kevent(kq, 0, 0, e, 64, 0);
    pthread_mutex_lock(&G);
    for (int i = 0; i < n; i++) make_ready(e[i].udata);
    pthread_mutex_unlock(&G);
  }
  return a;
}
// Pauses the fiber until fd can be read or written.
static void wait_for(int fd, int16_t filter) {
  pthread_mutex_lock(&G);
  struct kevent e; EV_SET(&e, fd, filter, EV_ADD | EV_ONESHOT, 0, 0, self()->fiber);
  if (kevent(kq, &e, 1, 0, 0, 0)) abort();
  waits++; stop_here();
}
void fib_run(void) {
  alarm(10); // Ends the process if it hangs.
  signal(SIGPIPE, SIG_IGN);
  pthread_t p; pthread_create(&p, 0, watch, 0); // Ends with the process.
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

static int must_wait(void) { return errno == EAGAIN || errno == EWOULDBLOCK; }
int32_t fib_accept(int32_t l) {
  for (;;) {
    int fd = accept(l, 0, 0);
    if (fd >= 0) { fcntl(fd, F_SETFL, O_NONBLOCK); return fd; }
    if (must_wait()) wait_for(l, EVFILT_READ); else if (errno != EINTR && errno != ECONNABORTED) return -1;
  }
}
int64_t fib_read(int32_t fd, uint8_t *p, size_t n) {
  for (;;) {
    ssize_t r = read(fd, p, n);
    if (r >= 0) return r;
    if (must_wait()) wait_for(fd, EVFILT_READ); else if (errno != EINTR) return -1;
  }
}
int64_t fib_write(int32_t fd, const uint8_t *p, size_t n) {
  for (size_t done = 0; done < n;) {
    ssize_t r = write(fd, p + done, n - done);
    if (r >= 0) done += r; else if (must_wait()) wait_for(fd, EVFILT_WRITE); else if (errno != EINTR) return -1;
  }
  return n;
}
void fib_close(int32_t fd) { close(fd); }
// Listens on this machine only, on a port the system picks.
int32_t fib_listen(void) {
  struct rlimit r; getrlimit(RLIMIT_NOFILE, &r); r.rlim_cur = 10240; setrlimit(RLIMIT_NOFILE, &r);
  kq = kqueue();
  int l = socket(AF_INET, SOCK_STREAM, 0);
  struct sockaddr_in a = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
  if (l < 0 || bind(l, (void *)&a, sizeof a) || listen(l, 1024)) return -1;
  fcntl(l, F_SETFL, O_NONBLOCK); return l;
}
uint32_t fib_port(int32_t l) { struct sockaddr_in a; socklen_t n = sizeof a; getsockname(l, (void *)&a, &n); return ntohs(a.sin_port); }
uint32_t fib_most(void) { return most; }
uint64_t fib_waits(void) { return waits; }
uint64_t fib_peak_mb(void) { struct rusage r; getrusage(RUSAGE_SELF, &r); return r.ru_maxrss >> 20; }
