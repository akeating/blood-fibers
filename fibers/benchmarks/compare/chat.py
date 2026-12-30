"""One run: python3 chat.py CLIENTS ROOM_SIZE EVERY SECONDS COMMAND..., for example
python3 chat.py 1000 10 1 8 ../chat/rel fibers. The command gets the number of rooms as its last argument.
Each client sends a text of 60 bytes every EVERY seconds. All members of a room must get the same texts in the same order,
and as many as were sent. The delay is from sending a text to getting it. Prints one line of JSON."""
import asyncio, base64, hashlib, json, multiprocessing as mp, os, random, re, resource, socket, struct, subprocess, sys, time, zlib
hard=resource.getrlimit(resource.RLIMIT_NOFILE)[1]; resource.setrlimit(resource.RLIMIT_NOFILE,(min(100000,hard),hard))
RST=struct.pack('ii',1,0); KEY=base64.b64encode(b'0123456789abcdef').decode()
ACCEPT=base64.b64encode(hashlib.sha1((KEY+'258EAFA5-E914-47DA-95CA-C5AB0DC85B11').encode()).digest())
def masked(op,data):
    m=random.randbytes(4); n=len(data)
    return bytes([0x80|op,0x80|n])+m+bytes(b^m[i&3] for i,b in enumerate(data))
class Client(asyncio.Protocol):
    def __init__(self,room,delays): self.room,self.delays=room,delays; self.b=b''; self.up=asyncio.get_running_loop().create_future(); self.got=0; self.crc=0; self.lost=False; self.bad=False
    def connection_made(self,t):
        self.t=t; s=t.get_extra_info('socket'); s.setsockopt(socket.SOL_SOCKET,socket.SO_LINGER,RST); s.setsockopt(socket.IPPROTO_TCP,socket.TCP_NODELAY,1)
        t.write(f'GET /{self.room} HTTP/1.1\r\nHost: localhost\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: {KEY}\r\n\r\n'.encode())
    def data_received(self,d):
        now=time.time(); self.b+=d
        if not self.up.done():
            if b'\r\n\r\n' not in self.b: return
            h,self.b=self.b.split(b'\r\n\r\n',1); self.up.set_result(h.startswith(b'HTTP/1.1 101') and ACCEPT in h)
        at=0; b=self.b
        while len(b)-at>=2:
            n=b[at+1]
            if b[at]!=0x81 or n>125: self.bad=True; self.t.abort(); return
            if len(b)-at<2+n: break
            text=b[at+2:at+2+n]; at+=2+n; self.got+=1; self.crc=zlib.crc32(text,self.crc); self.delays.append(now-float(text.split(b'|')[1]))
        self.b=b[at:]
    def connection_lost(self,e):
        self.lost=True
        if not self.up.done(): self.up.set_result(False)
def part(k,P,clients,size,every,seconds,port,pipe):
    rnd=random.Random(k); rooms=clients//size
    async def main():
        loop=asyncio.get_running_loop(); delays=[]; cs=[]; again=0
        mine=[r for r in range(rooms) if r%P==k]; t0=time.time(); rate=2000/P
        for j,r in enumerate(r for r in mine for _ in range(size)):
            w=t0+j/rate-time.time()
            if w>0: await asyncio.sleep(w)
            for _ in range(200):
                try: _,c=await loop.create_connection(lambda:Client(r,delays),'127.0.0.1',port); cs.append(c); break
                except OSError: again+=1; await asyncio.sleep(0.05)
        done,_=await asyncio.wait([c.up for c in cs],timeout=20); up=sum(f.result() for f in done)
        pipe.send(('up',up,again)); start=pipe.recv(); sent=[0]*rooms; lag=0
        async def talk(c,i):
            nonlocal lag
            due=start+rnd.random()*every; q=0
            while due<start+seconds:
                d=due-time.time()
                if d>0: await asyncio.sleep(d)
                lag=max(lag,time.time()-due)
                if c.lost: return
                c.t.write(masked(1,f'{k}.{i}.{q}|{time.time():.6f}|'.encode().ljust(60,b'x'))); sent[c.room]+=1; q+=1; due+=every
        await asyncio.gather(*(talk(c,i) for i,c in enumerate(cs)))
        end=time.time()+5
        while time.time()<end and any(c.got<sent[c.room] for c in cs): await asyncio.sleep(0.1)
        by={}
        for c in cs: by.setdefault(c.room,set()).add((c.got,c.crc))
        delays.sort()
        pipe.send(('end',sum(sent[c.room] for c in cs),sum(c.got for c in cs),sum(len(v)>1 for v in by.values()),sum(c.lost for c in cs),sum(c.bad for c in cs),delays[::max(1,len(delays)//50000)],delays[-1] if delays else 0,lag))
        pipe.recv()
        for c in cs: c.t.abort()
        await asyncio.sleep(0.1)
    asyncio.run(main())
if __name__=='__main__':
    clients,size=int(sys.argv[1]),int(sys.argv[2]); every,seconds=float(sys.argv[3]),float(sys.argv[4]); cmd=sys.argv[5:]
    srv=subprocess.Popen(cmd+[str(clients//size)],stderr=subprocess.PIPE,text=True)
    def info():
        o=subprocess.run(['ps','-o','rss=,time=','-p',str(srv.pid)],capture_output=True,text=True).stdout.split()
        if not o: return 0,0
        m,s=o[1].split(':'); return int(o[0])/1024,int(m)*60+float(s)
    try:
        port=int(srv.stderr.readline().split()[1]); ctx=mp.get_context('fork'); P=4; pipes=[]; base=info()[0]
        for k in range(P):
            a,b=ctx.Pipe(); ctx.Process(target=part,args=(k,P,clients,size,every,seconds,port,b),daemon=True).start(); pipes.append(a)
        ups=[a.recv() for a in pipes]; time.sleep(1); idle,cpu0=info(); start=time.time()+0.3
        thr=len(subprocess.run(['ps','-M','-p',str(srv.pid)],capture_output=True,text=True).stdout.splitlines())-1
        for a in pipes: a.send(start)
        ends=[a.recv() for a in pipes]; mem,cpu1=info(); d=sorted(x for e in ends for x in e[6]); q=lambda p:round(d[min(len(d)-1,int(len(d)*p))]*1000,2) if d else None
        for a in pipes: a.send(0)
        time.sleep(1); after=info()[0]
        o=subprocess.run(['footprint','-p',str(srv.pid)],capture_output=True,text=True).stdout; m=re.search(r'phys_footprint_peak: ([\d.]+) (KB|MB|GB)',o)
        peak=round(float(m[1])*{'KB':1/1024,'MB':1,'GB':1024}[m[2]],1) if m else None
        print(json.dumps({'cmd':' '.join(cmd),'clients':clients,'size':size,'up':sum(u[1] for u in ups),'again':sum(u[2] for u in ups),'due':sum(e[1] for e in ends),'got':sum(e[2] for e in ends),'rooms_differ':sum(e[3] for e in ends),'lost':sum(e[4] for e in ends),'bad':sum(e[5] for e in ends),'p50':q(.5),'p99':q(.99),'max':round(max(e[7] for e in ends)*1000,1),'mb_empty':round(base,1),'mb_idle':round(idle,1),'mb':round(mem,1),'mb_after':round(after,1),'mb_peak':peak,'cpu':round(cpu1-cpu0,2),'threads':thr,'lag_ms':round(max(e[8] for e in ends)*1000,1),'alive':srv.poll() is None}),flush=True)
    finally: srv.kill()
