# CHECK-RESULT rep2 (9e85c00)

Machine: cloud container, 4 cores (Xeon), Mesa 25.2.8 llvmpipe, GCC 13.3. Release build for the tours and tests.
RelWithDebInfo build with `-fno-omit-frame-pointer` (build-prof) for the profile.

## Build and unit tests: PASS

| step | result |
|------|--------|
| build (Release) | 180 s, 0 compiler warnings |
| build-prof (RelWithDebInfo) | 171 s, 0 compiler warnings |
| TRIVOX_TEST_ONLY=carve | 920 passed, 0 failed (19 s) |
| TRIVOX_TEST_ONLY=shaper | 614 passed, 0 failed |
| full suite | 4151 passed, 0 failed (89 s) |

## Tours

| tour | exit | PNGs | seconds |
|------|------|------|---------|
| carve_pc | 124 (hit the 900 s limit) | 14 of 17 | 900 |
| carve_phone | 1 (its one `waitlit 60` failed) | 4 of 4 | 199 |
| rep_pc | 0 | 11 of 11 | 212 |
| rep_phone | 0 | 3 of 3 | 189 |
| carve_pc_tail (rerun: same setup, the last 3 views and the probes) | 1 (3 waitlit failures) | 3 of 3 | 343 |
| prof_line (under perf) | 0 | - | 132 |

**carve_pc ran out of time.** All 17 `waitlit 45` lines failed, each after its full 45 s, so the tour reached its
900 s limit after d_prism_close. The game then ignored SIGTERM and kept running until it was killed by hand (times.txt
shows 1805 s for that reason). The tour runners now use `xvfb-run ... timeout -k 10 N trivox`. carve_pc_tail took the
3 missing shots (e_cyl_close, e_ball_close, f_groove_close) and the probes.

### waitlit failures

- **PC (carve_pc 17 of 17, carve_pc_tail 3 of 3):** 2 to 15 chunks "in view not settled" each time.
  - Usual pattern: `conv 0 busy 1` with `sub N/N` and a cursor that keeps moving.
  - Chunk (0 0 -1) has `faces 14543 ... passes 12 cursor 4046 ... low 7038812`. Its cursor grows by only about
    1700-2000 per 45 s (4046, then 5746, then 7718).
  - Other chunks: `faces 1024 ... low 230400`, `(1 0 -1) faces 6059 ... low 6204416`.
  - Some chunks are `conv 1` but still have `upload 1` or `sub 1/32`.
  - Full lists are in tour_carve_pc.log and tour_carve_pc_tail.log.
- **Phone (carve_phone, `waitlit 60`):** a different pattern. The 4 unsettled chunks were `conv 1 busy 0 upload 1
  sub 1/1` with 1400-2460 passes each: they finished converting, but the upload never completed.

### Probes (carve_pc_tail)

```
[test] probe 30 12 -86 face 4: no face
[test] probe 30 12 -86 face 2: no face
[test] probe 30 12 -86 face 3: no face
[test] probe 30 13 -86 face 4: face 1302/1775 enc 1.0844 1.1818 1.4540 a255 sub 1 passes 110 conv 1 | t0 1.2547 s64 sun 0.98 sky 1.00 corners 1.2769(1.00/1.00) 1.2571(1.00/1.00) 1.2400(1.00/1.00) 1.2571(1.00/1.00)
[test] probe 30 13 -86 face 3: no face
```

## Timings (ms from the command to its answer in the log)

| step | rep1 (071672a) | rep2 carve_pc | rep2 carve_pc_tail | rep2 under perf |
|------|----------------|---------------|--------------------|-----------------|
| line carve (96 blocks) | 4690 | 5780 | 4300 | 4780 |
| smooth ball break | 2160 (565 blocks) | 4170 (533 blocks) | 3770 (533 blocks) | - |
| prism break (315 blocks) | 260 | 290 | 260 | - |
| phone line carve (54 blocks) | 2100 | 2020 | | |
| phone ball break (32 blocks) | 140 | 170 | | |

- **Line carve:** 4300-5780 ms over three samples, about the same as rep1 (4690). It is still not near the 2600
  target.
- **Smooth ball break:** slower than rep1 in both samples (4170 and 3770 ms against 2160), and it breaks fewer
  blocks (533, was 565).
- **Contention:** in both carve_pc runs the lighting threads were still busy (see waitlit above), so they shared
  the CPU with the commit. In the perf window of the line carve, though, the main thread held 95.8% of samples.

rep_pc (same tour as rep1 except one break point):

