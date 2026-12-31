# Lightweight tasks for Blood

Experiments with the [Blood](https://github.com/anomalyco/blood) programming language, on two questions: can many tasks wait at
once without holding a thread each, and when does a program need that?

**This is a research prototype and not ready for production.** It needs an Apple silicon Mac and Blood 0.0.25.

- **[fibers](fibers)** is a modified Blood in which ordinary `fork` starts fibers. A task that waits takes about 17 KB and no
  thread. Blood's own `http` server runs on it unchanged.
- **[actors](actors)** is a small actor library for released Blood. A silent actor takes memory but no task, so a million of
  them take about 135 MB.

## What we found

**With fibers, one slow service no longer holds up the rest of a web application, and its handlers stay ordinary code.**

In this test, 40 requests arrive each second, and half of them wait 20 seconds for a slow service. Both columns run the
same application code:

| | Released Blood | With fibers |
|---|---|---|
| Typical time for pages that don't use the slow service | 32 s | 14 ms |
| Requests answered | 78% | 100% |
| System threads | 193 | 14 |
| Memory | 40 MB | 126 MB |

On released Blood, each waiting request holds one of the web server's 190 workers. Once all are waiting, every other page
waits too. A waiting fiber holds about 17 KB and no thread. At 200 requests a second, about 2,000 waited at once and other
pages still took 14 ms.

**You may not need fibers.** Released Blood was as fast when we rewrote the slow call so that no task waits, but that took
about 240 lines instead of 9. Services with short waits need neither.

**Actors don't need them either, unless many wait at once.** On released Blood, a million silent actors take about 135 MB.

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
