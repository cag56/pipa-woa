#!/usr/bin/env bash
# Compare PipaUnixToCivil with Python datetime on edge cases + 300k random values (1970..2200).
set -euo pipefail
D=$(mktemp -d)
gcc -O2 -Wall -Werror -o "$D/t" "$(dirname "$0")/timeconv_test.c"
python3 -I -c "
import random
random.seed(8250)
v=[0,59,60,86399,86400,951782400,951868800,4107456000,1796050927,315964800,2**32-1,7258118399]
v+=[random.randrange(0,7258118400) for _ in range(300000)]
print('\n'.join(map(str,v)))" > "$D/in"
"$D/t" < "$D/in" > "$D/out"
python3 -I -c "
import datetime,sys
bad=0;n=0
for line in open('$D/out'):
    u,d,t=line.split(); n+=1
    e=datetime.datetime(1970,1,1)+datetime.timedelta(seconds=int(u))
    if e.strftime('%Y-%m-%d %H:%M:%S')!=d+' '+t: bad+=1; print('MISMATCH',line.strip(),e)
print('checked',n,'mismatches',bad); sys.exit(1 if bad else 0)"
