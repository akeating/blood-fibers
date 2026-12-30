"""python3 split_checks.py versions/standard/site/rel: what the split server does when clients leave and when the store fails."""
import os,socket,struct,subprocess,sys,threading,time
D=os.path.dirname(os.path.dirname(os.path.abspath(__file__)))+'/shop/data'
def listen(): s=socket.socket(); s.bind(('127.0.0.1',0)); s.listen(1024); return s
def val(c,i): return ord(c)*1000+i*{'a':3,'c':5,'q':7,'r':11,'s':13,'o':17}[c]
db,store=listen(),listen(); mode=['ok']; delay=[.5]; short=[0]; asked=[0]
def dbconn(c):
    f=c.makefile('rb')
    for l in f:
        k,i=l.decode().split(); time.sleep(short[0]); c.sendall(b'%d\n'%val(k,int(i)))
def stconn(c):
    asked[0]+=1
    try:
        b=b''
        while b'\r\n\r\n' not in b:
            d=c.recv(4096)
            if not d: return
            b+=d
        i=int(b.split(b' ',2)[1].rsplit(b'/',1)[1]); time.sleep(delay[0]); body=b'%d'%val('o',i); m=mode[0]
        if m=='ok': c.sendall(b'HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: %d\r\n\r\n'%len(body)+body)
        if m=='pieces':
            for x in (b'HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: %d\r\n\r\n'%len(body),body[:2],body[2:]): c.sendall(x); time.sleep(.05)
        if m=='500': c.sendall(b'HTTP/1.1 500 No\r\nConnection: close\r\nContent-Length: 2\r\n\r\nno')
        if m=='cut': c.sendall(b'HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 50\r\n\r\nxx')
    except OSError: pass
    finally: c.close()
def loop(s,f):
    while True:
        try:
            c,_=s.accept(); threading.Thread(target=f,args=(c,),daemon=True).start()
        except OSError: return   # the store was closed
for s,f in((db,dbconn),(store,stconn)): threading.Thread(target=loop,args=(s,f),daemon=True).start()
P=subprocess.Popen([sys.argv[1],'split',D,str(db.getsockname()[1]),str(store.getsockname()[1]),'16','20'],stderr=subprocess.PIPE,text=True)
port=int(P.stderr.readline().split()[1].strip(',')); time.sleep(1); err=[]; threading.Thread(target=lambda:err.extend(P.stderr),daemon=True).start()
def ask(path):
    c=socket.create_connection(('127.0.0.1',port)); c.sendall(f'GET {path} HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n'.encode()); return c
def read(c):
    c.settimeout(20); b=b''
    try:
        while True:
            d=c.recv(65536)
            if not d: break
            b+=d
    except ConnectionError: pass
    h,_,x=b.partition(b'\r\n\r\n'); return h[9:12].decode(),x
def many(n,path):
    out=[None]*n
    def one(k): out[k]=read(ask(path))
    # macOS lets 128 connections wait for `accept` and resets the rest. The store here can be late, so 100 start at a time.
    t=[threading.Thread(target=one,args=(k,)) for k in range(n)]
    for k,x in enumerate(t):
        if k and k%100==0: time.sleep(.15)
        x.start()
    [x.join() for x in t]; return out
def body(s): return b'%x\r\n%s\r\n0\r\n\r\n'%(len(s),s)
def fds(): return len(subprocess.run(['lsof','-a','-p',str(P.pid),'-iTCP','-n','-P'],capture_output=True,text=True).stdout.splitlines())
def left(): return int(read(ask('/promised'))[1])
def check(name,ok,seen=''): print('ok  ' if ok else 'BAD ',name,'' if ok else seen,flush=True)
full=b'%d'%sum(val(c,8) for c in 'acqrso')
x=many(200,'/one/8'); check('200 at once',all(r==('200',body(full)) for r in x),[r for r in x if r!=('200',body(full))][:5]); check('nothing left',left()==0,left())
mode[0]='pieces'; x=many(50,'/one/8'); check('a reply in pieces',all(r==('200',body(full)) for r in x),x[:2])
for m in ('500','cut'):
    mode[0]=m; x=many(50,'/one/8'); check(f'store answers "{m}": the reply is cut off',all(r[0]=='200' and not r[1].endswith(b'0\r\n\r\n') for r in x),x[:2]); check('nothing left',left()==0,left())
mode[0]='ok'; time.sleep(.5); base=fds(); delay[0]=2; cs=[ask('/one/8') for _ in range(300)]; time.sleep(1); during=left()
for k,c in enumerate(cs):
    if k%2: c.setsockopt(socket.SOL_SOCKET,socket.SO_LINGER,struct.pack('ii',1,0))
    c.close()
time.sleep(.5); after=left(); time.sleep(3.5); check('300 clients leave while they wait',during==300 and after==0 and fds()<=base,(during,after,base,fds()))
cs=[ask('/one/8') for _ in range(300)]
for c in cs: c.setsockopt(socket.SOL_SOCKET,socket.SO_LINGER,struct.pack('ii',1,0)); c.close()
time.sleep(5); check('300 clients leave at once',left()==0 and fds()<=base,(left(),base,fds()))
short[0]=.02; asked[0]=0; cs=[ask('/one/8') for _ in range(300)]; time.sleep(.05)
for c in cs: c.close()
time.sleep(4); short[0]=0; check('300 clients leave during the short calls',left()==0 and fds()<=base,(left(),base,fds())); check('no call to the store for them',asked[0]==0,asked[0])
delay[0]=.1; x=many(100,'/one/8'); check('still works',all(r==('200',body(full)) for r in x),x[:2])
store.close(); time.sleep(.2); x=many(20,'/one/8'); check('no store at all',all(not r[1].endswith(b'0\r\n\r\n') for r in x),x[:2]); check('nothing left',left()==0,left())
print('alive' if P.poll() is None else 'DIED',''.join(err)[:1500]); P.kill()
