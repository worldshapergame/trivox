# usage: perf script -F tid,ip,sym,symoff,dso -G | python3 -I prof_lines.py BINARY MAINTID OUT
# self samples per inlined source function (innermost) and per source line, main thread and all threads
import sys, re, subprocess, collections
binp, main_tid, out = sys.argv[1], sys.argv[2], sys.argv[3]
nm = {}
for l in subprocess.run(['nm', '-C', '--defined-only', binp], capture_output=True, text=True).stdout.splitlines():
    p = l.split(' ', 2)
    if len(p) == 3: nm.setdefault(p[2], int(p[0], 16))
rows = []; base = None
rx = re.compile(r'^\s*(\d+)\s+([0-9a-f]+)\s+(.*)\+0x([0-9a-f]+)\s+\((.*)\)\s*$')
total = 0
for l in sys.stdin:
    total += 1
    m = rx.match(l)
    if not m: rows.append((None, None, None)); continue
    tid, ip, sym, off, dso = m.groups()
    if not dso.endswith('/trivox'): rows.append((tid, None, dso.split('/')[-1])); continue
    ip = int(ip, 16); off = int(off, 16)
    if base is None and sym in nm: base = ip - (nm[sym] + off)
    rows.append((tid, ip, sym))
addrs = sorted({ip - base for t, ip, s in rows if ip is not None})
res = subprocess.run(['addr2line', '-i', '-f', '-C', '-a', '-e', binp], input='\n'.join('%x' % a for a in addrs),
                     capture_output=True, text=True).stdout.splitlines()
info = {}; cur = None; chain = []
i = 0
while i < len(res):
    l = res[i]
    if l.startswith('0x'):
        if cur is not None: info[cur] = chain
        cur = int(l, 16); chain = []; i += 1; continue
    fn = l; loc = res[i + 1] if i + 1 < len(res) else '?'; i += 2
    loc = re.sub(r'.*/bench/C3/', '', loc); loc = re.sub(r' \(discriminator \d+\)', '', loc)
    fn = fn.replace('(anonymous namespace)::', '').replace('build::', '')
    d = 0; o = ''
    for ch_ in fn:
        if ch_ == '(' : d += 1
        if d == 0: o += ch_
        if ch_ == ')': d -= 1
    chain.append((o.strip(), loc))
if cur is not None: info[cur] = chain
def tally(sel):
    fn = collections.Counter(); ln = collections.Counter(); n = 0
    for t, ip, s in rows:
        if not sel(t): continue
        n += 1
        if ip is None: fn['[%s]' % s] += 1; continue
        ch = info.get(ip - base, [])
        if not ch: fn[s] += 1; continue
        inner_fn, inner_loc = ch[0]
        outer = ch[-1][0]
        fn[inner_fn + ('  (inlined in %s)' % outer if len(ch) > 1 and outer != inner_fn else '')] += 1
        src = [c for c in ch if c[1].startswith('src/') and not c[1].startswith(('src/build/shaper.h', 'src/core/math.h'))]
        c0 = src[0] if src else ch[0]
        ln[c0[1] + '  ' + c0[0]] += 1
    return n, fn, ln
with open(out, 'w') as f:
    for name, sel in (('main thread %s' % main_tid, lambda t: t == main_tid), ('all threads', lambda t: True)):
        n, fn, ln = tally(sel)
        f.write('== %s: %d samples (1 ms each)\n-- self by innermost source function (inlined frames resolved)\n' % (name, n))
        for k, v in fn.most_common(30): f.write('%6.2f%%  %s\n' % (100.0 * v / n, k))
        f.write('-- self by source line\n')
        for k, v in ln.most_common(25): f.write('%6.2f%%  %s\n' % (100.0 * v / n, k))
        f.write('\n')
