# Lightweight tasks for Blood

Experiments with the [Blood](https://github.com/anomalyco/blood) programming language, on two questions: can many tasks wait at
once without holding a thread each, and when does a program need that?

**This is a research prototype and not ready for production.** It needs an Apple silicon Mac and Blood 0.0.25.

- **[fibers](fibers)** is a modified Blood in which ordinary `fork` starts fibers. A task that waits takes about 17 KB and no
  thread. Blood's own `http` server runs on it unchanged.
- **[actors](actors)** is a small actor library for released Blood. A silent actor takes memory but no task, so a million of
  them take about 135 MB.

## What we found

Released Blood runs about 254 tasks at once on the test Mac, and a waiting task counts. In this test, half of the requests
wait 20 seconds for a slow service. The table shows the typical time of the other pages:

| Requests a second | Released Blood | Released Blood, split code | Modified Blood |
|---|---|---|---|
| 20 | 1.9 s | 13 ms | 14 ms |
| 40 | 32 s | 14 ms | 14 ms |

"Split code" starts a call, ends its task, and goes on when the reply arrives. It took about 240 more lines. So released Blood
can do this too, and what the modified version adds is simpler code. Ordinary services with short waits need neither.

[SUMMARY.md](SUMMARY.md) has the results and recommendations, and [docs/FINDINGS.md](docs/FINDINGS.md) the methods and details.

## Try it

You need Blood 0.0.25 as `blood`, Apple's command line tools and Python 3. The first setup downloads Blood's source and builds
its compiler. Your installed `blood` is not changed.

```sh
cd fibers
./setup.sh
./with-checks.sh test tests/demo tests/long
```

A program selects fibers with `provide { std.tasks.FiberTasks }`. For example, 10,000 tasks that wait at the same time:

```sh
./with-checks.sh build demo.main --release -o ./tests/demo/rel
./tests/demo/rel wait 10000 fibers
```

The actor library needs no setup. This has a million actors, and 1,000 messages a second that each wait 10 ms:

```sh
cd actors
blood test
blood build act.main --release -o ./rel
./rel waits pool 1000000 1000 3 10 200
```

## What is where

| Folder | Contents |
|---|---|
| `fibers` | `std.patch`, `compiler.patch` and the scheduler in `std-added/rt/fiber.blood` |
| `fibers/tests` | Tests and small demos |
| `fibers/benchmarks` | Servers to measure, and in `compare` the scripts and all saved results |
| `actors` | The actor library, its tests and measurements |
| `history` | The 16 earlier experiments, in order |
| `docs` | Findings, and how to run each experiment |

## Licence

MIT, see [LICENSE](LICENSE). The patches contain parts of Blood, see [NOTICE.md](NOTICE.md).
