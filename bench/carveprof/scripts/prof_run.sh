#!/bin/sh
# usage: prof_run.sh OUTDIR  -- runs tours/carveprof.txt under perf (mono clock), log stamped with absolute CLOCK_MONOTONIC
O=$1
P=/usr/lib/linux-tools-6.8.0-155/perf
rm -rf $O/data_prof $O/shots_prof $O/perf.data; mkdir -p $O/shots_prof
cd /home/user/bench/C3
start=$(date +%s.%N)
{ LIBGL_ALWAYS_SOFTWARE=1 timeout 900 xvfb-run -a -s "-screen 0 2560x1440x24" $P record -k mono -F 999 -g -o $O/perf.data -- ./build-prof/trivox --test tours/carveprof.txt --data $O/data_prof --shots $O/shots_prof; echo "EXIT $?"; } 2>&1 | python3 -u -c '
import sys,time
for l in sys.stdin: sys.stdout.write("%.3f %s" % (time.monotonic(), l))' > $O/tour_prof.log
echo "prof wall $(echo "$(date +%s.%N) - $start" | bc) s, $(tail -1 $O/tour_prof.log)" >> $O/times.txt
