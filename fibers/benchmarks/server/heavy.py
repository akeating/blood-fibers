"""Four clients keep asking for /heavy, which calculates for about 300 ms, and one asks for /fast every 20 ms.
Reports how long the /fast replies took.

python3 heavy.py SECONDS COMMAND..., such as: python3 heavy.py 8 ./rel fibers 100
"""
import socket, subprocess, sys, threading, time
srv = subprocess.Popen(sys.argv[2:], stderr=subprocess.PIPE, text=True)
port = int(srv.stderr.readline().split()[1]); end = time.time() + 1 + float(sys.argv[1]); fast, heavy, wrong = [], [], []
def ask(path):
    with socket.create_connection(("127.0.0.1", port), timeout=30) as s:
        s.sendall(f"GET {path} HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n".encode()); b = b""
        while d := s.recv(4096): b += d
    if not b.endswith(path[1:].encode()): wrong.append(b)
def keep(path, times, pause):
    while time.time() < end:
        t = time.perf_counter(); ask(path); times.append((time.perf_counter() - t) * 1000); time.sleep(pause)
try:
    time.sleep(1)
    all = [threading.Thread(target=keep, args=("/heavy", heavy, 0)) for _ in range(4)] + [threading.Thread(target=keep, args=("/fast", fast, 0.02))]
    for t in all: t.start()
    for t in all: t.join()
    f = sorted(fast)
    print(f"{' '.join(sys.argv[2:])}: {len(f)} fast, typical {f[len(f)//2]:.1f} ms, 95 of 100 within {f[len(f)*95//100]:.1f} ms, slowest {f[-1]:.1f} ms; {len(heavy)} heavy, typical {sorted(heavy)[len(heavy)//2]:.0f} ms; {len(wrong)} wrong")
finally: srv.kill()
