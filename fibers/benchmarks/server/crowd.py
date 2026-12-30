"""N clients connect over RAMP seconds and each asks for /long, which takes 8 seconds. One more keeps asking
for /fast. Reports what was answered when all are done, or after LIMIT seconds.

python3 crowd.py N RAMP LIMIT COMMAND..., such as: python3 crowd.py 10000 6 24 ./rel threads 10100 1
"""
import asyncio, resource, socket, struct, subprocess, sys, time
n, ramp, limit = int(sys.argv[1]), float(sys.argv[2]), float(sys.argv[3])
hard = resource.getrlimit(resource.RLIMIT_NOFILE)[1]
resource.setrlimit(resource.RLIMIT_NOFILE, (min(60000, hard), hard))
srv = subprocess.Popen(sys.argv[4:], stderr=subprocess.PIPE, text=True)
port = int(srv.stderr.readline().split()[1])
waiting = done = refused = wrong = 0; lost = 0; fast = []
async def ask(path):
    global waiting
    r, w = await asyncio.open_connection("127.0.0.1", port)
    w.get_extra_info("socket").setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
    try:
        w.write(f"GET {path} HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n".encode())
        if path == "/long": waiting += 1
        b = await r.read()
        return b.startswith(b"HTTP/1.1 200") and path[1:].encode() in b.split(b"\r\n\r\n", 1)[-1]
    finally:
        if path == "/long": waiting -= 1
        w.transport.abort()
async def slow(i):
    global done, refused, wrong
    await asyncio.sleep(i * ramp / n)
    try:
        if await ask("/long"): done += 1
        else: wrong += 1
    except OSError: refused += 1
async def quick():
    global lost
    while True:
        t = time.perf_counter()
        try: await ask("/fast"); fast.append((time.perf_counter() - t) * 1000)
        except OSError: lost += 1
        await asyncio.sleep(0.05)
def mem(): return int(subprocess.run(["ps", "-o", "rss=", "-p", str(srv.pid)], capture_output=True, text=True).stdout or 0) // 1024
async def main():
    await asyncio.sleep(2); q = asyncio.create_task(quick()); start = time.perf_counter()
    tasks = [asyncio.create_task(slow(i)) for i in range(n)]
    await asyncio.sleep(ramp + 2); m = mem(); threads = len(subprocess.run(["ps", "-M", "-p", str(srv.pid)], capture_output=True, text=True).stdout.splitlines()) - 1
    await asyncio.wait(tasks, timeout=limit - ramp - 2); took = time.perf_counter() - start; q.cancel()
    f = sorted(fast) or [0]
    cpu = subprocess.run(["ps", "-o", "time=", "-p", str(srv.pid)], capture_output=True, text=True).stdout.strip()
    print(f"{' '.join(sys.argv[4:7])}: {done} answered, {refused} refused, {wrong} wrong, {n - done - refused - wrong} still waiting after {took:.1f} s; {len(fast)} fast ({lost} refused), typical {f[len(f)//2]:.0f} ms, slowest {f[-1]:.0f} ms; {m} MB, {threads} threads, {cpu} of processor time; exited: {srv.poll()}", flush=True)
    for t in tasks: t.cancel()
try: asyncio.run(asyncio.wait_for(main(), limit + 15))
finally: srv.kill(); err = srv.stderr.read(); err and print("server printed:", err[:400])
