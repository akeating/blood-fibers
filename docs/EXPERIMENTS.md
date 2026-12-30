# Fiber experiments

Prototypes for learning. They show how Blood code could run as lightweight tasks that are paused and
resumed. Folders 1 to 12 do this with no change to the compiler. Folder 13 changes it, to try the
unfinished pausing code that Blood already contains. Folder 14 builds a scheduler on that. Folder 15 goes
back to the library of folder 10, with no change to Blood. Folder 16 replaces the C scheduler. Folder 17
moves that scheduler into a copy of Blood's standard library. Folder 18 is an actor library that runs with or
without it. They were built only on Apple silicon Macs. Each folder is a package or a workspace of its own, so run
`blood check` and `blood test` inside it.
Blood 0.0.26 removed the pausing code, so folders 13 and 14 need Blood 0.0.25.

Folders 1 to 16 are in `history`. Folder 17 is now `fibers`, with its tests in `fibers/tests` and its servers and
measurements in `fibers/benchmarks`. Folder 18 is now `actors`.

[FINDINGS.md](FINDINGS.md) summarises what they showed and what Blood would need to change.

| Folder | Shows | Run with |
|---|---|---|
| `1-switching` | Switching stacks, and pausing long loops with a timer flag | `./rel` |
| `2-two-threads` | What breaks when a fiber moves between threads | `./rel N`, N from 0 to 4 |
| `3-waiting` | A lock, a channel and a sleep that pause the fiber, not its thread | `./rel KIND COUNT`, such as `./rel 4 10000` |
| `4-sockets` | A server with one fiber per connection | `python3 client.py ./rel` |
| `5-actors` | Mailboxes, time slices and a supervisor | `./rel supervise`, or `flaky`, `polite`, `rude`, `ring`, `trap` |
| `6-owned-messages` | Sending buffers between actors without copying them, using Blood's own tasks and channels | `./rel` |
| `7-fiber-tasks` | A small fiber library with its own channels, sockets and locks, used from ordinary Blood code | `./rel messages`, or `fibers`, `tasks`, `timeouts`, `slices`, `cost`, `locks`, `relock`, `deadlock`, `nested`. For the server: `python3 ../4-sockets/client.py ./rel serve` |
| `8-fiber-threads` | The library from folder 7 with one scheduler per thread, and messages, locks and listeners shared between them | `./rel scale`, or `uneven`, `messages`, `locks`, `deadlock`. For the server: `python3 ../4-sockets/client.py ./rel serve` |
| `9-shared-work` | The library from folder 8, where a free thread starts the next fiber, and a fiber can start others with `Fib.spawn` | `./rel balance`, or `tree`, `messages`, `locks`, `deadlock`. For the server, with one fiber per connection: `python3 ../4-sockets/client.py ./rel serve` |
| `10-work-stealing` | The library from folder 9 with a queue for each thread. A thread with nothing to do takes fibers from another's queue | The same modes as `9-shared-work`. `./rel tree` compares 1, 2, 4 and 8 threads |
| `11-moving-fibers` | The library from folder 10 with `run_moving`, where a calculation that has started can also change threads, and probes of what that breaks | `./rel started`, or `probes`, `probe-tasks`, and the modes of folder 10 |
| `12-own-std` | The library from folder 11 with a changed copy of Blood's standard library, which gives each fiber its own arena, allocation counts and budget | Run `./setup.sh` once if there is no `std` folder. Then `blood build fibers.main --release -o ./rel` in the folder itself, and `./rel arenas`, `probes` or the modes of folder 11 |
| `13-compiler-pausing` | Functions that the compiler splits at their calls, so that they can pause without a stack of their own | Run `./setup.sh` once, which takes about a minute. Then `./run.sh` for the demo and `./check.sh` for the small cases, both with `--dev` if you like |
| `14-pausing-tasks` | A scheduler for the functions of folder 13, with channels, sockets, time limits and sleep, written in Blood | Run `./setup.sh` in folder 13 and then here. Then `./run.sh checks`, or `messages`, `owned`, `sleep`, `calculate`, `scale`. For another build: `./run.sh --tsan checks`. For the server, after `./run.sh`: `python3 ../4-sockets/client.py ./rel serve`, or `serve 4` for 4 threads |
| `15-fiber-layers` | Layers for `std.sys.Net`, `std.sys.Poll` and `std.sys.Clock` that pause the fiber. Blood's `http` package runs on them unchanged, and so do handlers that wait through those services | `python3 client.py 200 5 0.2 -- ./rel spare 32 1`, which starts server loops as clients come. Replace `spare 32 1` with `fibers 230 1` for a fixed number of loops, `threads 230 1` for the same on four threads, `threads8 230 1` for eight, `tasks 230 1` for Blood's own tasks, or `plain 1 1` for one loop. Put `/query` or `/proxy` after `0.2` for handlers that ask a second server. For 10,000 clients that wait at once: `python3 crowd.py 10000 2 12 ./rel spare 32 1` |
| `16-fiber-thread` | A thread that runs fibers, written in Blood only: no C file and no assembly. It has channels, sleep and timeouts, and sleeps when no fiber can run | `blood build fibers.main --release -o ./rel`, then `./rel`, `./rel messages`, `./rel sleep 10000`, `./rel idle` or `./rel deadlock` |
| `fibers` | A changed copy of Blood's standard library in which ordinary `fork`, `join`, channels, locks, sockets, pollers and `Clock.sleep` use fibers, and each fiber has its own arena. File calls and name lookup run on helper threads, so only the task that makes them waits. `server` runs Blood's `http` package on it unchanged. `compiler.patch` adds checks to loops, so that long calculations take turns, and lets an interrupted one go on in an idle thread | Run `./setup.sh` once if there is no `std` or `blood-fibers`. It makes what is missing, and the compiler takes about a minute. For the checks, put `./with-checks.sh` in place of `blood`: `./with-checks.sh build long.main --release -o ./tests/long/rel`, then `BLOOD_THREADS=1 ./tests/long/rel slices`, or `cost`, `late`, `loops`. `./tests/long/rel moves` shows tasks that change threads. The rest also works with the installed `blood`, without the checks: `blood build demo --release -o ./tests/demo/rel`, and `./tests/demo/rel wait 10000 fibers`, or `messages`, `forks`, `sleep`, `scale`, `tree`, `pairs`, `deadlock`. `BLOOD_THREADS=1` in front limits it to one thread. With `pool` in place of `fibers`, the same code runs on Blood's own tasks. For the server, build with `blood build server --release -o ./benchmarks/server/rel`, go to `server`, and run `python3 client.py 200 4 1 -- ./rel fibers 230` or `python3 crowd.py 10000 2 11 ./rel fibers 10100`. `python3 heavy.py 6 ./rel fibers 100` times quick replies beside handlers that calculate |
| `actors` | Actors with state and mailbox in ordinary memory, which borrow a task while they have messages, and can ask each other questions. It runs on released Blood | `./rel waits pool 1000000 1000 3 1000 4000`, or `rest`, `quick`, `asks`, `own`, as `main.blood` explains. `./fibers.sh` builds the same library on folder 17, and then `./fibers/rel waits fibers 1000000 1000 3 1000 4000`. For memory: `python3 rest.py ./rel rest pool 1000000` |

