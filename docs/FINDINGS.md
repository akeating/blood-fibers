# Lightweight tasks in Blood: findings from 18 experiments

These experiments asked whether Blood 0.0.25 can run many tasks on a few threads, where a waiting task
does not hold a thread. They were prototypes on one Apple silicon Mac.

## Conclusions

1. **It is possible in two ways.** Fibers give each task its own stack, and work from an ordinary package.
   Pausing functions are split by the compiler, and need a small compiler patch.
2. **Fibers are faster and easier to write, because any function can pause.** Existing code can use them
   too: Blood's `http` server and client ran on fibers unchanged, with layers for `std.sys.Net`,
   `std.sys.Poll` and `std.sys.Clock`. A pause inside `provide { std.mem.Arena }`
   overwrites data, and the compiler accepts the program. The library in folder 15 detects such a pause when
   it happens and stops the program. With fibers inside `std`, as in folder 17, such a pause is correct.
3. **Pausing functions use less memory and can change threads.** They have more rules for the programmer,
   because the compiler support is unfinished. Fibers can change threads too, but that needs a small change to the
   compiler, which folder 17 has.
4. **Blood 0.0.25 contains most of the compiler support for pausing functions, but 0.0.26 removed it.** The
   patch that requests it is about 200 lines and works only with 0.0.25. Fibers do not depend on the
   removed code, so they are now the more practical of the two.
5. **The difference appears above about 254 waiting tasks, the limit of Blood's `PoolTasks` on this Mac.**
   Below it, Blood's own tasks do as well. 10,000 clients that waited at the same time are far above it:

   | `http` server, each client waits 8 s | Clients come over | Answered, of 10,000 | Memory | Threads |
   |---|---|---|---|---|
   | Fibers on four threads (three runs) | 2 s | 10,000 | 261 MB | 6 |
   | Fibers on one thread | 2 s | 10,000 | 260 MB | 3 |
   | Blood's tasks (two runs, stopped after 24 s) | 6 s | 520 and 562 | 31 MB | 255 |

   The fiber server keeps 32 loops idle and starts another whenever one takes a client.
   With Blood's tasks about 9,365 clients were refused, because macOS queues only 128 connections that a
   server has not accepted.
6. **Most of the gain at high load comes from the limit, not from fibers alone.** Blood 0.0.25 sets it in `std`, and no
   setting changes it. With a limit of 4,096 instead of 256, Blood's own tasks answered as many requests as folder 17.
   Fibers did it with less memory and, when requests made calls in parallel, a fifth to a seventh of the processor
   time. They have no such limit, which matters when a service stalls. See "Compared with a higher limit".
7. **Without a limit on tasks, a program needs one of its own for scarce resources,** such as database connections.
   When the database was the bottleneck, Blood's released version answered more requests than the other two.
8. **A server that only passes messages on is cheapest as an event loop, and actors can do it too.** In a chat server with
   10,000 clients, actors that share tasks had about the same delays as one event loop and peaked at 9 to 13 MB instead of 4 MB.
   They took 3 to 5 times its processor time. This needs no fibers. With a task for each actor, as we first built it, the
   server took 612 MB. See "A chat server".
9. **An actor does not need a task of its own.** With state and mailbox in ordinary memory, and a task only while there are
   messages, a million silent actors take about 135 MB in released Blood and on fibers. With a fiber for each, 100,000
   took 1,771 MB. The limit is then how many messages are being handled at once: messages per second times the seconds
   each one takes. Released Blood is enough up to about 250. Above that, handlers that wait partway through a message, as for an
   AI model or a slow service, need fibers or have to be split. See "Actors that share tasks".
10. **Actors suit things that hold state, handle one message at a time and often wait,** such as AI agents, workflows, game
   or editing sessions, connected devices, and accounts whose changes must happen in order. For forwarding messages they
   work, but an event loop takes less processor time.
11. **The case for fibers is narrower than the number of connections or actors suggests.** It rests on tasks that wait partway
    through their work, more than about 250 at once. A silent connection or actor needs no task, so 10,000 chat clients and
    a million actors run on released Blood.
12. **Even long waits do not need fibers if the program splits them.** With a store that takes 20 s, released Blood was as
    fast as folder 17 and used less memory, because pages gave up their task until the store answered. It took about 240
    more lines. Fibers let ordinary code and libraries that wait do the same. See "Long waits without fibers".

## The two approaches compared

| | Fibers | Pausing functions |
|---|---|---|
| How a task pauses | Switches to another stack | Saves the values it needs and returns |
| Needs | A package with C and about 20 lines of assembly | A patched compiler and additions to `std` |
| What can pause | Any function | Functions named `pausing_...`, called by others like them |
| Memory for each sleeping task | about 16 KB | about 420 bytes |
| Message there and back, one thread | 156 ns | 430 to 500 ns |
| Moving a started task to another thread | Unsafe with arenas, allocation counts and open scopes in a package. In folder 17, with its compiler, none of the checks was wrong | 0 of 40,000 checks wrong after about 15,000 moves |
| Memory of a server with 2,000 connections | 40 MB | 10 to 12 MB |
| Time for its 10,000 replies | 110 to 114 ms | 144 to 158 ms |

The memory and message figures come from folders 7 and 14. Server times include the test client's own work.

## What each experiment showed

