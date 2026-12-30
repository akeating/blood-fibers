"""python3 chat_checks.py COMMAND..., for example python3 chat_checks.py ../chat/rel fibers: what a chat server does with
clients that stop reading, vanish or send in pieces."""
import base64,os,socket,struct,subprocess,sys,time
from chat import masked,KEY
srv=subprocess.Popen(sys.argv[1:]+['4'],stderr=subprocess.PIPE,text=True); port=int(srv.stderr.readline().split()[1])
def join(room,buf=None):
    s=socket.socket(); 
    if buf: s.setsockopt(socket.SOL_SOCKET,socket.SO_RCVBUF,buf)
    s.settimeout(3); s.connect(('127.0.0.1',port))
    s.sendall(f'GET /{room} HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: {KEY}\r\n\r\n'.encode())
    b=b''
    while not b.endswith(b'\r\n\r\n'): b+=s.recv(1)
    assert b.startswith(b'HTTP/1.1 101'); return s
def exact(s,n):
    b=b''
    while len(b)<n:
        d=s.recv(n-len(b)); 
        if not d: raise EOFError
        b+=d
    return b
def text(s):
    h=exact(s,2); n=h[1]
    if n==126: n=struct.unpack('>H',exact(s,2))[0]
    return h[0]&15,exact(s,n)
def big(t):
    m=b'\1\2\3\4'; return bytes([0x81,0x80|126])+struct.pack('>H',len(t))+m+bytes(b^m[i&3] for i,b in enumerate(t))
def fds(): return len(subprocess.run(['lsof','-nP','-a','-p',str(srv.pid),'-iTCP'],capture_output=True,text=True).stdout.splitlines())-1
def check(name,f):
    try: r=f(); print('ok  ' if r in(None,True) else 'FAIL',name,'' if r in(None,True) else r)
    except Exception as e: print('FAIL',name,type(e).__name__,e)
def pieces():
    a,b=join(0),join(0); time.sleep(.1); m=masked(1,b'in pieces')
    for x in m: a.sendall(bytes([x])); time.sleep(.002)
    a.sendall(masked(1,b'two')+masked(1,b'at once'))
    got=[text(b)[1] for _ in range(3)]; a.close(); b.close(); return got==[b'in pieces',b'two',b'at once'] or got
def ping():
    a=join(0); a.sendall(masked(9,b'hi')); r=text(a); a.close(); return r==(10,b'hi') or r
def rooms():
    a,b=join(0),join(1); time.sleep(.1); a.sendall(masked(1,b'secret')); text(a); b.settimeout(.3)
    try: r=text(b); return r
    except socket.timeout: return True
    finally: a.close(); b.close()
def slow():
    """A member that never reads must be dropped, and the others must get everything without long delays."""
    a,b,c=join(2),join(2),join(2,4096); time.sleep(.1); n=3000; worst=0
    for i in range(n):
        t=time.time(); a.sendall(big(b'%06d'%i+b'x'*4000)); ra=text(a)[1]; rb=text(b)[1]; worst=max(worst,time.time()-t)
        if ra[:6]!=b'%06d'%i or rb!=ra: return 'wrong text'
    time.sleep(12); c.settimeout(2); left=0
    try:
        while True:
            d=c.recv(65536)
            if not d: break
            left+=len(d)
    except ConnectionError: pass
    except socket.timeout: return 'still connected'
    a.close(); b.close(); print(f'     slowest round for the others {worst*1000:.1f} ms; the slow one got {left/1e6:.1f} of {n*4010/1e6:.1f} MB'); return worst<.5 or worst
def vanish():
    base=fds(); cs=[join(3) for _ in range(300)]; full=fds()
    for i,s in enumerate(cs):
        if i%3==0: s.setsockopt(socket.SOL_SOCKET,socket.SO_LINGER,struct.pack('ii',1,0))
        if i%3==1:
            try: s.sendall(masked(8,b'')) 
            except OSError: pass
        s.close()
    for _ in range(40):
        time.sleep(.1)
        if fds()<=base: break
    r=fds(); a=join(3); a.sendall(masked(1,b'still works')); t=text(a)[1]; a.close(); return (full>=base+300 and r<=base and t==b'still works') or (base,full,r,t)
print('==',' '.join(sys.argv[1:]))
for n,f in(('messages in pieces and two at once',pieces),('ping',ping),('rooms are separate',rooms),('300 clients vanish',vanish),('a client that never reads',slow)): check(n,f)
print('alive' if srv.poll() is None else 'DIED'); srv.kill()
