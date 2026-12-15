#!/bin/bash
# usage: prof_report.sh OUTDIR  -> writes report_*.txt for the ball break and line carve windows
O=$1; P=/usr/lib/linux-tools-6.8.0-155/perf; L=$O/tour_prof.log
win() { # $1 start pattern, $2 end pattern
  python3 - "$L" "$1" "$2" <<'PY'
import sys,re
f,a,b=sys.argv[1:4]; t0=t1=None
for l in open(f):
    p=l.split(' ',1)
    if len(p)<2: continue
    if t0 is None and a in p[1]: t0=float(p[0])
    elif t0 is not None and b in p[1]: t1=float(p[0]); break
print("%.6f,%.6f %.3f" % (t0,t1,t1-t0))
PY
}
read BW BD <<< "$(win 'point 26 14.5 -45.5' 'point: set, 0 points: Ball: broke')"
read LW LD <<< "$(win 'point 36.5 19.5 -75' 'Line: carved')"
echo "ball break window $BW ($BD s); line carve window $LW ($LD s)" | tee $O/windows.txt
for n in ball:$BW line:$LW; do
  k=${n%%:*}; w=${n#*:}
  R="$P report -i $O/perf.data --stdio --time $w"
  $R --sort pid,comm --no-children -g none 2>/dev/null | grep -v '^#' | grep -v '^$' | head -15 > $O/report_${k}_threads.txt
  $R --no-children --sort symbol -g none --percent-limit 0.3 2>/dev/null | grep -v '^$' | head -60 > $O/report_${k}_self.txt
  $R --children --sort symbol -g none --percent-limit 0.3 2>/dev/null | grep -v '^$' | head -60 > $O/report_${k}_children.txt
  $R --no-children --sort symbol -g callee,0.5,2 --percent-limit 2 2>/dev/null > $O/report_${k}_callers.txt
done
