"""One run: python3 site.py MIX VERSION FORM RATE SECONDS DB_MS STORE_MS [WORKERS [CONNECTIONS]]. Prints one line of JSON.
VERSION is `standard`, `raised` or `modified`: see versions.sh. `split` is `standard` with pages that hold no task while
the store has not answered. It has only the form `one`. FORM is `one` (calls in turn) or `all` (in parallel).
MIX `typical`: 80% of requests are pages of five short calls, a quarter of them with one more to the store. 20% read a file.
MIX `waits`: 50% are pages that call the store, a stand-in for an AI model. 40% are other pages, and 10% read a file.
Arrivals keep their schedule whatever the server does. A request without a
correct answer 10 s after the last arrival has failed (45 s with `waits`), and percentiles count it as slower than all others."""
import asyncio, json, multiprocessing as mp, os, random, resource, socket, struct, subprocess, sys, time
HERE=os.path.dirname(os.path.abspath(__file__)); TOP=os.path.dirname(HERE); DATA=TOP+'/shop/data'
if not os.path.exists(DATA+'/expected.json'): sys.exit('The files in shop/data are missing. Run `python3 load.py 100 1 50 1 ./rel fibers 100` in shop once.')
WAITS=len(sys.argv)>1 and sys.argv.pop(1)=='waits'; LIMIT=45 if WAITS else 10; IDS=100; CACHE_MS=1; RST=struct.pack('ii',1,0)
hard=resource.getrlimit(resource.RLIMIT_NOFILE)[1]; resource.setrlimit(resource.RLIMIT_NOFILE,(min(100000,hard),hard))
def val(c,i): return ord(c)*1000+i*{'a':3,'c':5,'q':7,'r':11,'s':13,'o':17}[c]
def want(kind,i): return 100+i if kind=='file' else sum(val(c,i) for c in ('acqrso' if i%4==0 else 'acqrs'))
def database(sock,ms,_):
    class C(asyncio.Protocol):
        def connection_made(self,t): self.t,self.b=t,b''; t.get_extra_info('socket').setsockopt(socket.IPPROTO_TCP,socket.TCP_NODELAY,1)
        def data_received(self,d):
            self.b+=d
            while b'\n' in self.b:
                q,self.b=self.b.split(b'\n',1); c,i=q.decode().split()
                asyncio.get_running_loop().call_later((CACHE_MS if c=='c' else ms)/1000,self.t.write,b'%d\n'%val(c,int(i)))
    serve(sock,C)
def store(sock,ms,_):
    class C(asyncio.Protocol):
        def connection_made(self,t): self.t,self.b=t,b''; t.get_extra_info('socket').setsockopt(socket.SOL_SOCKET,socket.SO_LINGER,RST)
        def data_received(self,d):
            self.b+=d
            if b'\r\n\r\n' in self.b: asyncio.get_running_loop().call_later(ms/1000,self.reply)
        def reply(self):
            if self.t.is_closing(): return
            body=b'%d'%val('o',int(self.b.split(b' ',2)[1].rsplit(b'/',1)[1]))
            self.t.write(b'HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nConnection: close\r\nContent-Length: %d\r\n\r\n'%len(body)+body)
            asyncio.get_running_loop().call_later(5,self.t.abort)
        def eof_received(self): self.t.abort()
    serve(sock,C)
def serve(sock,C):
    async def run():
        s=await asyncio.get_running_loop().create_server(C,sock=sock,backlog=1024); await s.serve_forever()
    asyncio.run(run())
