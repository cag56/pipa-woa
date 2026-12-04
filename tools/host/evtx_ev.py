import sys, re
from Evtx.Evtx import Evtx
ids=set(int(x) for x in sys.argv[2].split(','))
with Evtx(sys.argv[1]) as l:
    for r in l.records():
        x=r.xml()
        m=re.search(r'<EventID[^>]*>(\d+)</EventID>',x)
        if not m or int(m.group(1)) not in ids: continue
        t=re.search(r'SystemTime="([^"]+)"',x).group(1)[:19]
        p=re.search(r'Provider Name="([^"]+)"',x).group(1)
        d=' '.join(f'{a}={b}' for a,b in re.findall(r'<Data Name="([^"]+)">([^<]*)</Data>',x))
        print(t,m.group(1),p,d)
