"""Starts a stock server and the shop, sends requests at a steady rate, and checks every answer.

python3 load.py RATE SECONDS STOCK_MS [REPORTS] COMMAND..., such as: python3 load.py 1000 8 50 1 ./rel fibers 4000

RATE is requests per second, STOCK_MS how long the stock server takes, and REPORTS how many of 100 requests ask for a
report. Of the others, 72 in 100 are orders, 24 prices and 4 saves. A request that has no answer 10 seconds after the
last one was sent counts as unanswered. The folder `data` beside this script holds the files, and stays.
"""
import asyncio, json, multiprocessing, operator, os, random, resource, socket, struct, subprocess, sys, time

GOODS, TRAITS, PRODUCTS, REPORT = 4000, 64, 100, 1000
KINDS = ("order", "price", "save", "report")
data = os.path.join(os.path.dirname(os.path.abspath(__file__)), "data")
hard = resource.getrlimit(resource.RLIMIT_NOFILE)[1]
resource.setrlimit(resource.RLIMIT_NOFILE, (min(60000, hard), hard))

def stock_count(i): return i * 37 % 91

def stock_server(ms, pipe):
    """Answers /stock/ID after `ms` milliseconds, and closes the connection first."""
    class Conn(asyncio.Protocol):
        def connection_made(self, t): self.t, self.b = t, b""
        def data_received(self, d):
            self.b += d
            if b"\r\n\r\n" in self.b: asyncio.get_running_loop().call_later(ms / 1000, self.reply)
        def reply(self):
            i = int(self.b.split(b" ", 2)[1].rsplit(b"/", 1)[1]); body = json.dumps({"id": i, "count": stock_count(i)}).encode()
            self.t.write(b"HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: %d\r\n\r\n" % len(body) + body); self.t.close()
    async def run():
        s = await asyncio.get_running_loop().create_server(Conn, "127.0.0.1", 0, backlog=1024)
        pipe.send(s.sockets[0].getsockname()[1]); await s.serve_forever()
    asyncio.run(run())

def expected():
    """The best match and its score for each product, worked out here instead of taken from the shop."""
    path = os.path.join(data, "expected.json")
    if os.path.exists(path): return json.load(open(path))
    os.makedirs(data, exist_ok=True); rnd = random.Random(1); goods = [[(i * 7919 + j * 104729 + i * j * 31) % 1000 for j in range(TRAITS)] for i in range(GOODS)]
    def top(traits):
        s = [sum(map(operator.mul, g, traits)) for g in goods]; m = max(s); return s.index(m), m
    pages = []
    for i in range(PRODUCTS):
        traits = [rnd.randrange(1000) for _ in range(TRAITS)]; at, m = top(traits)
        with open(os.path.join(data, f"product-{i}.json"), "w") as f: json.dump({"id": i, "name": f"product {i}", "price": 100 + i, "traits": traits}, f)
        pages.append({"id": i, "name": f"product {i}", "price": 100 + i, "stock": stock_count(i), "similar": at, "score": m})
    r = {"pages": pages, "report": sum(top(goods[q * 13 % GOODS])[1] for q in range(REPORT))}
    with open(path, "w") as f: json.dump(r, f)
    return r

async def main(rate, seconds, reports, port, want, pid):
    rnd = random.Random(7); times = {k: [] for k in KINDS}; bad = {"wrong": 0, "refused": 0, "closed": 0}; lag = 0; example = None; sent = {k: 0 for k in KINDS}
    async def one(kind):
        nonlocal example
        i = rnd.randrange(PRODUCTS); t = time.perf_counter(); sent[kind] += 1; w = None
        try:
            r, w = await asyncio.open_connection("127.0.0.1", port)
            w.get_extra_info("socket").setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
            w.write(f"GET /{kind}/{REPORT if kind == 'report' else i} HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n".encode())
            b = await r.read(); head, _, body = b.partition(b"\r\n\r\n")
            ok = b and head.startswith(b"HTTP/1.1 200") and {"order": lambda: json.loads(body) == want["pages"][i], "price": lambda: int(body) == 100 + i,
                "save": lambda: body == b"saved %d" % i, "report": lambda: int(body) == want["report"]}[kind]()
            if not b: bad["closed"] += 1
            elif ok: times[kind].append((time.perf_counter() - t) * 1000)
            else: bad["wrong"] += 1; example = example or b[-200:]
        except OSError: bad["refused"] += 1
        finally: w and w.transport.abort()
    async def watch():
        nonlocal lag
        while True: t = time.perf_counter(); await asyncio.sleep(0.01); lag = max(lag, time.perf_counter() - t - 0.01)
    def ps(what): return subprocess.run(["ps", "-o", what + "=", "-p", str(pid)], capture_output=True, text=True).stdout.strip()
    warm = [asyncio.create_task(one("order")) for _ in range(20)]; await asyncio.wait(warm, timeout=10)
    assert len(times["order"]) == 20, (bad, example)
    for k in KINDS: times[k].clear(); sent[k] = 0
    w = asyncio.create_task(watch()); tasks = []; start = time.perf_counter(); memory = 0
    for n in range(int(rate * seconds)):
        due = start + n / rate; now = time.perf_counter()
        if due > now: await asyncio.sleep(due - now)
        p = rnd.random() * 100
        q = rnd.random() * 100
        tasks.append(asyncio.create_task(one("report" if p < reports else "order" if q < 72 else "price" if q < 96 else "save")))
    memory = int(ps("rss") or 0) // 1024; threads = len(subprocess.run(["ps", "-M", "-p", str(pid)], capture_output=True, text=True).stdout.splitlines()) - 1
    _, late = await asyncio.wait(tasks, timeout=10); took = time.perf_counter() - start; w.cancel(); cpu = ps("time")
    for t in late: t.cancel()
    print(f"  {sum(map(len, times.values()))} of {len(tasks)} answered in {took:.1f} s, {len(late)} unanswered, {bad['refused']} refused, {bad['closed']} closed without an answer, {bad['wrong']} wrong; {memory} MB, {threads} threads, processor time {cpu}; this script was up to {lag * 1000:.0f} ms late")
    for k in KINDS:
        s = sorted(times[k])
        if s: print(f"  {k:6} {len(s):6} of {sent[k]:6}: half within {s[len(s) // 2]:7.1f} ms, 99 of 100 within {s[len(s) * 99 // 100]:7.1f} ms, slowest {s[-1]:7.1f} ms")
    if example: print("  example of a wrong answer:", example)

if __name__ == "__main__":
    rate, seconds, ms, reports = map(float, sys.argv[1:5]); command = sys.argv[5:]; want = expected()
    here, there = multiprocessing.Pipe(); stock = multiprocessing.Process(target=stock_server, args=(ms, there), daemon=True); stock.start(); stock_port = here.recv()
    shop = subprocess.Popen([command[0], command[1], data, str(stock_port), *command[2:]], stderr=subprocess.PIPE, text=True)
    try:
        line = shop.stderr.readline().strip(); print(f"{' '.join(command)} ({line.split(', ')[-1]}), {rate:.0f} a second, stock takes {ms:.0f} ms", flush=True)
        asyncio.run(asyncio.wait_for(main(rate, seconds, reports, int(line.split()[1].strip(",")), want, shop.pid), seconds + 40))
        if shop.poll() is not None: print("  the shop ended:", shop.poll())
    finally: shop.kill(); err = shop.stderr.read(); err and print("  the shop printed:", err[:400]); stock.terminate()
