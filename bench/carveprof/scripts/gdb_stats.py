import sys, re, collections
lines = open(sys.argv[1], errors='replace').read().splitlines()
phase = None; data = {'ball': [], 'line': []}
for l in lines:
    if '[test] point 26 14.5' in l: phase = 'ball'; continue
    if phase == 'ball' and 'Ball: broke' in l: phase = None; continue
    if '[test] point 36.5' in l: phase = 'line'; continue
    if phase == 'line' and 'Line: carved' in l: phase = None; continue
    if phase and l.startswith('GDB '):
        p = l.split(); data[phase].append((p[1], dict(kv.split('=') for kv in p[2:])))
for ph, ev in data.items():
    print('== %s: %d events' % (ph, len(ev)))
    by = collections.defaultdict(list)
    for t, kv in ev: by[t].append(kv)
    cc = [int(k['cuts']) for k in by['carveCPs']]
    if cc:
        print('carveCPs calls %d; cuts per call: %s; sum of cuts %d' % (len(cc), dict(sorted(collections.Counter(cc).items())), sum(cc)))
    ic = [int(k['s']) for k in by['isConvex']]
    if ic:
        ic.sort()
        print('isConvex calls %d; faces min %d median %d p90 %d max %d; sum faces^2 = %.3g' % (len(ic), ic[0], ic[len(ic)//2], ic[int(len(ic)*.9)], ic[-1], sum(x*x for x in ic)))
    cs = [(int(k['A']), int(k['B'])) for k in by['csgSubtract'] if '?' not in (k['A'], k['B'])]; print('csgSubtract calls %d (sizes readable in %d)' % (len(by['csgSubtract']), len([k for k in by['csgSubtract'] if '?' not in (k['A'], k['B'])])))
    if cs:
        a = sorted(x for x, y in cs); b = sorted(y for x, y in cs)
        print('csgSubtract calls %d; A faces median %d max %d; B (cutter) faces median %d max %d' % (len(cs), a[len(a)//2], a[-1], b[len(b)//2], b[-1]))
    cr = sorted(int(k['ps']) for k in by['closeCracks'] if k['ps'] != '?'); print('closeCracks calls %d' % len(by['closeCracks']))
    if cr:
        print('closeCracks calls %d; polys median %d p90 %d max %d; sum %d' % (len(cr), cr[len(cr)//2], cr[int(len(cr)*.9)], cr[-1], sum(cr)))
