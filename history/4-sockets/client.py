import asyncio, os, resource, signal, subprocess, sys, time
resource.setrlimit(resource.RLIMIT_NOFILE, (10240, resource.getrlimit(resource.RLIMIT_NOFILE)[1]))
N = 2000
server = subprocess.Popen(sys.argv[1:], stdout=subprocess.PIPE, text=True, start_new_session=True)
async def main():
    port = int(server.stdout.readline())
    gate = asyncio.Semaphore(100); conns = []
    async def connect():
        async with gate:
            r, w = await asyncio.open_connection('127.0.0.1', port)
            # macOS queues at most 128 connections and can reset the rest after they appear open.
            # A reply shows that the server has accepted this one, so at most 100 are ever queued.
            w.write(b'hi'); await w.drain()
            if await r.readexactly(2) != b'HI': raise RuntimeError('wrong greeting')
            conns.append((r, w))
    t = time.perf_counter(); await asyncio.gather(*(connect() for _ in range(N)))
    print(f'{N} connections open after {(time.perf_counter()-t)*1000:.0f} ms')
    bad = 0; times = []
    async def talk(i):
        nonlocal bad
        r, w = conns[i]
        for k in range(10):
            text = f'client {i} message {k} '.encode() * (1 + i % 200)   # Up to about 5 KB, above the 1 KB buffer.
            s = time.perf_counter(); w.write(text); await w.drain()
            if await r.readexactly(len(text)) != text.upper(): bad += 1
            times.append(time.perf_counter() - s)
    # The first 1000 connections stay open and silent while the rest talk.
    t = time.perf_counter(); await asyncio.gather(*(talk(i) for i in range(1000, N)))
    ms = (time.perf_counter() - t) * 1000; times.sort()
    print(f'1000 active, 1000 silent: {len(times)} replies in {ms:.0f} ms, {bad} wrong, median {times[len(times)//2]*1000:.1f} ms, slowest {times[-1]*1000:.1f} ms')
    await talk(0); print('a silent connection still answers, wrong replies:', bad)
    # A few clients leave abruptly.
    for r, w in conns[:50]: w.transport.abort()
    for r, w in conns[50:]: w.close()
    await asyncio.gather(*(w.wait_closed() for r, w in conns), return_exceptions=True)
    print(server.stdout.read().strip(), '| exit', server.wait(timeout=20))
# A run uses 2000 of the 16,384 port numbers that macOS has for clients, and it keeps them for about 30
# seconds. So more than 7 runs in that time fail with error 49. Then stop the server, which would wait.
try: asyncio.run(asyncio.wait_for(main(), 25))
except BaseException: os.killpg(server.pid, signal.SIGKILL); raise