| Folder | Finding |
|---|---|
| [1-switching](../history/1-switching) | Compiled Blood code runs on separate stacks. With checks in loops and 10 ms slices, a short task queued behind three long ones finished after 35 ms instead of 4,177 ms. |
| [2-two-threads](../history/2-two-threads) | Heap data and uncontended locks work when a fiber changes threads. Allocation counts and `@budget` limits do not: Blood keeps them per thread, so fibers are charged for each other. |
| [3-waiting](../history/3-waiting) | If a fiber pauses while it holds a lock that blocks threads, the program can hang. Locks, channels and sleep that pause the fiber avoid this. |
| [4-sockets](../history/4-sockets) | 2,000 connections ran with one fiber each on two threads. |
| [5-actors](../history/5-actors) | Mailboxes, time slices and a supervisor work. The supervisor can restart an actor after a declared failure, but a trap ends the whole program. |
| [6-owned-messages](../history/6-owned-messages) | Ownership lets Blood's own tasks pass 256 MB without copying it. |
| [7-fiber-tasks](../history/7-fiber-tasks) | Channels, sockets, timeouts, slices and locks fit in a package. A package can't make `fork` start fibers, because `fork` lends its closure only until the call returns. |
| [8-fiber-threads](../history/8-fiber-threads) | One scheduler for each thread made equal calculations 3.9 times faster on 4 threads. A message to another thread and back takes about 2,900 ns. |
| [9-shared-work](../history/9-shared-work) | A shared queue evens out unequal work, but costs more for small fibers: about 245 ns each on 4 threads, against 112 ns on 1. |
| [10-work-stealing](../history/10-work-stealing) | With a queue for each thread, small fibers cost 18 to 31 ns each on 8 threads. |
| [11-moving-fibers](../history/11-moving-fibers) | Fibers that take turns inside an arena overwrite each other's data: 1,330 of 2,400 checks were wrong. |
| [12-own-std](../history/12-own-std) | Swapping nine per-thread values at each switch corrects this for fibers that stay on their thread. It took two small files in a copy of `std`. |
| [13-compiler-pausing](../history/13-compiler-pausing) | Blood's own code for splitting functions works when it is requested. |
| [14-pausing-tasks](../history/14-pausing-tasks) | A scheduler, channels, sleep and sockets for such functions can be written in Blood, without C. |
| [15-fiber-layers](../history/15-fiber-layers) | Layers in a package make existing code pause its fiber. An unmodified `http` server answered 10,000 clients that waited at the same time. |
| [16-fiber-thread](../history/16-fiber-thread) | A package can run fibers without C or assembly of its own. The scheduler is about 350 lines of Blood. |
| [17, now `fibers`](../fibers) | With the scheduler inside `std`, ordinary `fork` starts fibers. 10,000 tasks waited on `std.sync` channels with arenas open, and 0 of 30,000 checks were wrong. An unmodified `http` server ran in such tasks without any layers. On 8 threads, 48 calculations ran 7.5 times as fast as on one. With checks in loops, a quick `http` reply beside calculating handlers took 34 ms instead of 1,290 ms on one thread. An interrupted calculation can go on in an idle thread. |
| [18, now `actors`](../actors) | Actors that share tasks need no task while they are silent. A million take about 135 MB, also in released Blood. |

## What Blood 0.0.25 already contains

