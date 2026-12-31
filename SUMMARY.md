# Lightweight tasks in Blood: executive summary

30 December 2026

**We built a modified version of the Blood programming language in which ordinary code, and libraries that wait, work in
large numbers.** A task that waits does not hold a system thread. This helps when more than about 250 tasks (190 web
requests) would wait at once partway through their work, for example for a slow service. In our tests, the slow service
then delayed only the requests that used it. In standard Blood it delayed the others too, even at 20 requests a second.

Standard Blood can do the same if the program is written so that no task waits. We tested this for slow calls, for 10,000
chat clients and for a million actors with quick messages. It responded about as fast with less memory, but takes more
code. What the modified version adds is therefore simplicity. It is a research prototype, based on release 0.0.25, and is
not ready for production.

## The problem

Released Blood can run about 254 tasks at once on the test machine, and a waiting task counts toward that limit. Each
request uses at least one task, and more if it makes calls in parallel. When slow calls fill the limit, unrelated
requests wait too.

The number that matters is how many tasks are at work or waiting at once. For waits, it is about the number started each
second times the seconds each one waits: 10 a second that wait 20 seconds make 200. That is enough to fill Blood's web
server, which allows 190 request handlers at once here.

In the modified version, a waiting task takes about 17 KB of memory and no thread. More than 20,000 have run together in
one test. Blood's own web server package runs on it without changes. A program selects the new scheduler in its code and
must be built with our version of Blood.

## Results

### Some requests wait a long time

Half of the requests in this test wait 20 seconds, as a call to an AI model might. The table shows the typical time for
ordinary pages, which don't make that call.

| Requests a second | Standard | Standard, split | Modified |
|---|---|---|---|
| 10 | 14 ms | Not run | 14 ms |
| 20 | 1.9 s | 13 ms | 14 ms |
| 40 | 32 s | 14 ms | 14 ms |
| 200 | Not run | 13 ms | 13 ms |

"Split" is the same application on standard Blood, written so that no task waits for the slow service. At 200 requests a
second, about 2,000 requests waited at once. The split version used 35 MB and the modified one 137 MB. "Standard" and
"Modified" run the same code.

At 40 requests a second, standard Blood also left 22% of all requests unanswered.

### A service or the database slows down

Most requests in this test make several database queries and a cache call, and some call an outside service. The others
only read a file. The table shows the time within which 99% of those file reads finished, and the share of all requests
that were answered.

| Situation | File reads: standard | File reads: modified | Answered: standard | Answered: modified |
|---|---|---|---|---|
| Normal, 2,000 requests a second | 1.2 ms | 1.1 ms | 100% | 100% |
| Outside service slows to 1 second, 1,000 a second | 620 ms | 3.7 ms | 100% | 100% |
| Database 10 times slower, 500 a second | 3.9 s | 4.2 ms | 94% | 71% |

The last row shows a cost of removing the limit. Standard Blood's limit held requests back before they reached the
database. In the modified version they all competed for its 20 connections, and more of them gave up.

### A service stops for 10 seconds

A heavier test server received 1,000 requests a second while the service behind it stopped. Both versions answered at
least 29,999 of 30,000 requests in each run.

- **Standard:** file reads, which don't use the service, waited too. Those that arrived as it stopped typically took
  9.4 seconds.
- **Modified:** file reads typically stayed below 1 ms during the stop. A few requests took about 16 seconds, and we did
  not find out why.
- **Memory:** 117 MB in standard Blood and 843 MB in the modified version, which kept 12,000 worker tasks ready.

### Cost under normal conditions

At 2,000 requests a second with normal delays, response times were about the same.

| | Standard | Modified |
|---|---|---|
| Memory | 33 MB | 121 MB |
| Processor time per request, calls in turn | 0.12 ms | 0.13 ms |
| Processor time per request, calls in parallel | 0.37 ms | 0.18 ms |

### Is a higher limit enough?

As a control, we raised standard Blood's limit to about 4,096 tasks, each with its own thread. Response times in the web
tests were then similar to the modified version's, so most of that gain comes from letting more tasks wait. In the
2,000-request test, the higher limit used about twice the modified version's memory, and about seven times its processor
time when calls ran in parallel. It can still fill up: when the service stopped for 10 seconds, 4–5% of requests failed.

## Where it fits

