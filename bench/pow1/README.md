# CHECK-RESULT pow1 (run on c56939e)

Asked for 1f0fb88. It ran on c56939e, as agreed with local (c56939e = 1f0fb88 + docs, tests, paste, stamp and the
carve/light/wheel fixes). Machine: cloud container, 4 cores (Xeon), Mesa 25.2.8 llvmpipe, GCC 13.3, Release build.

| step | result |
|------|--------|
| build | PASS: 216 s, 0 compiler warnings in any file (so none in game, buildtool, buildselect, buildrepeat, netgame, app, shaper, commands_script, player or gamecmd) |
| TRIVOX_TEST_ONLY=shaper | PASS: 620 passed, 0 failed |
| TRIVOX_TEST_ONLY=select | PASS: 564 passed, 0 failed |
| TRIVOX_TEST_ONLY=carve | PASS: 920 passed, 0 failed |
| TRIVOX_TEST_ONLY=docs | PASS: 561 passed, 0 failed (no regeneration needed) |
| full suite | **FAIL: 4212 passed, 3 failed** (91 s) |
| tour pow_pc (GL) | EXIT 1: one waitfor (replace) failed, one waitlit timed out. 6/6 PNGs, 243 s |
| tour pow_phone (GLES 2400x1080 density 3) | EXIT 1: one check (fast row) failed, one waitlit timed out. 5/5 PNGs, 240 s |

## Full-suite failures (full_fails.txt)

```
FAIL tests/tests.cpp:7321  countIn(lo, hi, notAir) == 0      (undo after "paste at 61 y1 61 rotated 30" leaves blocks)
FAIL tests/tests.cpp:7341  countIn(lo, hi, notAir) == 0      (undo after "paste ... sized 2" leaves blocks)
FAIL tests/tests.cpp:8157  w.get(50, y1 + 25, 40) == stone && w.get(50, y1 + 25, 41) == glass && w.get(51, y1 + 25, 40) == 0   (game.stamp turned 90)
```

diag1 (queued after paste1) prints the world state around these.

## pow_pc ([test] lines in test_lines_pc.txt)

- **A, Air place:**
  - `power air on: reach 96.0, air 1 (9.0), ...`
  - `airdist: 9.0`
  - The level tap gives `placed (hit 0 0 0 face 2)` (hit nothing, placed in the air), and its waitfor passed.
  - The tap with the floor nearer gives `placed (hit 10 13 -37 face 2)`, and its waitfor passed.
- **B, Replace: FAILED.**
  - `tapray 14.5 16.5 -20.5 0 -1 0: placed (hit 14 12 -21 face 2)`, then
    `FAILED: waitfor 10 game.get(14, 12, -20) ~= game.get(15, 12, -20) and game.get(14, 13, -20) == 0 (false)`.
  - The ray at z -20.5 hits floor block z -21, but the check looks at z -20.
  - The answer also says "placed" (with face 2) while replace is on.
- **C, Fast:** `fastsweep: 4 placed`, then `fastsweep: 5 broken`. Both waitfors passed.
- **D, Survival:**
  - `survival: on, reach 15.0`.
  - Far reach on then off: reach stays 15.0.
  - The tap 20 away: `not placed (hit 0 0 0 face 2)`.
  - The line out to 46.5: `point: set, 0 points: Survival: out of reach: 15 voxels at most`. Its waitfor passed (nothing
    built).
  - The near line: `Line: 11 blocks`. Its waitfor passed.
  - copies 12 then stamp: `stamp: nothing, floating 1: Survival: 8 copies at most`. Its waitfor passed.
- **waitlit 45 FAILED** before a_over_float (4 chunks not settled).
- **Survival / toast lines:** the "Survival: ..." answers above. There are no other toast lines in the log.

## pow_phone (test_lines_phone.txt)

- **A, Fast drag: FAILED.**
  - `holddrag 0.3 0.62 0.7 0.62 0.6 30` prints no answer line.
  - The check `n >= 3` (blocks on y 13, x 18..42, z -40..-29) is false.
  - In a_fast_row nothing is on the floor. The hold ring at the finger is still filling (about three-quarters round)
    when the shot is taken.
  - The `wait 2` after holddrag took 0.34 s of wall time.
  - The break pass's `n <= 1` check passed, which says nothing since nothing was placed.
- **B, Survival wall:** `point: set, 1 points`, then `point: set, 3 points`. The pending wall's label reads "Wall  out
  of reach: 15 voxels at most" (b_over_wall).
- **waitlit 45 FAILED** before b_over_wall (5 chunks).
- Powers: `air on: reach 15.0, air 1 (9.0)`, then `replace on`. survival off: `reach 96.0`.

## Pictures

### PC

- **a_over_float:**
  - The floating copy's ghost (close up, filling the lower half) is crossed with white diagonals and faded.
  - Label: "3 × 1 × 1  12 copies  8 copies at most".
  - The float hint line runs mid-screen.
  - **Cut off:** a label at the bottom-left edge reads "= 3 blocks"; its start is off-screen.
  - A "SURVIVAL" chip is beside the hotbar.
- **b_over_line:**
  - A one-point line ghost at the crosshair, crossed and faded.
  - Label "Line  out of reach: 15 voxels at most".
  - Hint "Right: next point  X: extra point  C: clear points  Wheel: nearer, further  Esc: drop".
  - "SURVIVAL" chip.
- **c_powers_survival:**
  - Build wheel. Right panel: Undo/Redo, + Mirror/+ Array/+ Radial, Random blocks: off, "Powers: Air, Replace,
    Fast", then Air, Replace and Fast lit.
  - Static, then Far reach and No clip **dimmed**.
  - "− Air distance 9 +".
  - Under it, "Survival: 15 away, 32 a side, 1024 blocks, 8 copies". **Its end runs about 10 px past the panel's
    right edge.**
  - Chips: SURVIVAL, AIR 9, REPLACE, FAST.
- **d_powers_creative:** the same panel with Far reach enabled and No clip lit, and no survival line. Chips: AIR 9,
  REPLACE, FAST.
- **e_chips:** the chips AIR 9, REPLACE and FAST beside the hotbar. Fine.
- **f_world_tab:**
  - Paused, World tab: 09:36, Waxing gibbous, Day 1, "Time passes: OFF", "Survival building: OFF", Resume.
  - The chips still show beside the hotbar under the menu.

### Phone

- **a_fast_row:** empty floor, the hold ring at the finger (partly filled), and a "FAST" chip. No row (see A).
- **b_over_wall:**
  - A huge faded wall ghost with the crossing lines.
  - "Wall  out of reach: 15 voxels at most".
  - ✕, "+ Point" and ✓ buttons.
  - "SURVIVAL" chip.
  - **The "Place" mode button's text runs past its button's right edge**, as in sel1/rep2.
- **c_powers_survival:**
  - The right panel ends left of the rotation pad: no overlap.
  - Rows: Undo/Redo/Close; + Mirror/+ Array/+ Radial; Random blocks: off; "Powers: Air, Replace"; Air, Replace
    (smaller font) and Fast; Static, then Far reach (tiny font, dimmed) and No clip (dimmed).
  - **"− Air distance 9 +" is cramped:** the + button touches the "9".
  - The survival line under it is very small, hard to read at phone size.
  - Chips: SURVIVAL, AIR 9, REPLACE.
- **d_chips:** SURVIVAL, AIR 9 and REPLACE beside the hotbar. Fine.
- **e_world_tab:** "Time passes: OFF", **"Survival building: ON"** (green) and Resume. The chips show under the
  menu.
