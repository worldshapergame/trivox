# usage: perf script -F tid,ip,sym | python3 -I prof_incl.py MAINTID N  -> top N inclusive (each symbol counted once per sample)
import sys, re, collections
tid0 = sys.argv[1]; N = int(sys.argv[2])
def clean(s):
    s = s.replace('(anonymous namespace)::', '').replace('build::', '')
    o = ''; d = 0
    for c in s:
        if c == '(': d += 1
        if d == 0: o += c
        if c == ')': d -= 1
    return re.sub(r'\+0x[0-9a-f]+$', '', o.strip())
inc = collections.Counter(); selfc = collections.Counter(); n = 0; cur = None; tid = None
def flush():
    global n
    if cur is None or tid != tid0: return
    n += 1
    if cur: selfc[cur[0]] += 1
    for f in set(cur): inc[f] += 1
for l in sys.stdin:
    if not l.strip():
        flush(); cur = None; continue
    if cur is None:
        tid = l.split()[0]; cur = []; continue
    p = l.strip().split(' ', 1)
    cur.append(clean(p[1].rsplit(' (', 1)[0]) if len(p) > 1 else '?')
flush()
print('main-thread samples: %d (1 ms each)' % n)
print('  incl%    self%   symbol')
for k, v in inc.most_common(N): print('%6.2f%%  %6.2f%%   %s' % (100.0 * v / n, 100.0 * selfc[k] / n, k[:120]))
