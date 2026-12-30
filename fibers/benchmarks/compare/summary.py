"""python3 summary.py FILE...: for each load and version the middle run [lowest-highest]. Times are in ms, for half and for
99 of 100 requests. `none` means that so many had no correct answer. Processor time is per correct answer."""
import collections, json, sys
I=float('inf')
def mid(x,n=0):
    x=sorted(I if v is None else v for v in x); f=lambda v:'none' if v==I else f'{v:.{n}f}'
    return f'{f(x[(len(x)-1)//2])} [{f(x[0])}-{f(x[-1])}]'
if len(sys.argv)<2: sys.exit(__doc__)
for path in sys.argv[1:]:
    print('==',path); g={}
    for l in open(path):
        if l[0]!='{': print(l.strip()); continue
        d=json.loads(l)
        if 'cmd' in d: g.setdefault((d['clients'],round(d['due']/d['clients']),d['cmd']),[]).append(d); continue
        load=f"{d['form']} database {d['db_ms']:.0f} store {d['store_ms']:.0f}" if 'form' in d else f"stock {d['ms']:.0f}"+(' stalls' if 'series' in d else '')
        g.setdefault((load,d['rate'],['standard','split','raised','modified'].index(d['v']),int(d['workers'])),[]).append(d)
    for k,D in sorted(g.items()):
        if 'cmd' in D[0]:
            print(f"{k[0]} clients, {k[1]} texts for each, {k[2]}, {len(D)} runs: got {sum(d['got'] for d in D)} of {sum(d['due'] for d in D)}")
            print(f"    delay half {mid([d['p50'] for d in D],2)}   99% {mid([d['p99'] for d in D],1)}   longest {mid([d['max'] for d in D],1)}")
            print(f"    {mid([d['mb_idle'] for d in D],1)} MB, {mid([d['threads'] for d in D])} threads, processor {mid([d['cpu'] for d in D],2)} s"+(f", peak {mid([d['mb_peak'] for d in D],1)} MB" if D[0].get('mb_peak') else ''))
            continue
        bad=collections.Counter()
        for d in D: bad.update(d['bad'])
        kinds=[n for n in ('page','store','file','order','price','save','report') if isinstance(D[0].get(n),list)]
        print(f"{k[0]}, {k[1]:.0f}/s, {D[0]['v']}, {k[3]} workers, {len(D)} runs: answered {mid([100*d['ok']/d['sent'] for d in D],1)}% {dict(bad) or ''}")
        for n in kinds: print(f"    {n:7} half {mid([d[n][0] for d in D],1)}   99% {mid([d[n][1] for d in D],1)}")
        print(f"    {mid([d['mb'] for d in D])} MB, {mid([d['threads'] for d in D])} threads, processor {mid([1000*d['cpu']/max(1,d['ok']) for d in D],2)} ms")