| Use | Is the modified version needed? | Reason |
|---|---|---|
| Requests, workflows or actors that wait for slow services such as AI calls, above those limits | Yes for ordinary code that waits. No for split code | In ordinary code, each wait holds a task |
| Requests that make many calls in parallel | Sometimes | Each call counts toward the limit. Processor time was also halved in our test |
| Many connections that are mostly silent, as in chat | No | An event loop or actors can serve them without a task for each |
| Many actors with quick messages, even a million | No | A silent actor needs no task |
| Ordinary web services with short waits | No | Standard Blood is as fast and uses less memory |

**Long waits can also be split.** The program starts a call and ends the task. When the reply arrives, it goes on as a new
message. Standard Blood's web package has a client and a server that support this. In our test it was as fast as the
modified version, at a price:

- **More code.** About 240 lines, a third of them general, against 9 lines for the ordinary call.
- **More processor time.** About 20 to 27% more for each request at the highest load.
- **Weaker error replies.** The server sends its "success" status before the wait. If the service then fails, the client
  gets a reply that is cut off.
- **Harder to extend.** Each further slow call needs a new message and more saved state. In ordinary code it is one more
  line. We tested one slow call per request.

**Actors.** We built a small actor library in ordinary Blood, in which a silent actor takes memory but no task. What matters
is then how many messages are being handled at once. The table is for a million actors, and shows the time within which
half of the messages were done, and the peak memory.

| Messages a second, and how long each waits | Time: standard | Time: modified | Memory: standard | Memory: modified |
|---|---|---|---|---|
| None, all silent | | | 132 MB | 134 MB |
| 16,700, 10 ms | 12 ms | 11 ms | 152 MB | 155 MB |
| 1,000, 1 second | 4.7 s | 1.0 s | 153 MB | 168 MB |
| 16,700, 1 second | Not run | 1.0 s | Not run | 454 MB |

Where both ran, they differ clearly only in the third row, in which about 1,000 messages wait at once. There, standard Blood fell further
behind while the test ran. An error such as an index out of bounds in one actor still ends the program.

**Chat.** We rebuilt a chat server on the actor library and compared it with an event loop, in which one thread serves all
clients. The table is for 10,000 connected clients and 10 seconds of chat.

| | Event loop, standard | Actors, standard | Actors, modified |
|---|---|---|---|
| Half of the messages delivered within | 0.33 ms | 0.37 ms | 0.35 ms |
| Processor time | 1.2 s | 5.7 s | 3.6 s |
| Peak memory | 4 MB | 9 MB | 13 MB |

The event loop costs least. Actors deliver as quickly, for 3 to 5 times the processor time. The modified version lowers that
time by about a third, but nothing here waits long enough to need it. An earlier version, with separate tasks for every
client and room, used 612 MB on modified Blood, so most of the saving came from the design of the program. Proxies were not
tested.

## Limits and risks

- **Programs need their own caps.** With no task limit, a program must limit work on scarce resources, such as database
  connections.
- **Crashes in libraries.** When Blood code is built as a library, the released version reports a crash inside a task to
  the program that called it. In the modified version, such a crash ends that program. In ordinary programs, a crash
  inside a task ends the program in both versions.
- **Some waits still hold a thread.** File reads and name lookups use helper threads, at most 256 at once. Long calls
  into C code stop the other tasks on their thread.
- **Compatibility:** 373 or 374 of Blood's own 375 task and lock tests pass on the new scheduler, depending on the run.
- **Evidence:** all tests ran on one Apple silicon Mac, with simulated services and the test clients on the same machine.
  The figures come from two or three runs of 6 to 60 seconds. Most were measured before a later change to how tasks wait
  for sockets. Spot checks after it gave similar results.
- **Not tested:** Linux, Intel processors, real databases and long-running stability.
- **Maintenance:** the modified version depends on private changes to Blood's compiler and standard library. It has not
  been tried on release 0.0.26.

## Recommendation

1. **Keep using standard Blood for ordinary services.** Give calls to other services short timeouts and a cap, so that a
   slow one can't fill the task limit. We did not test these measures.
2. **For many connections or actors, change the design of the program first.** Give a task only to work in progress. Our actor
   library shows that this works on standard Blood, but it is a prototype without mailbox limits or restarts.
3. **For long waits, split the few places that need it.** This works on standard Blood today.
4. **Don't use the modified version in production.** Its case is strongest where requests make several slow calls in a row,
   or use libraries that wait. If that becomes common, propose the design to Blood's developers, and test it first on
   Linux, with real services and over long runs. A smaller proposal is a ready-made way to call a service without holding
   a task.

The full results and methods are in [docs/FINDINGS.md](docs/FINDINGS.md).