Build one from inside its folder. The package is named after the `name` in its `package.blood`:

```sh
cd history/5-actors
blood build fibers5.main --release -o ./rel
```

`main.blood` holds the experiments. In every folder except 6, 13 and 14, `c/fib.c` holds the scheduler.
In folder 14 it is `std-added/pausing_tasks.blood`, and `pausing_sockets.blood` beside it has the sockets.
Folders 7 to 12, 15 and 18 also have tests: run `blood test` inside them, `blood test fib` in `12-own-std`, or
`blood test tests/demo` in `fibers`. With the checks in loops, that folder has more:
`./with-checks.sh test tests/demo tests/long`.

## Known limits

- `std.perf.heap_allocs` and `@budget` count per thread, so fibers that share a thread are charged for
  each other's allocations. Test 3 of `2-two-threads` stops with `heap_budget_exceeded` for this reason.
- `std.sync.Mutex` records the thread that holds it. After a fiber moves,
  `is_held_by_current_task` returns false for the fiber that holds the lock.
- A Blood trap, such as an index out of bounds, ends the whole program. The supervisor in `5-actors`
  restarts an actor only after a declared failure.
- `6-owned-messages` does not run on fibers. Passing a channel through the C scheduler needs
  `std.rt.sink_into_raw`, which Blood blocks outside its standard library to prevent type confusion.
  `7-fiber-tasks` avoids this by lending one closure to C for the length of a call.