def pick(rnd,form):
    if not WAITS: return ('file' if rnd.random()<0.2 else form),rnd.randrange(IDS)
    x=rnd.random(); i=rnd.randrange(IDS//4)*4
    return ('file',i) if x<0.1 else (form,i) if x<0.6 else (form,i+rnd.randrange(1,4))
def plain(h,b):
    if b'chunked' not in h.lower(): return b
    out=b''
    while b:
        n,_,b=b.partition(b'\r\n'); n=int(n,16)
        if n==0: return out
        out+=b[:n]; b=b[n+2:]
    return b'cut off'
def clients(k,n,form,rate,seconds,port,begin,out):
    rnd=random.Random(7+k); rows=[]; lag=0
    async def one(kind,i,due):
        w=None; r='failed'
        try:
            rd,w=await asyncio.open_connection('127.0.0.1',port)
            w.get_extra_info('socket').setsockopt(socket.SOL_SOCKET,socket.SO_LINGER,RST)
            w.write(f"GET /{kind}/{i} HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n".encode())
            b=await rd.read(); h,_,body=b.partition(b'\r\n\r\n'); body=plain(h,body)
            r='closed' if not b else 'status '+h[9:12].decode('latin1') if not h.startswith(b'HTTP/1.1 200') else 'ok' if body.isdigit() and int(body)==want(kind,i) else 'wrong'
        except OSError: r='refused'
        except asyncio.CancelledError: r='unanswered'
        finally:
            rows.append(('file' if kind=='file' else 'store' if i%4==0 else 'page',due,(time.time()-begin.value-due)*1000,r)); w and w.transport.abort()
    async def main():
        nonlocal lag
        while not begin.value: await asyncio.sleep(0.001)
        ts=set()
        for m in range(k,int(rate*seconds),n):
            due=m/rate; d=begin.value+due-time.time()
            if d>0: await asyncio.sleep(d)
            lag=max(lag,time.time()-begin.value-due)
            t=asyncio.create_task(one(*pick(rnd,form),due)); ts.add(t); t.add_done_callback(ts.discard)
        if ts:
            _,late=await asyncio.wait(set(ts),timeout=max(0.1,begin.value+seconds+LIMIT-time.time()))
            for t in late: t.cancel()
            if late: await asyncio.wait(late,timeout=5)
    asyncio.run(main()); out.send((rows,lag))
def pct(rows,p):
    a=sorted(x[2] if x[3]=='ok' else 1e12 for x in rows); v=a[min(len(a)-1,int(len(a)*p))] if a else 1e12
    return None if v>=1e12 else round(v,1)
if __name__=='__main__':
    v,form=sys.argv[1:3]; rate,seconds,db_ms,st_ms=map(float,sys.argv[3:7]); workers=(sys.argv+['']*2)[7] or {'standard':'0','split':'100','raised':'3070','modified':'3070'}[v]; conns=(sys.argv+['']*3)[8] or '20'
    ctx=mp.get_context('fork'); begin=ctx.Value('d',0); back=[]; ports=[]
    for f,ms,n in ((database,db_ms,3),(store,st_ms,1)):
        ls=socket.socket(); ls.setsockopt(socket.SOL_SOCKET,socket.SO_REUSEADDR,1); ls.bind(('127.0.0.1',0)); ls.listen(1024); ports.append(str(ls.getsockname()[1]))
        for _ in range(n): p=ctx.Process(target=f,args=(ls,ms,0),daemon=True); p.start(); back.append(p)
    time.sleep(0.3); srv=subprocess.Popen([TOP+'/site/rel' if v=='modified' else HERE+f"/versions/{'standard' if v=='split' else v}/site/rel",{'modified':'fibers','split':'split'}.get(v,'pool'),DATA,*ports,workers,conns],stderr=subprocess.PIPE,text=True)
    def info():
        o=subprocess.run(['ps','-o','rss=,time=','-p',str(srv.pid)],capture_output=True,text=True).stdout.split()
        if not o: return 0,0
        m,s=o[1].split(':'); return int(o[0])//1024,int(m)*60+float(s)
    try:
        line=srv.stderr.readline(); port=int(line.split()[1].strip(',')); time.sleep(1.5); N=4; pipes=[]
        for k in range(N):
            a,b=ctx.Pipe(); ctx.Process(target=clients,args=(k,N,form,rate,seconds,port,begin,b),daemon=True).start(); pipes.append(a)
        time.sleep(0.3); cpu0=info()[1]; begin.value=time.time()+0.2; end=time.time()+seconds; mem=0
        while time.time()<end: time.sleep(0.5); mem=max(mem,info()[0])
        thr=len(subprocess.run(['ps','-M','-p',str(srv.pid)],capture_output=True,text=True).stdout.splitlines())-1; cpu1=info()[1]
        rows=[];lag=0
        for a in pipes: r,l=a.recv(); rows+=r; lag=max(lag,l)
        m,cpu2=info(); mem=max(mem,m); bad={}
        for r in rows:
            if r[3]!='ok': bad[r[3]]=bad.get(r[3],0)+1
        res={'v':v,'form':form,'rate':rate,'s':seconds,'db_ms':db_ms,'store_ms':st_ms,'conns':conns,'workers':line.split()[2],'sent':len(rows),'ok':sum(r[3]=='ok' for r in rows),'bad':bad,'mb':mem,'threads':thr,'cores':round((cpu1-cpu0)/seconds,2),'cpu':round(cpu2-cpu0,2),'lag_ms':round(lag*1000),'alive':srv.poll() is None}
        for n in ('page','store','file'):
            x=[r for r in rows if r[0]==n]; res[n]=[pct(x,.5),pct(x,.99),pct(x,.999)]
        print(json.dumps(res),flush=True)
    finally:
        srv.kill(); [p.kill() for p in back]
