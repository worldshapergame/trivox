import gdb
def n(v):
    try:
        return int(v['_M_impl']['_M_finish'] - v['_M_impl']['_M_start'])
    except Exception:
        return -1
class BP(gdb.Breakpoint):
    def __init__(self, loc, tag, names):
        super().__init__(loc, internal=False)
        self.tag = tag; self.names = names
    def stop(self):
        f = gdb.selected_frame(); vals = []
        for nm in self.names:
            try: vals.append('%s=%d' % (nm, n(f.read_var(nm))))
            except Exception: vals.append('%s=?' % nm)
        print('GDB %s %s' % (self.tag, ' '.join(vals)), flush=True)
        return False
gdb.execute('set pagination off')
gdb.execute('set print thread-events off')
for s in ('SIGPIPE', 'SIGUSR1', 'SIG34'):
    try: gdb.execute('handle %s nostop noprint pass' % s)
    except Exception: pass
BP('carve.cpp:1242', 'carveCPs', ['cuts'])
BP('carve.cpp:549', 'isConvex', ['s'])
BP('carve.cpp:236', 'csgSubtract', ['A', 'B'])
BP('carve.cpp:919', 'closeCracks', ['ps'])
gdb.execute('run')