- `7-fiber-tasks` starts fibers with `run(n) { i => ... }`, not with `fork`. `fork` only lends its job
  to the `Tasks` layer until the call returns, and a paused fiber would still need it later.
- `7-fiber-tasks` uses one thread. A fiber that calls a waiting function from Blood's own library, such
  as `std.sync.Channel.recv`, stops every fiber. Use `fibers.Channel`, `fibers.Socket` and
  `Fib.sleep_ms` instead.
- Sockets in `7-fiber-tasks` reach only this machine. `read_within`, `write_within` and
  `Channel.recv_within` take a time limit. `accept`, `connect` and `send` do not have one. `run`
  starts a fixed number of fibers, which limits how many clients are served at once.
- `std.sync.Mutex` ends the program with a deadlock trap when two fibers on one thread want it at once.
  `fibers.Mutex` makes the second one wait. It works only between the fibers of one `run`.
- A long loop in `7-fiber-tasks` stops every other fiber unless it calls `Fib.pause_if_due()`. A check
  costs about 2 ns, but it also keeps the compiler from combining steps. Adding up 1,000,000 numbers
  took 87 us with no checks or one every 4,096 items, 96 us with one every 256, and 2,011 us with one
  for every item.
- macOS queues at most 128 connections that a server has not accepted yet. In one test, 200 clients
  connected at once to 10 handlers: 62 connections appeared open and were then reset.
- Ordinary Blood tasks also wait at the same time, up to about 254 on a Mac with 16 or fewer CPUs. 240
  of them slept for 100 ms in 104 ms, and 1,000 took 406 ms. 10,000 fibers took 144 ms. `par_map`, used
  by `3-waiting`, runs fewer at once, so its times overstate the difference.
- Kind 1 of `3-waiting` hangs on purpose. A 5 second limit ends it.
- In `8-fiber-threads`, a fiber stays on the thread it started on, so a busy thread can't pass work to an
  idle one. 12 calculations took 427 ms spread over 4 threads, and 1,664 ms when all were on one.
- Waking a fiber on another thread costs more than on the same one. A round trip between two fibers took
  145 ns on one thread and about 2,900 ns across two.
- `blood test --tsan` looks for unprotected sharing between threads. It covers the C scheduler too.
- In `9-shared-work` and `10-work-stealing`, `run_shared` hands out fibers only until they start. A started fiber still can't
  change threads. With every fourth of 48 fibers long and the rest empty, 4 threads took 428 ms, against
  1,660 ms with `run_on`.
- In `9-shared-work`, all threads of a `run_shared` take fibers from one queue. For fibers that do almost nothing this costs
  more than it gains: about 245 ns per fiber on 4 threads, against 112 ns on one.
- If a client resets its connection before the server accepts it, macOS accepts it but then refuses to
  set options on it, with error 22 (EINVAL). `fib_accept` skips such a client. Earlier it returned the
  error, which handlers took as the end of the listener.
- A closed connection keeps its port number for about 30 seconds, and macOS has 16,384 of them for
  clients. Repeated socket tests can use them all up: a run of `4-sockets/client.py` takes 2,000, and with
  too many runs it fails with error 49. `Socket.abort` frees the number at once.
- In `10-work-stealing`, a fiber that does almost nothing costs 110 to 125 ns on 1 thread, 58 to 64 ns
  on 2, 34 to 45 ns on 4 and 18 to 31 ns on 8. These come from a tree of 1,048,575 fibers. The same tree
  in folder 9 took about 460 ns per fiber on 8 threads.
