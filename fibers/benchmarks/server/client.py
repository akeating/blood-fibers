"""Starts a server and asks for /slow on many connections, and for /fast on one, at the same time.

python3 client.py SLOW ROUNDS [GAP_MS [PATH]] -- COMMAND...

GAP_MS is the time between the first requests of two clients. PATH replaces /slow, and can be /query or
/proxy, which ask a second server that this script runs. Its port is added to COMMAND, after the mode and
two numbers: ./rel fibers 230 1.
"""
import asyncio, resource, subprocess, sys, time

def wanted(path): return {"/query": b"query: answer", "/proxy": b"proxy: answer"}.get(path, path[1:].encode())

async def ask(port, path):
    start = time.perf_counter()
    r, w = await asyncio.wait_for(asyncio.open_connection("127.0.0.1", port), 10)
    try:
        w.write(f"GET {path} HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n".encode())
        reply = await asyncio.wait_for(r.read(), 20)
    finally:
        w.close()
    ok = reply.startswith(b"HTTP/1.1 200") and wanted(path) in reply.split(b"\r\n\r\n", 1)[-1]
    return ok, (time.perf_counter() - start) * 1000, reply

async def backend(r, w):
    """Waits 100 ms and answers, over HTTP or to a single line."""
    try:
        first = await r.readline()
        while first.startswith(b"GET") and (await r.readline()).strip(): pass
        await asyncio.sleep(0.1)
        w.write(b"HTTP/1.1 200 OK\r\nContent-Length: 6\r\nConnection: close\r\n\r\nanswer" if first.startswith(b"GET") else b"answer")
        await w.drain()
    except ConnectionError: pass
    finally: w.close()

async def main(port, slow, rounds, gap, path):
    ok, ms, reply = await ask(port, "/fast")
    print(f"first reply {ms:.1f} ms, correct: {ok}")
    if not ok: print(reply[:300])
    wrong, fast, done = 0, [], False
    async def slow_client(i):
        nonlocal wrong
        await asyncio.sleep(i * gap / 1000)
        for _ in range(rounds):
            try:
                good = (await ask(port, path))[0]
                wrong += not good
            except Exception as e: wrong += 1; print("slow:", repr(e)) if wrong < 4 else None
    async def fast_client():
        nonlocal wrong
        await asyncio.sleep(0.03)
        while not done:
            try: good, ms, _ = await ask(port, "/fast"); wrong += not good; fast.append(ms)
            except Exception as e: wrong += 1; print("fast:", repr(e)) if wrong < 4 else None
            await asyncio.sleep(0.005)
    watcher = asyncio.create_task(fast_client())
    start = time.perf_counter()
    await asyncio.gather(*(slow_client(i) for i in range(slow)))
    took = (time.perf_counter() - start) * 1000
    done = True; await watcher; fast.sort()
    if not fast: fast = [0]
    print(f"{slow * rounds} requests in {took:.0f} ms; {len(fast)} fast ones, typical {fast[len(fast)//2]:.1f} ms, slowest {fast[-1]:.1f} ms; wrong {wrong}")

async def run():
    split = sys.argv.index("--")
    slow, rounds, gap, path = (sys.argv[1:split] + ["0", "/slow"][split - 3:])[:4]
    other = await asyncio.start_server(backend, "127.0.0.1", 0, backlog=1024)
    server = subprocess.Popen(sys.argv[split + 1:] + [str(other.sockets[0].getsockname()[1])], stderr=subprocess.PIPE, text=True)
    try:
        line = server.stderr.readline()
        if not line.startswith("port "): sys.exit("server said: " + line + server.stderr.read(600))
        await main(int(line.split()[1]), int(slow), int(rounds), float(gap), path)
        print("server memory", subprocess.run(["ps", "-o", "rss=", "-p", str(server.pid)], capture_output=True, text=True).stdout.strip(), "KB")
    finally:
        alive = server.poll() is None
        server.kill(); rest = server.stderr.read(); server.wait()
        if not alive: print("server had exited:", server.returncode)
        if rest: print("server printed:", rest[:600])

resource.setrlimit(resource.RLIMIT_NOFILE, (8192, resource.getrlimit(resource.RLIMIT_NOFILE)[1]))
asyncio.run(run())
