# BENCH-RESULT stage1-1

Stage 1 end check. A = 995daf6 (main), B = c648bcb (ccr-777edea5-b0k2xq).
Machine: cloud container, 4 cores (Intel Xeon @ 2.10GHz), Mesa 25.2.8 llvmpipe (LLVM 20), GCC 13.3 Release builds.

## 1. Two players (tests/multiplayer.sh on B): PASS

"multiplayer: all checks passed", in 111 s. No desync or FAILED lines. The only warnings are "UDP socket creation
failed, errno=97": no IPv6 in the container, harmless. The script is the same as on A, and it does not place any
Stage 1 piece (furniture, sweeps, roof, turned layers or ridge wedges). So it shows multiplayer did not regress. It
does not show that the new pieces survive multiplayer.

## 2. Phone bench: PASS (B is not slower; the noise is still large)

The script is 96062fa's tests/bench/phone.sh for both builds: `SCALES="1" DIST=4 LODDETAIL=1 REFLECT=1 LODCARDS=0`,
2400x1080, `LIBGL_ALWAYS_SOFTWARE=1`, Xvfb. Order: A1 B1 B2 A2.

Frame avg / p95 (ms). `*` = light work ran during the timed frames.

| view | A1 | B1 | B2 | A2 | B1/A1 | B2/A2 | B/A pooled | A2/A1 | B2/B1 |
|------|----|----|----|----|-------|-------|------------|-------|-------|
| wide | 308.4/357.7 | 267.0/284.7 | 287.6/346.0 | 261.8/283.7 | -13.4% | +9.9% | -2.7% | -15.1% | +7.7% |
| down | 126.7/141.9 | 113.5/137.7 | 113.9/138.5 | 110.8/122.6 | -10.4% | +2.8% | -4.3% | -12.6% | +0.3% |
| flat | 328.5/377.6 | 287.8/322.0 | 319.2/371.9 | 347.2/404.3 | -12.4% | -8.1% | -10.2% | +5.7% | +10.9% |
| lake | 392.6/455.3 | 354.5/403.9 | 385.9/465.6* | 380.9/429.3 | -9.7% | +1.3% | -4.3% | -3.0% | +8.9% |

Minutes per run: A1 10.0, B1 10.0, B2 9.9, A2 10.0. All 16 light settles took 0.6-0.9 s. 15 of 16 timed views
were clean. B2 lake had light work start after its settle had finished ("2 in view not settled").

## Where a run's 10 minutes go (B1, from log timestamps)

Each waitworld ran about 180 s, its limit: 166 s (first, which started at about 27 s), 181 s and 181 s. The
distant-terrain lines were the same after the second and third waits (839 tiles, 444 columns made, 0 exact tiles to
make, re-lighting 37 ms a second). Something stays busy without changing.

Likely cause: phone.sh sets `time 0.4` but never turns off the `time passes` rule. The sun keeps moving, so distant
terrain re-lights all the time, which keeps the wait busy. A moved sun would also explain light work starting after
a settle, as in B2 lake. This has not been tested yet; see the run below.