- The first version of folder 10 did not get faster beyond 2 threads: 8 took about 70 ns. Every spawn
  reads the `asleep` flag of each thread, and that flag shared a 128-byte line of memory with counters
  that its thread writes for each fiber. Moving the counters to their own line gave the times above.
- In `10-work-stealing` a thread starts its newest fiber first, so fibers do not start in the order in
  which they were spawned. Every 64th start takes the oldest, so that none waits forever.
- **Never pause a fiber inside `provide { std.mem.Arena }`, except in `12-own-std`.** Blood keeps one arena position
  per thread, so fibers that take turns overwrite each other's arena data. In `./rel probes` of folder
  11, 1,330 of 2,400 checks found wrong values with fibers on one thread. The compiler accepts such code.
  `std.arena.Arena` is safe everywhere, because it is an ordinary value.
- `16-fiber-thread` switches stacks with `_setjmp` and `_longjmp` from the system library. Compared with the C
  scheduler of folder 7, in the same program: a pause takes 60 ns against 30, 1,000,000 messages 20 ms against
  18, and 10,000 fibers use 166 MB in both. `_setjmp` returns twice, which Blood's compiler does not know, so
  only the small function `switch_to` calls it. A new compiler version could still break that.
- In `16-fiber-thread`, a `Channel` and its `Sink`s must stay on one thread. The compiler does not refuse
  their use from another. Sockets, locks, time slices, shared work and the arena check are not included.
- `15-fiber-layers` stops the program with a message if a fiber pauses inside such an arena. Before each pause
  it allocates one byte in an arena and compares the address with the one at the start of the run. To see it,
  run `./rel arena K` with K from 0 to 6, one for each kind of pause. A pause and the switch to another fiber
  take 49 ns with the check and 34 ns without. A call that does not have to pause, such as `recv` on a channel
  with an item, is not checked. An arena that is still empty is not noticed, and does no harm by itself.
- In `11-moving-fibers`, `run_moving` moves a fiber only in `Fib.pause_if_due`, after it used up a slice.
  With 12 long calculations among 48 fibers that had all started, it took 445 ms on 4 threads, against
  1,645 ms with `run_shared`.
- A fiber must not move while it has a `scope` of Blood's own tasks open. Blood checks that a scope ends
  on the thread that opened it, and ends the program if not. `./rel probe-tasks` shows this.
- Strings, vectors, maps and errors were intact after moves in every probe. That is an observation about
  Blood 0.0.25, not a promise: a compiler may keep the address of per-thread data across a pause. The C
  compiler did that in `entry` of `c/fib.c`, and the first moved fiber then ended the program. Blood's
  compiler does it too: a function that read `std.perf.heap_allocs()`, moved and read it again used the
  first thread's counter both times.
- `12-own-std` adds two files to a copy of `std` (see `std-added`): 9 values that Blood keeps per thread
  are swapped at every switch. With it, all probes are correct for fibers that stay on their thread.
  `run_moving` still gives wrong results with arenas and counts, for the reason above. Only a change to
  the compiler can fix that.
- The swap costs time: about 165 ns for each small fiber on one thread, against 118 ns without it. A
  round trip between two fibers takes 233 ns, against 162 ns. A fiber that uses an arena takes about 50 KB
  of memory: 5,000 of them took 256 MB.
- `12-own-std` works only with Blood 0.0.25. For another version, copy that version's `std` and check that
  the runtime still keeps the same values per thread.
- `13-compiler-pausing` uses code in Blood 0.0.25 that only Blood's own tests ask for. `pausing.patch`
  adds the request: a function whose name starts with `pausing_` is split at its calls to others like it.
  To pause, each function saves the values it still needs and returns. To resume, each is called again and
  restores them. It then looks up its per-thread data afresh, so a run can go on in another thread: 0 of
  40,000 checks were wrong after about 15,000 changes of thread.
