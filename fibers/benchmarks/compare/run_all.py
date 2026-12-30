"""Repeats the comparison: python3 run_all.py SET FILE. Appends one line of JSON for each run to FILE. Do not use the
computer for other heavy work meanwhile. SET, with about how long it takes:
site-typical (30 minutes), site-waits (10), site-split (13), shop-rates (50), shop-delays (15), shop-highest (6), shop-stall (7).
The versions take turns, except in site-waits and part of site-split, where they run side by side because they need almost no processor time."""
import os, subprocess, sys
HERE=os.path.dirname(os.path.abspath(__file__)); V=['standard','raised','modified']
if len(sys.argv)!=3: sys.exit(__doc__)
name,path=sys.argv[1],os.path.abspath(sys.argv[2])
def start(script,workers,*a):
    e=dict(os.environ)
    if workers: e['W']=str(workers)
    return a,subprocess.Popen([sys.executable,HERE+'/'+script,*map(str,a)],env=e,stdout=subprocess.PIPE,stderr=subprocess.PIPE,text=True)
def finish(run):
    a,p=run; o,e=p.communicate(timeout=180); l=o.strip().split('\n')[-1]
    if not l.startswith('{'): l=f'ERR {a} '+e[-300:].replace('\n',' ')
    with open(path,'a') as f: f.write(l+'\n')
def shop(k,many,*a):
    for v in V[k%3:]+V[:k%3]: finish(start('shop.py',0 if v=='standard' else 12000 if many and v=='modified' else 3070,v,*a))
if name=='site-typical':
    for k in range(3):
        for rate,db,store in ((2000,2,100),(3000,2,100),(500,2,1000),(1000,2,1000),(2000,2,1000),(500,20,100)):
            for form in ('one','all'):
                for v in V[k:]+V[:k]: finish(start('site.py',0,'typical',v,form,rate,8,db,store))
        finish(start('site.py',0,'typical','standard','all',1000,8,2,1000,64))
elif name=='site-waits':
    for k in range(2):
        for rate in (10,20,40):
            for r in [start('site.py',0,'waits',v,'one',rate,60,2,20000) for v in V]: finish(r)
elif name=='site-split':
    for k in range(2):
        for rate in (20,40):
            for r in [start('site.py',0,'waits',v,'one',rate,60,2,20000) for v in ('standard','split','modified')]: finish(r)
    for k in range(3):
        for v in ('split','modified'): finish(start('site.py',0,'waits',v,'one',200,30,2,20000))
elif name=='shop-rates':
    for k in range(5):
        for rate in (250,500,1000,2000,3000): shop(k,False,rate,20,1000,1)
elif name=='shop-delays':
    for k in range(3):
        for ms in (0,10,50,200,1000,5000): shop(k,ms==5000,1000,10,ms,1)
elif name=='shop-highest':
    for k in range(3):
        for rate in (3500,4000,4500): shop(k,True,rate,10,1000,1)
elif name=='shop-stall':
    for k in range(3): shop(k,True,1000,30,50,1,6,10)
else: sys.exit(__doc__)
