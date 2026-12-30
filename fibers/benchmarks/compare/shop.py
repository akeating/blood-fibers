"""One run: python3 shop.py VERSION RATE SECONDS STOCK_MS REPORTS [STALL_AT STALL_FOR]. Prints one line of JSON.
VERSION is `standard`, `raised` or `modified`: see versions.sh. W=3070 before the command sets the number of workers.
REPORTS is how many of 100 requests ask for a report. The stock server can stall for STALL_FOR s, STALL_AT s after the start.
Arrivals keep their schedule whatever the server does. A request without a correct answer 10 s after the last arrival
has failed, and percentiles count it as slower than all others. Clients are in 4 processes, the stock server in 2.
The side that asked closes a stock connection first and the stock server resets it, so that no port stays in use."""
import asyncio, json, multiprocessing as mp, os, random, resource, socket, struct, subprocess, sys, time
HERE=os.path.dirname(os.path.abspath(__file__)); TOP=os.path.dirname(HERE); DATA=TOP+'/shop/data'
if not os.path.exists(DATA+'/expected.json'): sys.exit('The files in shop/data are missing. Run `python3 load.py 100 1 50 1 ./rel fibers 100` in shop once.')
data=DATA; PRODUCTS,REPORT=100,1000; LIMIT=10
V={'standard':[HERE+'/versions/standard/shop/rel','pool',data,None,'0'],'raised':[HERE+'/versions/raised/shop/rel','pool',data,None,'0'],'modified':[TOP+'/shop/rel','fibers',data,None,'12000']}
hard=resource.getrlimit(resource.RLIMIT_NOFILE)[1]; resource.setrlimit(resource.RLIMIT_NOFILE,(min(100000,hard),hard))
RST=struct.pack('ii',1,0)
def stock(sock,ms,stall,begin):
    class C(asyncio.Protocol):
        def connection_made(self,t): self.t,self.b=t,b''; t.get_extra_info('socket').setsockopt(socket.SOL_SOCKET,socket.SO_LINGER,RST)
        def data_received(self,d):
            self.b+=d
            if b'\r\n\r\n' in self.b:
                wait=ms/1000; now=time.time()-begin.value if begin.value else -1
                if stall and stall[0]<=now<stall[0]+stall[1]: wait+=stall[0]+stall[1]-now
                asyncio.get_running_loop().call_later(wait,self.reply)
        def reply(self):
            if self.t.is_closing(): return
            i=int(self.b.split(b' ',2)[1].rsplit(b'/',1)[1]); body=json.dumps({'id':i,'count':i*37%91}).encode()
            self.t.write(b'HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: %d\r\n\r\n'%len(body)+body)
            asyncio.get_running_loop().call_later(5,self.t.abort)
        def eof_received(self): self.t.abort()
    async def run():
        s=await asyncio.get_running_loop().create_server(C,sock=sock,backlog=1024); await s.serve_forever()
    asyncio.run(run())
def clients(k,n,rate,seconds,reports,port,want,begin,out):
    rnd=random.Random(7+k); rows=[]; lag=0
    async def one(kind,due):
        i=rnd.randrange(PRODUCTS); w=None; r='failed'
        try:
            rd,w=await asyncio.open_connection('127.0.0.1',port)
            w.get_extra_info('socket').setsockopt(socket.SOL_SOCKET,socket.SO_LINGER,RST)
            w.write(f"GET /{kind}/{REPORT if kind=='report' else i} HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n".encode())
            b=await rd.read(); h,_,body=b.partition(b'\r\n\r\n')
            if not b: r='closed'
            elif not h.startswith(b'HTTP/1.1 200'): r='status '+h[9:12].decode('latin1')
            else: r='ok' if {'order':lambda:json.loads(body)==want['pages'][i],'price':lambda:int(body)==100+i,'save':lambda:body==b'saved %d'%i,'report':lambda:int(body)==want['report']}[kind]() else 'wrong'
        except OSError: r='refused'
        except asyncio.CancelledError: r='unanswered'
        finally:
            rows.append((kind[0],round(due,3),round((time.time()-begin.value-due)*1000,2),r)); w and w.transport.abort()
    async def main():
        nonlocal lag
        while not begin.value: await asyncio.sleep(0.001)
        ts=set(); total=int(rate*seconds)
        for m in range(k,total,n):
            due=m/rate; d=begin.value+due-time.time()
            if d>0: await asyncio.sleep(d)
            lag=max(lag,time.time()-begin.value-due)
            p,q=rnd.random()*100,rnd.random()*100
            t=asyncio.create_task(one('report' if p<reports else 'order' if q<72 else 'price' if q<96 else 'save',due)); ts.add(t); t.add_done_callback(ts.discard)
        if ts:
            _,late=await asyncio.wait(set(ts),timeout=max(0.1,begin.value+seconds+LIMIT-time.time()))
            for t in late: t.cancel()
            if late: await asyncio.wait(late,timeout=5)
    asyncio.run(main()); out.send((rows,lag))