- A pause and resume in folder 13 takes 85 to 90 ns, and saves 32 bytes for a loop with a counter and a
  sum. 1,000 nested calls save 16 KB. But each paused run there takes a block of at least 4 KB for them.
- The compiler in folder 13 refuses a pause inside `provide { std.mem.Arena }`, and a function that lends
  a slice to one that may pause. It also refuses to keep most results of ordinary calls across a pause,
  because it can't tell that they do not point into the stack. `cases` has an example of each.
- Not detected in folder 13: an ordinary function that calls a pausing one through a function value. It
  goes on with an empty result. Start such functions only with `std.pausing.start`.
- A paused run in folder 13 must be resumed until it ends. Otherwise its memory, and what it owns, is
  never freed.
- The compiler in folder 13 has the same version number as the installed one. `with-cache.sh` gives it a
  cache of its own, so that neither uses what the other compiled.
- In `14-pausing-tasks`, 100,000 tasks that sleep 100 ms took 128 ms and 42 MB on one thread, about 420
  bytes each. 10,000 fibers in folder 7 took 166 MB, about 16 KB each. The first version took 547 MB,
  because of the 4 KB blocks. Now each run has room for 160 bytes, and gets a block only if it needs more.
- A message there and back between two tasks takes 430 to 500 ns on one thread and 930 to 1,050 ns on two.
  Between fibers it takes 156 ns and about 2,900 ns. With two threads the figures differ in kind: any
  thread may resume a task, so both tasks can end up on one thread, but these fibers stay on two.
- All threads in `14-pausing-tasks` share one queue behind one lock. 48 equal calculations took 5,319 ms on
  1 thread and 705 ms on 8. Many small tasks on many threads were not measured.
- Every function in `14-pausing-tasks` that may pause needs a name that starts with `pausing_`, and so
  does every function whose result is kept across a pause or passed to one that pauses. That includes
  reading the clock. A value that was lent to an ordinary function can't be kept either, so pass it by
  `move` and return it. `tasks/main.blood` has examples.
- Some shapes fail to build with `lacks a ScratchAlloca`. The compiler tries to save a value that it only
  keeps in passing. Moving what follows the pause into a function of its own avoided this each time.
- A task in `14-pausing-tasks` that calls a waiting function from Blood's own library, or runs a long loop
  without `pausing_yield`, holds its thread. There are no locks for tasks.
- Not detected in `14-pausing-tasks`: using a `Port` after its channel was released. If tasks wait for each
  other, `run` fails with `Stuck` and frees their saved runs, but not the strings and vectors in them.
- `blood test` is not used in folder 14, because it is not known to split functions as a build does. So its
  checks are a mode of the program.
- The server of `14-pausing-tasks` has a task for each connection and one that changes the text, as folder
  7 has. With 2,000 connections, 1,000 of them silent, it used 10 to 12 MB, against 40 MB for the fibers.
  10,000 replies took 144 to 158 ms, against 110 to 114 ms. The slowest reply took 60 to 75 ms on 1 thread,
  18 to 19 ms on 4, and 15 to 21 ms with fibers, which use 1. The slow ones are messages over 1 KB, which
  pass through the server in several pieces. These times include the client's own work.
- A value passed to a function that may pause must fit in 24 bytes. A string or vector does. The server
  sends a larger struct in a `Box`.
- A task gives its buffer to `pausing_read` or `pausing_write` and gets it back, because it can't lend one
  across a pause. A `Conn` can be copied and must be closed once. Using it after that is not detected, and
  the system may have given its number to another connection.
- `pausing_accept` and `pausing_connect` have no time limit. Sockets reach only this machine.
- In `15-fiber-layers`, each `http` server loop serves one connection, because `http` calls handlers from
  its loop and a paused handler pauses that loop. With a fixed number of loops, that limits how many
  connections are served at once, including idle ones that a client keeps open. `spare` has no such limit, and
  no upper bound either. The server must set `queue_at_cap`: by default `http` closes a connection over the limit.