| step | rep1 | rep2 |
|------|------|------|
| carve, 24 blocks | 130 | 120 |
| ball array, 234 blocks | 190 | 190 |
| ball break array | 680 (200 blocks, from 14.5) | 410 (142 blocks; the tour now breaks from 15.5) |

## Profile: line carve with convexCuts (4780 ms window, main thread 95.8% of samples)

Top 15 by self time (profile/report_line_self.txt). Inclusive times are in profile/report_line_children.txt.

| # | self % | function |
|---|--------|----------|
| 1 | 42.2 | closeCracks |
| 2 | 8.3 | convexCuts |
| 3 | 6.4 | Builder::make |
| 4 | 3.6 | polySolid lambda |
| 5 | 3.0 | Lighting::computePlane lambda (light threads) |
| 6 | 2.7 | malloc |
| 7 | 2.2 | _int_free |
| 8 | 2.2 | finishShape |
| 9 | 2.2 | split<CP&> |
| 10 | 1.7 | toModelPolys lambda |
| 11 | 1.6 | polyHeightAt |
| 12 | 1.5 | clear_page_erms (kernel) |
| 13 | 1.5 | rectMask |
| 14 | 1.3 | ballFaces lambda |
| 15 | 1.2 | surfaceContacts |

### Inclusive

| function | inclusive % | self % |
|----------|-------------|--------|
| carveLayer | 85.0 | |
| buildCarved | 70.4 | |
| closeCracks | 43.3 | 42.2 |
| carveCPs | 20.9 | |
| convexCuts | 20.6 | |
| addMadeModel / finalizeModel | 13.0 | |
| Registry::intern / derive | 10.1 | |

### What changed since carveprof

- **Before (23a4754, 16.8 s):** isConvex was about 7 s and csgSubtract about 5 s.
- **Now:** convexCuts takes about 1.0 s. closeCracks took about 2.4 s then and takes about 2.1 s now, so it is the
  largest cost.

### Where closeCracks spends its time

Source lines (profile/lines_line.txt):
- **The edge-against-points scan, lines 955-959:** for every polygon edge, every stored corner in the 2-unit buckets
  that the edge's box touches is tested with `dot(q - a.p, d) / L2` and three `length` calls.
  - carve.cpp:957: 5.4%
  - carve.cpp:958: 3.8%
  - carve.cpp:959: 3.6%
  - carve.cpp:955: 3.4%
  - inlined `dot` (shaper.h:28): 11.5%
  - inlined `D3::operator-` (shaper.h:23): 6.6%
- **The dedup loop, line 929:** 3.2%.

A smooth tube puts many small facets, with many corners, in each 2-unit bucket. So each edge tests hundreds of
corners, and nearly all fail the `t` or distance test.

## Pictures

- **f_groove_close (tail):**
  - The two bright squares are still there, in the same places as in rep1, near the middle of the groove.
  - A third, lighter grey patch is up and to the right of them.
  - The groove reads nearly black and glossy where rep1 showed dark blue-grey with texture.
  - The rim is scalloped (a row of ball-sized bumps along the edge).
- **e_ball_close (tail):** the two ball holes are very dark, with lighter square patches inside (blocky light) and a
  vertical seam line in each.
- **c_carve2:**
  - Same layout as rep1, but the line groove is much darker (almost black, where rep1 is dark grey).
  - The upper rim at the right end is ragged and stair-stepped.
  - Lighting in that chunk was not settled when the shot was taken.
- **d_well_inside:** same view as rep1, very different picture.
  - rep1: a near-black well wall with one lit square patch.
  - rep2: bright grey stone close up, with thin light seam lines along the curved wall, blocky light patches, and
    deep blue shadow on the right.
  - The lone lit square is gone.
  - The ball break here now removes 533 blocks (was 565), so the well's shape may have changed too.
- **q4_bowl (phone):** the bowl is not in the frame. The new view (12 21 -28, 10 -65, 18) shows about 70% grass. The
  stone block appears only along the top third, and no dent is visible.
- **f_bowls (rep_pc): fixed.**
  - Two round, smooth bowls in the block's top, where rep1 showed only specks.
  - The left bowl is lit and the right one is half in shadow.
  - From this angle they look about 2-3 blocks deep; the exact depth can't be measured from the picture.
- **p_wheel (rep_phone): the words fit.**
  - "+ Mirror", "+ Array" and "+ Radial" fit inside their buttons, in a smaller font than the rest of the panel.
  - "Break: Cells" fits its box, also smaller than "Carve".
  - New: the Repeats panel's right edge covers the left column of the touch rotate pad.