Blood 0.0.26 removed the first two of these in
[pull request 8419](https://github.com/anomalyco/blood/pull/8419), which describes the code as unwired. The
time checks are still there. Folders 13 and 14 therefore work only with 0.0.25.

- **Splitting functions:** `compiler/llvm/cont_split.blood`. In the source, only tests call
  `cont_prepare_split`, so an ordinary build does not split anything.
- **Queues for paused tasks:** `std/rt/cont.blood`. The experiments did not use its scheduler parts.
- **Time checks in loops:** `compiler/llvm/preempt.blood`, described there as opt-in. Only tests call the
  functions that add them. The runtime's half is in place: a monitor sets a flag for a task that has run
  for 2 ms while others are queued, and `pool_preempt_poll` in `std/rt/sync.blood` then gives up its slot.

### The loop checks, switched on

About 40 added lines put these checks at the top of each loop in a program's own code, and Blood's ordinary
tasks then interrupted long calculations. This was a separate trial with Blood's own tasks, and none of the folders
contains it. The checks for fibers in folder 17 are different, and are described below.

| Release build | Without checks | With checks |
|---|---|---|
| Short task queued behind 3 long ones, pool of 1 | 1,623 to 1,653 ms | 6 to 8 ms |
| Short task queued behind 100 long ones, pool of 12 | about 5,000 ms | 3,300 to 3,700 ms |
| Adding up 1,000,000 numbers | 88 µs | 586 µs, or 88 µs with one check every 256 items |

64 tasks that built strings, vectors and maps gave no wrong results in release, dev, AddressSanitizer and
ThreadSanitizer builds.

**An interrupted task keeps its thread.** The runtime starts another thread for the next task, and macOS
shares the processor among them. This has two effects:

- State that Blood keeps per thread should stay correct, because an interrupted task does not share its
  thread. The trial did not test arenas, allocation counts or locks separately.
- The pool's size no longer limits how many threads calculate. With 100 long tasks, a pool of 1 grew to 19
  threads and a pool of 12 grew to 71. New threads started slowly, so the short task still waited seconds.

These checks therefore suit a few long calculations beside short tasks. They do not replace fibers or
pausing functions where thousands of tasks wait.

## What Blood would need to change

**For either approach**

1. **Refuse a pause inside `provide { std.mem.Arena }` when compiling.** The patched compiler does this for
   pausing functions. For fibers, the library in folder 15 checks before each pause, at a cost of about 15 ns,
   and stops the program. A program can use `Vec` or `std.arena.Arena` in such places.
2. **Make the waits that are not services pause the task.** `std.sync` channels and contended locks hold a
   thread, and a package can't replace them. It can replace network calls, polling and sleep, as folder 15
   does. Files and name lookup are services too, but no package has such a layer yet. Folder 17 covers all of
   these inside `std`.
3. **Switch on the time checks, once per block of work.** With Blood's own check in every step, adding up
   1,000,000 numbers took 586 µs instead of 88 µs. With one every 256 items there was no measurable cost.
   The fiber library's check, which reads a clock, took 2,011 µs and 96 µs. Folder 17 places checks this way.

**For fibers**

4. **Save and restore task state at each switch.** Folder 12 does this for nine per-thread values, which
   corrects arenas, allocation counts and `@budget` limits for fibers that stay on their thread. The rest of
   the per-thread state can remain as it is. A very small fiber then costs about 165 ns
   instead of 118 ns. Folder 17 also exchanges 24 words of the runtime's own state, and records the fiber as the
   owner of a `Mutex`.
5. **Let a layer keep the closure given to `fork`, or put the scheduler in `std`.** Existing code that uses
   `fork` and `scope` could then start fibers. Folder 17 does the second.

### Fibers inside `std`

Folder 17 needed one new file of about 1,690 lines and changes in 26 others. All of this part works with the
unchanged compiler.
Most waits in `std` go through two functions, and most wakes through two more, so few places had to change.
Sockets needed three more: the one `poll` that socket calls wait in, the one `kevent64` of `Poll.wait`, and the
turn that tasks take to accept from the same listener. A kernel queue can watch another one, so the scheduler
waits for a poller as it does for a socket.

| Release build | Fibers | Blood's `PoolTasks` |
|---|---|---|
| 10,000 tasks that wait with an arena open | 52 to 85 ms, 551 to 556 MB | 1,000 such tasks did not finish |
| One `fork` and `join` | 219 ns on 1 thread, 249 to 254 ns on 2 to 8 | 290 ns |
| Message there and back | 267 to 286 ns | 177 to 194 ns |
| 48 equal calculations | 5,167 ms on 1 thread, 2,679 on 2, 1,376 on 4, 691 on 8 | 701 ms on all 12 |

Each thread runs its own tasks and has its own queue of tasks that have not started. An idle thread takes up to
half of another's queue. With the installed compiler, a started task stays on its thread, because compiled code can
keep the address of that thread's data. A wake from another thread puts the task on a list that its own thread empties.

The step to several threads needed most care where a task begins to wait while another thread wakes it. The task
puts itself on the list, and then reads the value again before it pauses. Six such steps were removed or changed,
one at a time. The tests failed in five cases and did not finish in the sixth.

Blood's own tests for tasks and locks, 375 in 12 files, pass with the changed `std`, apart from 4 that Blood
skips. To run the same tests on fibers, two things were changed in a copy: loops that wait for other workers give
way, and the layer reports 16 workers. 370 then pass. Of the other 5, 4 have a task that loops without waiting, on
the thread that also has to run the task it needs, and 1 expects each item on a thread of its own.

Blood's 143 tests for sockets and pollers also passed with the changed `std`. One of them failed about half the time
in earlier runs, with the original `std` too. 98 of them are in the two files that start tasks. With those tasks on
fibers, 96 pass. The other 2 count how often a wait gives its thread to the pool, which fibers don't do.

| 10,000 `http` clients, each waits 8 s, all come within 2 s | Answered | Memory | Threads |
|---|---|---|---|
| Ordinary `fork`s on fibers in folder 17 | 9,875 | 428 MB | 1 |
| The same on more threads | 9,873, 8,710 and 6,949 | 422 to 430 MB | 2, 4 and 8 |
| The same code on `PoolTasks` (stopped after 11 s) | 254 | 31 MB | 255 |
| The layers of folder 15, also with all loops started in advance, on one thread | 9,852 | 261 MB | 3 |

More threads answered fewer clients here, because all 10,100 loops are started in advance and watch the same
listener. One quick request took 0.5 ms of processor time with 100 idle loops, and 30 ms with 10,000, on one
thread. On 8 threads it took 1.2 ms and 99 ms. Folder 15 avoided this by starting loops as clients came.

**Files and name lookup use helper threads.** The system can't report when a disk read will finish, and
`getaddrinfo` returns only when it has an answer. The fiber hands such a call to a helper thread and pauses. What
the call borrows stays valid, because the fiber waits inside it. Child processes, signals and pipes need
no helper in most cases, because a kernel queue can report them.

| Release build, on one thread | Before | With helper threads | `PoolTasks` |
|---|---|---|---|
| 50 lookups of names that don't exist | 1,951 ms | 124 ms | 150 ms |
| 500 tasks that each save a file | 5,012 ms | 3,037 ms | 2,473 ms |
| Longest gap of a 1 ms clock beside those saves | 20.0 ms | 2.2 ms | 1.7 ms |
| Reading a small file, one task | 9.5 µs | 14.3 µs | 8.9 µs |

These are single runs, except the last row. Handing over a call costs about 5 µs, which matters most for small files
that are already in memory.

Blood's own tests for files, name lookup, child processes, signals, sockets and pollers pass with this `std`, and
132 of them also with their code on fibers. One test fails, and it fails with the original `std` on this Mac too: it
takes range locks, and the system refuses one. Eight steps of the new code were removed or changed, one at a time,
and each time a test failed.

**Checks in loops let long calculations take turns.** `compiler.patch` adds them, in one new file of about 350 lines
and 13 lines in three others. Compiled code reads one word of memory for each 1,024 steps of an innermost loop, or 16
if the loop calls functions, and at each step of other loops. A monitor thread sets the word when a task has run for
2 to 4 ms.

| Release build | Without checks | With checks |
|---|---|---|
| A 5 ms sleep beside three long calculations, one thread | ended after 179 to 272 ms | 7 to 9 ms |
| `http`, quick reply beside 4 calculating clients, one thread | 1,290 ms | 34 ms |
| The same on 4 threads, slowest reply | 314 to 361 ms | 14 to 16 ms |
| Adding up 1,000,000 numbers | 87 to 100 µs | 88 to 110 µs |
| Changing 1,000,000 numbers in a list | 376 µs | 412 µs |
| 1,000,000 loops of 5 steps | 2,057 µs | 2,475 µs |
| `fib(30)` | 2,296 µs | 2,342 µs |

A first version made 48 calculations on 12 threads take 2,260 ms instead of 526 ms. Each time slice let a thread start
one more task, and a started task could not move then, so one thread soon had most of them. Now a thread that has interrupted
tasks waits before it starts another, and compares its number with the other threads'. The times are equal again.

With the checks in Blood's own test code too, 373 of the 375 tests pass on fibers, against 370 without them. One of
the other 2 passed in 11 of 12 runs on its own. It uses a pretend poller that never waits, and the loop that asks it is in
`std.sync`, which gets no checks. The other expects a thread for each item. Of 1,775 tests of the compiler's code
generation, 1,766 pass. The other 9 expect a loop without calls, or a function with a loop to have no effects.

ThreadSanitizer runs on 3 threads found two faults in the earlier scheduler, both corrected: a value that two threads
used without an atomic access, and a message about a deadlock when there was none, in 5 of 16 runs of one test.

**In a server that does several kinds of work, fibers helped when many requests waited, and otherwise did about as
well as Blood's own tasks, with more memory.** `shop` runs `http` with one loop for all connections and a `WorkerPool` for the handlers, the arrangement that
`http` provides for slow handlers. Of 100 requests, about 71 read a file, score 4,000 goods, ask a stock server and
keep their scores in an arena meanwhile. 24 only read a file, 4 save one, and 1 calculates for about 165 ms. Both
sides run the same code. `http` allows 190 workers with `PoolTasks`, and the fibers had 1,500, or 4,000 in the last
row.

| Requests, stock server's time | | Fibers | `PoolTasks` |
|---|---|---|---|
| 1,000 a second, 50 ms | Answered | 6,000 of 6,000 | 6,000 of 6,000 |
| | 99 of 100 orders within | 57 to 59 ms | 55 to 64 ms |
| | 99 of 100 file reads within | 0.7 to 1.7 ms | 0.7 to 3.1 ms |
| | Slowest report | 177 to 179 ms | 177 to 181 ms |
| | Memory | 80 to 84 MB | 40 MB |
| 1,000 a second, 1,000 ms | Answered | 6,000 of 6,000 | 4,080 and 4,083 |
| | Half of the file reads within | 0.4 ms | 5,896 ms |
| 3,000 a second, 1,000 ms | Answered | 12,000 of 12,000 | 3,553 and 3,560 |

The first two loads ran at least twice on each side for these figures, and the last ran once on fibers. Requests count as unanswered 10
seconds after the last one was sent. No answer was wrong on either side. With `PoolTasks`, all 190 workers soon
waited for the stock server, so requests that did not need it waited too.

In a first version, 99 of 100 file reads on fibers took up to 12 to 16 ms, and the slowest report 332 to 376 ms. With 3
reports in 100 requests the slowest took 1.1 to 2.4 s, against 0.19 s with `PoolTasks`, while most CPUs were idle. A
started fiber could not move, so the choice of the worker decided which thread did the job. Two things in `std` made that
choice uneven, and both are changed:

- **A message went to the worker that had waited longest,** also when its thread was busy. It now goes to one whose
  thread has nothing else to do, if one is found among 32 waiting tasks. The next message continues the search from
  there.
- **The workers all started on 6 or 7 of the 12 threads.** 1,000 of them started within about 0.5 ms, before the other
  threads existed. A queue of new tasks now calls one more thread for each 16 tasks.

| 3 reports in 100 requests | Slowest report |
|---|---|
| Neither change | 1.1 to 2.4 s |
| Only the choice of the worker | 345 and 450 ms |
| Only the earlier threads | 474 and 695 ms |
| Both | 188 to 327 ms |
| `PoolTasks` | 186 to 191 ms |

The time for a message and for a `fork` did not change. What remains is an order whose thread is busy when the stock
server replies. It waits for that thread: with 3 reports in 100 requests, 99 of 100 orders took up to 67 to 72 ms,
against 61 to 62 ms with `PoolTasks`. Without the checks in loops, 99 of 100 file reads took up to 285 ms on fibers.

**A calculation that has started can go on in another thread.** This took two changes that need each other:

- **The compiler looks up a thread's data afresh each time.** LLVM takes the address to be the same everywhere in a
  function and keeps it across calls. The patch puts the lookup in a form that LLVM does not merge: the same four
  instructions, for arm64 macOS only. It is about 25 lines in two files.
- **The scheduler hands interrupted tasks to workers that sleep,** at the end of each time slice. Such a task was
  stopped by a check in a loop of ordinary code, so it is not in the middle of a wait or a lock of `std`.

`./tests/long/rel moves` runs 48 tasks that calculate with an arena open, strings, a map, errors, a `Mutex` held during a
calculation, and `fork`s of their own. With the scheduler changed and the compiler not, all 6 runs on 4 and 12 threads
crashed. With both, nothing was wrong in any run on 2, 4 and 12 threads, in release, dev, AddressSanitizer and
ThreadSanitizer builds, apart from the crashes inside ThreadSanitizer described below. Up to 57 times per run, a task
was on another thread than before. With slices of 50 µs that was about 940 to 1,320 times on 12 threads, and nothing
was wrong in 36 runs.

| `shop`, 1,000 requests a second, 3 in 100 are reports (3 runs each) | Tasks stay | Tasks can move | `PoolTasks` |
|---|---|---|---|
| Slowest report | 286 to 365 ms | 182 to 183 ms | 200 ms |
| 99 of 100 orders within | 68 to 71 ms | 66 to 68 ms | 63 ms |
| Memory | 97 to 98 MB | 94 to 100 MB | 40 MB |

The three versions took turns, so these figures differ from those above. Orders gained little, because a task that waited
goes on in the thread it waited in.

| Release build | Tasks stay | Tasks can move |
|---|---|---|
| One `fork` and `join` | about 262 ns | about 320 ns |
| Message there and back | about 285 ns | about 328 ns |
| The calculations in the table about loops | | no difference |

ThreadSanitizer keeps a list of calls for each thread, which overflowed when tasks changed threads: 6 of 7 long runs
crashed inside the tool. The scheduler now tells it about each switch, and all 6 long runs passed without a report.
Blood's own tests for tasks and locks give about the same results as before: 373 of 375 passed on fibers in one run
and 374 in the last. The two that failed are the two described above. Of 2,910 tests of the compiler's code generation
and output, 2,899 pass. Nine of the others are those that the loop checks changed, and the last two fail with the
original source too.

Five steps of the new code were removed or changed, one at a time. The tests noticed two. Two more crashed only when a
delay of 200 µs was added at the end of a task: they keep a stack from being freed while another thread still uses it.
The fifth has no effect but to keep a scheduler's memory longer.

### Compared with a higher limit

Three versions ran the same two servers: Blood 0.0.25 as released (*standard*), the same with a limit of 4,096 tasks
that run or wait at once (*raised*, two changed lines), and folder 17 (*modified*). In `http`'s `WorkerPool` that allows
190, 3,070 and any number of workers. The limit counts tasks: an idle worker is one, and so is each `fork` in a handler.
The clients and the simulated services ran on the same Mac. No answer was wrong. Requests without an answer count as the
slowest, and the figures are the middle of the runs.

**Long waits at low traffic.** Half of the requests wait 20 s for a store, a stand-in for an AI model. The figures are for
half of the ordinary pages, which do not use it (2 runs of 60 s).

| Requests a second | Standard | Raised | Modified |
|---|---|---|---|
| 10 | 14 ms | 14 ms | 14 ms |
| 20 | 1.9 s | 14 ms | 14 ms |
| 40 | 32 s, and 22% of all requests had no answer | 14 ms | 14 ms |

**A typical web application.** `site` answers 80 of 100 requests with a page that takes four queries of 2 ms and a cache
call. A quarter of the pages also use a store. All queries share 20 connections, and a request gives up when none is
free for 2 s. The other requests only read a file (3 runs of 8 s, calls in turn).

| 99 of 100 file reads within | Standard | Raised | Modified |
|---|---|---|---|
| 2,000 a second, store takes 100 ms | 1.2 ms | 1.4 ms | 1.1 ms |
| 500 a second, store takes 1 s | 3.2 ms | 3.7 ms | 3.8 ms |
| 1,000 a second, store takes 1 s | 620 ms | 3.1 ms | 3.7 ms |
| 2,000 a second, store takes 1 s | 8.9 s | 1.2 ms | 1.3 ms |
| 500 a second, queries take 20 ms | 3.9 s | 4.7 ms | 4.2 ms |

| Requests answered | Standard | Raised | Modified |
|---|---|---|---|
| 3,000 a second, about as much as the database can do | 100% | 98.7% | 98.5% |
| 500 a second, queries take 20 ms | 94% | 74% | 71% |

In the last two rows, the 190 workers of the released version held requests back before they reached the database. In
the others all requests competed for the 20 connections, and many gave up after some of their queries had run.

| 2,000 a second, store takes 100 ms | Standard | Raised | Modified |
|---|---|---|---|
| Memory | 33 MB | 263 MB | 121 MB |
| Threads | 193 | 3,073 | 16 |
| Processor time per request, calls in turn | 0.12 ms | 0.18 ms | 0.13 ms |
| Processor time per request, calls in parallel | 0.37 ms | 1.35 ms | 0.18 ms |

With 64 workers instead of 190, which leaves more room for `fork`s, the released version did not answer 27% of the
requests at 1,000 a second with a store that takes 1 s.

**Heavier handlers.** In `shop`, with a stock server that takes 1 s (5 runs of 20 s):

| Requests a second | Answered: standard | Raised | Modified | Memory: raised | Modified |
|---|---|---|---|---|---|
| 250 | 100% | 100% | 100% | 251 to 266 MB | 131 to 136 MB |
| 1,000 | 39% | 100% | 100% | 411 to 444 MB | 244 to 247 MB |
| 3,000 | 13% | 99.98% | 99.95% | 595 to 598 MB | 298 to 302 MB |

- **Highest rate:** the processor limited both. At 3,500 a second the raised version answered everything and the modified
  one 98.0 to 99.9%. It used 3 to 4% more processor time per answer at 3,000.
- **A stock server that takes 5 s,** 1,000 requests a second: about 3,600 orders wait at once, more than 3,070. Half of the
  file reads then took 669 ms in the raised version and 1.0 ms in the modified one, which had 12,000 workers.
- **A stock server that stops for 10 s,** 1,000 requests a second: the raised version failed 1,201 to 1,585 of 30,000
  requests, and the modified one 0 or 1. The released version answered all, but half of the file reads waited up to 9.4 s.
  The modified version used 841 to 843 MB with its 12,000 workers, the raised one 570 MB.
- After that stop, a few requests took about 16 s in the modified version. The cause was not found.

The released version is enough where few tasks wait: at 1,000 requests a second in `shop`, all three were equally fast up
to a delay of 200 ms. A limit that can be set would be a small change to Blood with much of the benefit.

### Long waits without fibers

`site split` runs on released Blood. A worker makes the short calls of a page. A page that needs the store is then handed
to an actor of folder 18, and the worker is free. One task makes all calls to the store with `http.ClientReactorCore`,
the event-driven client of the `http` package, and gives each answer to the page's actor. The server has returned
`Outcome.Pull` for the page, which holds no worker, and sends the rest of the reply after `ServerHandle.wake`.

Half of the requests wait 20 s for the store. The figures are the middle of 2 runs of 60 s, and at 200 a second of 3 runs of
30 s. Delays are for half / 99% of the pages that do not use the store. No answer was wrong.

| Requests a second | | Released, waiting handlers | Released, split | Folder 17 |
|---|---|---|---|---|
| 20 | Delay | 1.9 / 4.6 s | 13 / 17 ms | 14 / 18 ms |
| | Memory | 32 MB | 19 MB | 122 MB |
| 40 | Delay | 32 s / no answer | 14 / 20 ms | 14 / 20 ms |
| | Answered | 78% | 100% | 100% |
| | Memory | 40 MB | 20 MB | 124 MB |
| 200, about 2,000 wait at once | Delay | not run | 13 / 19 ms | 13 / 20 ms |
| | Memory | not run | 35 MB | 419 MB with 12,000 workers, 137 MB with 3,070 (1 run) |
| | Processor time for each answer | not run | 1.65 ms | 1.30 ms |

- **Code:** `outside.blood` with 83 lines makes calls for anyone, and `pages.blood` with about 165 has the pages and the
  start of the server. The waiting version has a function of 8 lines for the call and one line that uses it.
- **Errors:** the status 200 goes out before the wait. If the store fails, the reply is cut off. The waiting version
  answers 503.
- **Limits:** a call for a client that has left goes on until the store answers. Each wake makes the server look at all
  pages that wait. There are places for 20,000 pages. Only one slow call for each page was tested.
- **Checks:** `compare/split_checks.py` tests a store that fails, stops halfway, answers in pieces or is not there, and
  300 clients that leave at three different times. All 14 checks pass in release, AddressSanitizer and ThreadSanitizer
  builds, and in 12 runs with four copies at once.
- **A fault that was corrected:** the worker used to add a page to the list of promised replies. If the client left during
  the short calls, `http` reported the close first and then dropped the worker's result without a call, so the page
  stayed in the list. In a test made for this, all 300 pages stayed, and the store was called for each. Now the first
  `pull` adds the page and starts the store call, which `http` makes only for a client that is still there. What a page
  needs from its worker must fit in the 8 bytes of a `FlightId`. The figures above were measured before this. In two short
  runs of each at 200 a second, delays, memory and processor time were about the same.
- **A limit of macOS:** only 128 connections can wait to be accepted, whatever number `listen` asks for, and the rest are
  reset. The check with 200 pages at once therefore failed in some runs, because its stand-in store accepted too late. The
  script now starts 100 at a time.

### A chat server

`chat` is one WebSocket server written three times. Rooms have 10 members, and each text of 60 bytes goes to all of them.

- **Event loop:** one loop on one thread, with a poller. 139 lines.
- **Actors that share tasks:** rooms and clients are actors of the library in folder 18, and 24 tasks handle all their
  messages. One more task watches the sockets and tells an actor when its socket is ready. 215 lines, and 171 for the
  library.
- **A task for each actor:** the first design. Each room has a task, and each client has one that reads and one that
  writes. 148 lines.

The three share about 50 more lines. The first two run on released Blood. In all 36 runs of the table every member got every text,
in the same order. The figures are the middle of 3 runs. Processor time is for the 6 to 10 s of chat, and peak memory is
the peak footprint that macOS reports.

| Clients, texts delivered a second | | Event loop, released Blood | Shared tasks, released Blood | Shared tasks, fibers |
|---|---|---|---|---|
| 1,000, 10,000 | Delay, half / 99% within | 0.32 / 1.3 ms | 0.36 / 1.3 ms | 0.33 / 1.3 ms |
| | Processor time, 8 s | 0.9 s | 4.6 s | 3.1 s |
| | Peak memory | 1.5 MB | 8.4 MB | 11 MB |
| 1,000, 40,000 | Delay, half / 99% within | 0.26 / 1.5 ms | 0.21 / 0.8 ms | 0.19 / 0.7 ms |
| | Processor time, 6 s | 1.2 s | 9.5 s | 4.2 s |
| | Peak memory | 1.5 MB | 8.5 MB | 12 MB |
| 5,000, 10,000 | Delay, half / 99% within | 0.33 / 3.7 ms | 0.38 / 3.5 ms | 0.35 / 3.5 ms |
| | Processor time, 8 s | 1.0 s | 4.3 s | 2.9 s |
| | Peak memory | 2.9 MB | 8.8 MB | 12 MB |
| 10,000, 10,000 | Delay, half / 99% within | 0.33 / 7.7 ms | 0.37 / 7.1 ms | 0.35 / 6.2 ms |
| | Processor time, 10 s | 1.2 s | 5.7 s | 3.6 s |
| | Peak memory | 4.3 MB | 9.4 MB | 13 MB |

- **Memory no longer decides between them.** With a task for each actor, 10,000 clients took 612 MB on fibers. Released
  Blood had room for about 120 clients in that design, and now serves 10,000.
- **Actors cost 3 to 8 times the processor time of the event loop.** A likely cause is that every text passes through a
  mailbox and the one queue that all tasks share. This was not examined.
- **Fibers are not needed here,** because no handler waits partway through a message. They took 32 to 55% less processor
  time than released Blood's tasks, and 3 to 4 MB more memory.
- **With 10,000 silent clients,** the actors used 0.8% of one core on released Blood and 1.4% on fibers.
- The program that plays the clients ran up to 10 ms late with 10,000 of them, so the 99% figures there say little
  about the servers.
- The event loop now gives a client's buffers back when they are empty, as the actors do. Before, it kept about 5 KB for
  each silent client, and 10,000 took 57 MB.
- `shared.blood` makes room for at most 20,000 clients when it starts.
- A client that waits for something else, such as a database, would stop everyone in this event loop. With actors it
  would hold one of the 24 tasks. That case was not measured.

**The first design, with a task for each actor,** gave these figures (middle of 3 runs, resident memory, event loop as it
was then):

| Clients, texts delivered a second | | Event loop | Fibers | Tasks, limit raised |
|---|---|---|---|---|
| 1,000, 40,000 | Delay, half / 99% within | 0.23 / 1.4 ms | 0.20 / 0.8 ms | 0.28 / 0.9 ms |
| | Processor time, 6 s | 1.2 s | 4.4 s | 35.6 s |
| | Memory with all clients | 7.5 MB | 70 MB | 145 MB |
| | Threads | 1 | 9 | 2,102 |
| 10,000, 10,000 | Delay, half / 99% within | 0.31 / 6.9 ms | 0.54 / 8.0 ms | |
| | Processor time, 10 s | 1.3 s | 5.6 s | |
| | Memory with all clients | 57 MB | 612 MB | |

Each client kept two stacks, about 33 KB, and a queue with room for 256 messages, which was more than needed. With messages this small, a
thread for each task cost 5 to 8 times the processor time of fibers. The heavier handlers of `shop` had hidden this.

**It showed a fault in the socket waits of folder 17, now corrected.** As in Blood's own `std`, a wait in a scope came
back every 20 to 250 ms to see whether the scope was cancelled. With many silent connections this took most of the
processor time. A cancel now wakes the task, as it does for channels, and such a wait lasts until then. The change is
about 70 lines in three files of `std`.

| Fibers, 10,000 clients (one run before) | Before | After |
|---|---|---|
| Processor use while all are silent | 207% of one core | 0.0% |
| Processor time for 10 s of chat | 44.8 s | 5.6 s |
| Clients connected | 9,964 | 10,000 |
| Half of the texts within | 10.4 ms | 0.54 ms |

A first version of the change lost a wake-up when a cancel and data came at the same moment. A new test that lets
the two race failed in 4 of 28 runs with ThreadSanitizer, and in none of 51 after the correction. The other tests of
folder 17 pass, and Blood's 119 tests for sockets and pollers give the same results on fibers before and after.

The figures for `server`, `shop` and `site` are from before the change. Two loads of `site` ran once each after it and
gave about the same figures. `shop` became a little slower near the limit of the processor: at 3,000 requests a second
with a stock server that takes 1 s, half of the orders took 1,005.7 ms instead of 1,003.2 ms, half of the reports 217 ms
instead of 195 ms, and an answer 2.40 ms of processor time instead of 2.36 ms (4 runs each, in turns). A likely cause is
that each wait now takes the lock of its scope twice, and all workers share one scope. This was not examined.

### Actors that share tasks

Folder 18 is a library in ordinary Blood, with no change to `std` or the compiler. The same file runs on released Blood
and on the fibers of folder 17. It has four layers, each with its own size:

| Layer | What sets its size | Cost |
|---|---|---|
| Actors | The things that a program models | State and mailbox, about 135 bytes here with 32 bytes of state |
| Tasks | Messages that are being handled at once, including those that wait | about 17 KB each on fibers |
| Threads | The cores | |
| Cores | The machine | |

A send to a silent actor puts its number in a queue. A task takes it, handles up to 32 messages and leaves the actor
again. Only one task has the state at a time, so a handler needs no lock and can wait.

A million actors got messages at random. The figures are the middle of 3 runs, in which messages came for 3 s:

| Messages a second, wait in each | | Released Blood | Fibers |
|---|---|---|---|
| None, all silent | Peak memory | 132 MB | 134 MB |
| 16,700, 10 ms | Half / 99% done within | 12 / 12 ms | 11 / 12 ms |
| | Peak memory | 152 MB | 155 MB |
| 250, 1 s | Half / 99% done within | 1.0 / 1.0 s | 1.0 / 1.0 s |
| | Peak memory | 152 MB | 155 MB |
| 1,000, 1 s | Half / 99% done within | 4.7 / 9.2 s | 1.0 / 1.0 s |
| | Peak memory | 153 MB | 168 MB |
| 16,700, 1 s | Half / 99% done within | not run | 1.0 / 1.3 s |
| | Peak memory | not run | 454 MB, with about 16,760 tasks |

At 1,000 a second, released Blood falls behind for as long as the messages come. At 16,700 with 1 s, the 1.3 s is for messages
to an actor that was still busy with another one. Peak memory is what macOS reports as the peak footprint of the process.
In the runs with messages, about 17 MB of it is for the measurement and for room for answers: the same program with only
1,000 actors peaked at 17 MB. Each task that waits on fibers adds about 18 KB. For comparison, 100,000 actors with a fiber each peaked at 1,769 MB.

- **Cost of a message:** 130 ns with one task on released Blood and 184 ns on fibers. With 24 tasks that do nothing else it
  is about 750 ns, because all tasks take actors from one queue. With 60 µs of work in each message, 24 tasks on 12 cores
  were 10 times as fast as one task.
- **Tasks to start with:** 12 tasks on fibers used about 3 of 12 threads. 24 or more used all of them.
- **Questions between actors:** `ask` sends a message with a ticket and waits for the answer, for a limited time. Three
  actors that would wait for each other in a circle get an error at once instead. This works only if the actor that has
  the ticket answers it. A ticket that is passed on ends with the time limit.
- **A question holds two tasks,** one that asks and one that answers. When 500 actors asked 500 others at once, released
  Blood answered 256 and 244 gave up after 5 s, because its 254 tasks were all waiting. Fibers answered 10,000 such
  questions in about 80 ms, with a peak of 194 MB. With 500 questions the peaks were 8 MB and 22 MB (one run).

The ten tests pass on both versions in dev, release, AddressSanitizer and ThreadSanitizer builds. One of them was added after
a deliberate fault had passed the other nine. Four of four faults now make a test fail.

Mailboxes have no limit. Actors can't be added or removed while they run, and all of them have the same type of state and
message. A trap in a handler ends the program. None of this was compared with Erlang by measurement.

### Other changes that Blood would need

**Library builds need the compiler's help.** They keep a list of the frames that catch traps, one list per thread,
and `std` can't exchange it. Folder 17 therefore runs tasks without such a frame, so a trap in one ends the program.
Released Blood does more here: in a library called from Python, a trap inside a `PoolTasks` task was reported to the caller,
and later calls worked. What the trapped code held was not freed: 300 calls that trapped while they held 1 MB each
left about 320 MB.

**For fibers that move between threads**

6. **Look up per-thread data again after a pause.** Compiled code now keeps the address, so a moved fiber
   uses the data of its old thread. A package or a changed `std` can't correct this. Folder 17 changes the compiler's
   output for it, on arm64 macOS only. Other targets need a form of their own.

**For pausing functions**, if that code returns

7. **Mark them in the function's type.** The patch goes by name. An ordinary function that calls a pausing
   one through a function value is not detected, and continues with an empty result.
8. **Track which results can point into the stack.** The compiler now refuses to keep most results of
   ordinary calls across a pause. This was the most frequent obstacle when writing tasks.
9. **Allow larger arguments and lending.** A value passed to a function that may pause must fit in 24 bytes,
   and a slice can't be lent to one.
10. **Use smaller blocks.** Each paused run takes at least 4 KB in folder 13. With room for 160 bytes in the
    run itself, 100,000 paused tasks took 42 MB instead of 547 MB.
11. **Free what an abandoned task owns.** Its strings and vectors are not freed now.

## Possible compiler defects

None of these has been reported. The second applies only to 0.0.25.

- **A copy when matching a `linear enum`.** Matching a variant with several fields copies its `Vec`.
  Matching a variant that holds one struct does not. This happens in the unmodified compiler.

  ```blood
  linear enum Job { Shout { text: Vec<u8>, reply: std.sync.Sink<Vec<u8>> } }   // copies `text`

  linear struct Request { text: Vec<u8>, reply: std.sync.Sink<Vec<u8>> }
  linear enum Job { Shout(Request) }                                           // does not copy
  ```

- **`lacks a ScratchAlloca`.** With the patch, some pausing functions fail to build with this internal
  error. The compiler tries to save a value that is only needed briefly. Moving the code after the pause
  into its own function avoided it each time.

## Limits of these results

- Everything ran on one Apple silicon Mac. The fiber code works only on that processor type.
- In folder 17, a task changes threads only if a check in a loop interrupted it and another thread sleeps. A task that
  waited goes on in the same thread. C code that depends on its thread is not protected, and a task that is interrupted
  in a function called from C was not tested.
- Long C functions and short file calls such as `rename` still stop the thread in folder 17. Without its compiler, so
  does any task that never waits, and no started task can move.
- Two changes in folder 17 have no test that fails without them: the wake of the next task that wants to accept, and the
  early start of threads for a long queue. The table above shows the effect of the second.
- When other programs use the CPUs while a pool of workers starts in folder 17, the workers can start on a few threads,
  and they stay there unless one of their calculations is interrupted.
- The comparison with a higher limit used simulated services, with the clients on the same Mac. Real databases, long runs
  and clients on another computer were not tested.
- C libraries that block were not tested with either approach, and files only in folder 17. `http` was tested on fibers only.
  Blood's `pg` and `redis` packages wait through the same services, but that comes from reading their code.
- In folder 15, each `http` loop serves one connection, because `http` calls handlers from its loop. Starting
  10,100 loops in advance used 4 times the processor time of starting them as clients came.
- The fibers were run only on 0.0.25. On 0.0.26, only the arena problem was checked.
- Pausing tasks have no locks. Using a channel after its release, or a connection after it is closed, is
  not detected.
- Many small pausing tasks on many threads were not measured. They share one queue, which was slow for
  small fibers in folder 9.
- 1,942 of Blood's code generation tests passed with the patch. One condition in it was changed later for
  folder 14. The checks of folders 13 and 14 pass with that change, but the 1,942 tests were not run again.
- The loop checks were tried with one small program. They skip loops in `std` and functions that use an
  arena, and work only in programs that use the task pool. Blood's own tests were not run with them.
- In folder 3, `Mutex` once reported the wrong holder before the fiber had moved. The cause was not found.

[EXPERIMENTS.md](EXPERIMENTS.md) explains how to build each folder and lists more figures and limits.