- 10,000 clients that each waited 8 seconds in `15-fiber-layers`. `spare` keeps 32 loops idle and starts others
  as clients come. `threads` starts all 10,100 at once. Blood's tasks hold a thread each, and about 254 wait at
  once. macOS queues 128 more connections and refuses the rest. Each client needs two open files in the
  server, so check `ulimit -n`.

  | Server | Clients come over | Answered | Processor time |
  |---|---|---|---|
  | `spare`, 4 threads | 2 s | 10,000 (three runs) | 2.5 s |
  | `spare1`, 1 thread | 2 s | 10,000 | 1.0 s |
  | `spare8`, 8 threads | 6 s | 10,000 | 7.1 s |
  | `threads`, 4 threads | 6 s | 9,997 to 10,000 | 14 s |
  | `threads`, 4 threads | 2 s | 6,748 | 10 s |
  | `threads8`, 8 threads | 2 s | 6,632 | 20 s |
  | `tasks` | 6 s | 520 to 562 after 24 s | not measured |

- With a fixed number of loops, a new connection seems to wake every idle one. On four threads, a quick request
  cost 0.27 ms of processor time with 100 idle loops and 3.0 ms with 10,000. With `spare 32` it cost 0.23 ms.
- `spare` answered 15,000 clients over 3 seconds with 389 MB. More were not tried, because one Mac has 16,384
  port numbers for clients. After 8,000 requests in four waves, it was back to 32 idle loops. It kept the
  58 MB it had used and used them again.
- 900 clients that connected at the same moment to 1,000 loops on one thread had about 200 of 1,800
  requests refused. On four threads, or with 0.3 ms between clients, none were refused.
- `FiberPoll` does not support `Poller.waker`. `http.serve_on` does not use it on macOS, but the lower-level
  `Exchange` server does. There are no layers for files, name lookup or Unix sockets, so those still
  block every fiber on the thread.
- `FiberNet` needs a socket's own timeouts (`SO_RCVTIMEO`, `SO_SNDTIMEO`) to be unset: it ignores them. For
  sending it uses `MSG_NBIO`, which std also uses but Apple does not document, because macOS ignores
  `MSG_DONTWAIT` there. If two threads read from one blocking socket at once, one can still block.
- `15-fiber-layers` gives each fiber a 256 KB stack instead of 64 KB. With stacks of 32 KB, a server
  with a trivial handler ran out of space in the dev build.
- `leaks` reports some small blocks in the `http` servers of `15-fiber-layers`, up to 77 (24 KB) with 48
  loops on fibers. With Blood's own tasks it reports up to 192. Between 400 and 4,800 requests the
  server's memory did not grow by more than 100 KB in either case.
- `provide { std.tasks.FiberTasks }` selects fibers in `fibers`, and `PoolTasks` still works as before.
  Code that asks for `PoolTasks` inside a fiber gets fibers. A task that has not started can go to any idle
  thread. With the installed compiler, a started one stays there. `BLOOD_THREADS` sets the number of threads, and
  without it there is one for each CPU.
- In `fibers`, TCP sockets, `std.sys.Poll.wait`, both kinds of `sleep`, joins, channels, locks, latches,
  barriers, semaphores, opening, reading, writing and syncing files, name lookup, standard input, signals and waits
  for a child process pause only their own fiber. Unix and UDP sockets use the same code, but no test in `demo`
  covers them. `./tests/outside/rel` measures the calls that leave the program: `one 10000`, `many 10000`, `save 500`,
  `lookup 50` or `input 200`, each followed by `fibers`, `pool` or `none`. Build it with
  `blood build outside.main --release -o ./tests/outside/rel`.
- These still stop the thread in `fibers`: short file calls such as `stat`, `rename`, `remove`, `mkdir`
  and `close`, making a memory map and loading its pages, writes to standard output and standard error, waits for
  the terminal, and long C functions. `std.rt.blocking(|| ...)` moves a call to a helper thread, but only code
  inside `std` can use it.
- Up to 256 helper threads run such calls at the same time, and further calls wait. If 256 calls wait for something
  that only a later call can provide, the program never continues. A cancel does not stop a call that has begun.
  Helper threads stay until the program ends, and sleep when there is no call.