def pct(rows,p):
    a=sorted(x[2] if x[3]=='ok' else 1e12 for x in rows)
    if not a: return None
    v=a[min(len(a)-1,int(len(a)*p))]; return None if v>=1e12 else round(v,1)
if __name__=='__main__':
    v=sys.argv[1]; rate,seconds,ms,reports=map(float,sys.argv[2:6]); stall=tuple(map(float,sys.argv[6:8])) or None
    want=json.load(open(data+'/expected.json')); begin=mp.Value('d',0); ls=socket.socket(); ls.setsockopt(socket.SOL_SOCKET,socket.SO_REUSEADDR,1); ls.bind(('127.0.0.1',0)); ls.listen(1024)
    ctx=mp.get_context('fork'); st=[ctx.Process(target=stock,args=(ls,ms,stall,begin),daemon=True) for _ in range(2)]
    for p in st: p.start()
    if v!='standard' and os.environ.get('W'): V[v][4]=os.environ['W']
    cmd=[c if c is not None else str(ls.getsockname()[1]) for c in V[v]]; shop=subprocess.Popen(cmd,stderr=subprocess.PIPE,text=True)
    try:
        line=shop.stderr.readline(); port=int(line.split()[1].strip(',')); time.sleep(1.5); N=4; pipes=[]; ps=[]
        for k in range(N):
            a,b=ctx.Pipe(); p=ctx.Process(target=clients,args=(k,N,rate,seconds,reports,port,want,begin,b),daemon=True); p.start(); pipes.append(a); ps.append(p)
        time.sleep(0.3); begin.value=time.time()+0.2; mem=0; thr=0; end=time.time()+seconds; cpu0=None
        def info():
            o=subprocess.run(['ps','-o','rss=,time=','-p',str(shop.pid)],capture_output=True,text=True).stdout.split()
            if not o: return 0,0
            m,s=o[1].split(':'); return int(o[0])//1024,int(m)*60+float(s)
        cpu0=info()[1]
        while time.time()<end:
            time.sleep(0.5); mem=max(mem,info()[0])
        thr=len(subprocess.run(['ps','-M','-p',str(shop.pid)],capture_output=True,text=True).stdout.splitlines())-1
        rows=[];lag=0
        for a in pipes: r,l=a.recv(); rows+=r; lag=max(lag,l)
        m,cpu1=info(); mem=max(mem,m); ok=sum(r[3]=='ok' for r in rows); bad={}
        for r in rows:
            if r[3]!='ok': bad[r[3]]=bad.get(r[3],0)+1
        res={'v':v,'rate':rate,'s':seconds,'ms':ms,'reports':reports,'workers':line.split()[2],'sent':len(rows),'ok':ok,'bad':bad,'mb':mem,'threads':thr,'cpu':round(cpu1-cpu0,2),'lag_ms':round(lag*1000),'alive':shop.poll() is None}
        for n,name in (('o','order'),('p','price'),('s','save'),('r','report')):
            x=[r for r in rows if r[0]==n]; res[name]=[pct(x,.5),pct(x,.99),pct(x,.999)]
        if stall:
            t={}
            for r in rows: t.setdefault(int(r[1]),[]).append(r)
            res['series']=[[s,sum(r[3]=='ok' for r in t[s]),len(t[s]),pct([r for r in t[s] if r[0]=='p'],.5),pct([r for r in t[s] if r[0]=='p'],.99),pct([r for r in t[s] if r[0]=='o'],.5),pct([r for r in t[s] if r[0]=='o'],.99)] for s in sorted(t)]
        print(json.dumps(res),flush=True)
    finally:
        shop.kill(); [p.kill() for p in st]
