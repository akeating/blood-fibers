# rest.py BINARY MODE RUNNER N : memory (MB) 1.5 s after the actors were made, and 3 s after each got a message.
import subprocess,sys,time,re
p=subprocess.Popen(sys.argv[1:],stderr=subprocess.PIPE,text=True)
def mb():
    o=subprocess.run(['footprint','-p',str(p.pid)],capture_output=True,text=True).stdout
    m=re.search(r'Footprint: ([\d.]+) (KB|MB|GB)',o); f=float(m[1])*{'KB':1/1024,'MB':1,'GB':1024}[m[2]] if m else -1
    return round(f,1)
out=[]
for line in p.stderr:
    if line.startswith('made'): time.sleep(1); out.append(('made',mb()))
    if line.startswith('sent'): time.sleep(2.5); out.append(('after',mb())); th=len(subprocess.run(['ps','-M','-p',str(p.pid)],capture_output=True,text=True).stdout.splitlines())-1
    if line.startswith('total'): out.append(line.strip())
print(" ".join(sys.argv[1:]),out,"threads",th)