- A cancel ends a socket wait in `fibers` at once. Three waits still look again every 20 to 250 ms, as in
  Blood's own `std`: a task that waits for its turn to accept from a listener that another task waits on, a connection
  to a Unix socket, and any socket wait inside a function that C called.
- `server` in `fibers` starts all its loops in advance, and each serves one connection. With 10,100
  loops and 10,000 clients that came over 2 seconds, it refused 99 and 127 clients in two runs. When they came
  over 6 seconds it refused 648. The queue of 128 connections that macOS keeps was full at those moments.
- The refusals above are from one thread. More threads refused more with all 10,100 loops started in advance: 127
  on 2 threads, 1,290 on 4 and 3,051 on 8, with 5, 9 and 18 seconds of processor time against 4 on one thread.
  Every idle loop watches the same listener, and the cost of a request grows with their number. One quick request
  took 0.5 ms of processor time with 100 idle loops and 30 ms with 10,000 on one thread, and 1.2 ms and 99 ms on 8.
  For such a server, set `BLOOD_THREADS=1`, or start fewer loops.
- `shop` in `fibers` compares fibers with Blood's own tasks in a server whose handlers read files, ask
  another server, calculate and save files. Build it with `./with-checks.sh build shop --release -o ./benchmarks/shop/rel`. Then
  run `python3 load.py 1000 6 1000 1 ./rel fibers 1500` in `shop`, and the same with `./rel pool 0`. The numbers are
  requests per second, seconds, how many milliseconds the other server takes, and how many of 100 requests ask for a
  long report. `load.py` checks every answer, and writes its files to `shop/data`.
- `site` in `fibers` is a second server for such comparisons, whose pages make short calls to a simulated
  database, cache and store. `compare/versions.sh` builds `shop` and `site` with Blood 0.0.25 as released, with a higher
  limit on tasks (`raised-limit.patch`), and with folder 17's `std` and compiler. In `fibers/benchmarks/compare`, `python3 site.py` and
  `python3 shop.py` measure one of them once, and explain their arguments at the top. `run_all.py` repeats a whole set.
  `python3 summary.py results/site-waits.jsonl` shows the saved results of a set. `site split` needs no fibers: its pages
  hold no task while the store has not answered. `python3 site.py waits split one 20 60 2 20000` measures it, and
  `python3 split_checks.py versions/standard/site/rel` tests what it does when the store fails or clients leave. `shop/data` must exist, which
  `load.py` makes. A Mac that sleeps during a run spoils its times, so keep the lid open.
- `chat` in `fibers` is a WebSocket chat server written three times: as one event loop, with actors that
  share tasks, and with a task for each actor. `act` is a copy of the library in `actors`. Build it
  with `./with-checks.sh build chat --release -o ./benchmarks/chat/rel`. In `compare`, `python3 chat.py 1000 10 1 8 ../chat/rel fibers`
  measures it with 1,000 clients in rooms of 10 that each send a text every second for 8 seconds. Use `loop` in place of
  `fibers` for the event loop, and `shared-fibers` or `shared-pool` for actors that share fibers or Blood's own tasks. `chat_idle.py` measures the processor time with silent clients, and `chat_checks.py`
  tests clients that vanish or stop reading. `compare/versions.sh` builds `chat` too, and
  `python3 summary.py results/chat-shared.jsonl` shows the saved results. `results/chat.jsonl` has those of the first
  design, with a task for each actor.
- A worker in `http`'s `WorkerPool` stays on one thread in `fibers` while it waits. A message to a channel
  therefore goes to a waiting task whose thread has nothing else to do, if one is found. When 3 of 100 requests asked
  for a long report, the slowest report took 188 to 327 ms, against 1.1 to 2.4 s before this change and 186 to 191 ms
  with Blood's own tasks. Only tasks that wait to receive are chosen this way. Tasks that wait for a lock, or for room
  in a channel, still continue in the order in which they came.
- Because of that choice, the first task to wait on a channel is not always the first to get a message, and it can be
  passed over again and again. This matters only if tasks that share a channel do different work.
