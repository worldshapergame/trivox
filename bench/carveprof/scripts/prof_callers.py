# usage: perf script -F tid,ip,sym | python3 -I prof_callers.py MAINTID SYM1 SYM2 ...
# for each SYM (substring of the cleaned name): inclusive % of main-thread samples and its callers (2 levels)
import sys, re, collections
tid0 = sys.argv[1]; targets = sys.argv[2:]
def clean(s):
    s = s.replace('(anonymous namespace)::', '').replace('build::', '')
    o = ''; d = 0
    for c in s:
        if c == '(': d += 1
        if d == 0: o += c
        if c == ')': d -= 1
    return re.sub(r'\+0x[0-9a-f]+$', '', o.strip())
stacks = []; cur = None; tid = None
for l in sys.stdin:
    if not l.strip():
        if cur is not None and tid == tid0: stacks.append(cur)
        cur = None; continue
    if cur is None:
        tid = l.split()[0]; cur = []; continue
    p = l.strip().split(' ', 1)
    sym = p[1].rsplit(' (', 1)[0] if len(p) > 1 else '?'
    cur.append(clean(sym))
if cur is not None and tid == tid0: stacks.append(cur)
n = len(stacks)
print('main-thread samples: %d' % n)
for t in targets:
    inc = 0; callers = collections.Counter()
    for st in stacks:
        idx = [i for i, f in enumerate(st) if f == t or f.endswith('::' + t) or f.startswith(t + ' ')]
        if not idx: continue
        inc += 1
        i = idx[-1]  # outermost occurrence (recursion)
        callers[' <- '.join(st[i + 1:i + 3])] += 1
    print('%-28s inclusive %5.1f%% (%d ms)' % (t, 100.0 * inc / n, inc))
    for k, v in callers.most_common(4): print('      %5.1f%%  <- %s' % (100.0 * v / n, k))
