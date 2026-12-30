"""python3 chat_idle.py CLIENTS SECONDS COMMAND...: processor time of the server while connected clients say nothing."""
import asyncio,subprocess,sys,time,chat
n,secs=int(sys.argv[1]),float(sys.argv[2]); srv=subprocess.Popen(sys.argv[3:]+[str(n//10)],stderr=subprocess.PIPE,text=True)
def cpu():
    m,s=subprocess.run(['ps','-o','time=','-p',str(srv.pid)],capture_output=True,text=True).stdout.strip().split(':'); return int(m)*60+float(s)
async def main():
    port=int(srv.stderr.readline().split()[1]); loop=asyncio.get_running_loop(); cs=[]
    for j in range(n):
        for _ in range(100):
            try: _,c=await loop.create_connection(lambda:chat.Client(j%(n//10),[]),'127.0.0.1',port); cs.append(c); break
            except OSError: await asyncio.sleep(0.05)
        if j%10==9: await asyncio.gather(*(c.up for c in cs[-10:]))
    await asyncio.sleep(1); a=cpu(); await asyncio.sleep(secs); b=cpu()
    print(' '.join(sys.argv[3:]),n,'clients, up',sum(c.up.result() for c in cs),'lost',sum(c.lost for c in cs),f'idle processor use {100*(b-a)/secs:.1f}% of one core')
    for c in cs: c.t.abort()
try: asyncio.run(main())
finally: srv.kill()