- `./tests/demo/rel spread 12` shows on how many threads the workers of a pool run their jobs, and `./tests/demo/rel jobs 200000`
  how long small jobs take. The number is needed: without one, both use 10,000, which takes `spread` many minutes.
- The workers of a pool stay on the threads where they start, unless a calculation in one is interrupted. When four
  copies of `spread` ran at the same time, 10 of 28 pools started on too few threads, and in the lowest case all jobs
  of a round ran on one thread. A wait of up to 50 µs before a thread starts more tasks did not change that, so it was
  left out.
- On macOS 27.3, a `read` from a named pipe sometimes does not end after the last writer has closed. A C program
  without Blood did this in 1 of 18 runs, and a test in `fibers` stopped because of it. The test now reads
  once and does not wait for the end of the pipe.
- With the installed compiler, a loop in `fibers` that never waits stops the started tasks on its thread
  until it ends. With `./with-checks.sh` it gives way after 2 to 4 ms if others can run. These still hold up their
  thread: C functions, functions that call each other in a circle without a loop, loops inside `std.sync`,
  `std.tasks`, `std.sys` and other parts of `std` that the scheduler uses, and programs for 32-bit targets.
- The checks cost up to about 20% in loops of a few instructions, such as 1,000,000 loops of 5 steps, and one
  build of a matrix product was 30% slower. Changing each number in a list took 10% longer. Adding up numbers took
  no longer.
- `./with-checks.sh` also lets tasks change threads in `fibers`. When a time slice ends, the thread hands
  its other interrupted tasks to worker threads that sleep. Only a task that a check in a loop interrupted can move.
  A task that waited goes on in the thread it waited in, also when that thread is busy. The thread that opened the
  first scope gives tasks away but never gets any.
- A task that changes threads must not use C code that depends on the thread, such as a lock that only the thread that
  took it may release. The compiler does not detect this. A task that is interrupted in a function that C called was
  not tested.
- Use the compiler and the `std` of `fibers` together. With an earlier version of the compiler, which kept
  the addresses of per-thread data, `./tests/long/rel moves` crashed in all 6 runs on 4 and 12 threads. `setup.sh` makes both
  from the same source, and `with-checks.sh` has a new cache folder, because old compiled code would be used otherwise.
- `leaks` reports 290 to 500 KB for `./tests/long/rel moves` on several threads. The amount is the same if tasks never move,
  and 25 times the work raised it from 289 to 500 KB. Blood stores the addresses of its free blocks in a form that the
  tool can't follow, which probably explains it.
- In one of four runs of all tests with ThreadSanitizer, two at a time, "a task that has accepted passes the turn on at
  once" found a delay above its limit of 20 ms. It passed all 51 repeats afterwards, 19 of them beside other
  calculations. The cause was not found.
- An interrupted task stays on its thread if no other thread sleeps. A thread that has one waits 10 to 40 ms before it
  starts another new task beside it, and longer if other threads have fewer, so that the others can take new tasks. If
  all tasks calculate without end, the last of 96 started after 1.8 s on 2 threads, 0.9 s on 4 and 0.2 s on 12.
- A test that uses no service gets no checks, because Blood counts its steps. Library builds get none either.
- Tasks that send each other messages gain little from more threads in `fibers`. Starting a task costs
  about 220 ns on one thread and 250 ns on 2 to 8. In 12 of 240 runs on 4 threads, the two tasks of `messages`
  took about 2,650 ns for each message there and back instead of 277 ns, probably because they were on different
  threads.
- The message for a deadlock in `fibers` appears only if all threads belong to the scheduler. If the
  program also uses Blood's pool or threads of its own, a deadlock waits forever.
- A trap inside a fiber ends the program, also in a library build. Released Blood reports a trap in a `PoolTasks` task of a
  library to the C caller. In folder 17, a trap in the code that opened the scope is
  reported to the C caller as before, after the fibers end.
- `fibers` takes about 54 KB for each waiting task that has an arena open, and about 17 KB for one that
  has none. Each stack is 1 MB of address space, of which the system provides only the pages in use.
