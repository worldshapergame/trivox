# rep3: 6b5e450, worktree R3

Machine: 4-core Xeon, Mesa llvmpipe, GCC 13.3.

## Build and unit tests: PASS

| step | result |
|---|---|
| build (Release) | 211 s, 0 warnings |
| build-prof (RelWithDebInfo, frame pointers) | 223 s, 0 warnings |
| TRIVOX_TEST_ONLY=commands | 1141 passed, 0 failed |
| TRIVOX_TEST_ONLY=docs | 561 passed, 0 failed |
| TRIVOX_TEST_ONLY=carve | 923 passed, 0 failed (18 s) |

The carve printf lines below are the same as rep2's, apart from the new line and tilted disc 55.22 → 55.23:

```
carve: ball r3 out of 9^3: 194 carved (194 models), 57 gone, 478 kept; removed 113.053 of 113.097
carve: two blocks turned 30 degrees: removed 2.0000 blocks, 0 polygons between them
carve: ball r10 out of stone: 5233 cells changed (3335 gone), 1898 new models
carve: smooth ball r4.5: 381.64 of 381.70
carve: hollow ball: 202.09 of 202.11
carve: dome: 190.82 of 190.85
carve: cylinder: 226.17 of 226.19
carve: cone: 75.39 of 75.40
carve: tilted disc: 55.23 of 55.23
carve: stone less a ball block: 1978.0 (exact 1951.3)
```

## Tours (TOUR_TIMEOUT 600)

| tour | exit | PNGs | seconds |
|---|---|---|---|
| carve_pc | 1 (its one `waitlit 60` failed) | 17 of 17 | 362 |
| carve_phone | 0 | 4 of 4 | 150 |
| rep_phone | 0 | 3 of 3 | 190 |
| select_pc | 0 | 8 of 8 | 208 |
| select_phone | 0 | 3 of 3 | 189 |
| paste2 | 0 | 7 of 7 | 292 |
| prof_line (perf) | 0 | - | 129 |

carve_pc's `waitlit 60` failed with this output:

```
ERROR: [test] FAILED: waitlit 60 (3 in view not settled
  (0 0 -3) faces 4345 conv 0 stamp 1 busy 1 upload 0 sub 20/20 passes 63 cursor 205 events 0 reset -1 low 1738000 priors 0
  (1 0 -4) faces 1024 conv 0 stamp 1 busy 0 upload 1 sub 8/8 passes 113 cursor 0 events 0 reset -1 low 34896 priors 0
  (1 0 -3) faces 2078 conv 1 stamp 1 busy 0 upload 0 sub 4/32 passes 115 cursor 0 events 0 reset -1 low 752 priors 0)
```

The probes afterwards show 30 13 -86 face 4 at `sub 20 passes 63 conv 0`: the groove chunk had not converged when f_groove_close was taken.

## Timings (ms from the command to its answer; the log has 10 ms resolution)

| step | rep1 | rep2 | rep3 |
|---|---|---|---|
| line carve (96 blocks) | 4690 | 5780 / 4300 / 4780 (perf) | **3930**, 3802 under perf |
| smooth ball break (533 blocks) | 2160 (565) | 4170 / 3770 | **3840** |
| prism break (315 blocks) | 260 | 290 / 260 | **290** |
| phone line carve (54 blocks) | 2100 | 2020 | **1730** |
| phone ball break (32 blocks) | 140 | 170 | **210** |

The longer cut names (kQ = 2^24) did not slow anything down. The line carve is faster than rep2 and rep1, and the ball break is in rep2's range.

## Line-carve profile (3802 ms window; main thread 93.2% of samples)

Top 8 by self time (rep2 in brackets):

| % | symbol |
|---|---|
| 24.53 | closeCracks (42.17) |
| 9.99 | convexCuts (8.34) |
| 7.24 | Builder::make (6.39) |
| 5.08 | Lighting::computePlane lambda (2.99) |
| 4.76 | malloc (2.73) |
| 4.44 | polySolid lambda (3.60) |
| 3.04 | _int_free (2.23) |
| 2.50 | _int_malloc |

Inclusive: BuildTool::commit → pointAlong → carveStroke → carveCells = 93%.

## Pictures

- **paste2 c_row**: all 6 copies of the row are now in frame, each turned a little more than the one before. The spiral's base is at the bottom left.
- **paste2 e_carved**: one continuous slot. The thin wall across the middle is gone (`e_carved_slot_x4.png`; the same crop from paste1 is `e_carved_slot_x4_paste1.png`). A few dark pixels on the back wall appear at the same spots in both crops; they look like the stone's crack texture.
- **carve_pc f_groove_close**: the groove still has block-edged lighter and darker patches. Its chunk had not converged (see waitlit above).
- **carve_phone q4_bowl**: now in frame. It shows the ball-break bowl on top and the line carve along the side.
- **select_pc d_twist**: shows 2 plank + marble copies, one turned about 30-45° and one straight. The crosshair is on empty ground, and the 4-copy turn-90 stamp at 40 13 -40 is not obviously in frame.
- **select_pc g_wheel**: the panels have a solid dark backing. The "− / 1 copy / +" row has no fill (greyed out: nothing is floating).
- **select_phone p_select, p_float, p_wheel**: the mode button "Select ▲" fits inside its button in all three.
  - p_float's 8-button row (How: Exact, Overwrite: All, −, 1 copy, +, Turn: 15°, Stamp, Done) fits on screen. "Overwrite: All" is in a much smaller font.
- **rep_phone p_wheel**: the words fit, but "Radial 5 about Y" runs right up to its ✕.
