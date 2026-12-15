# CHECK-RESULT carve3 (23a4754)

4-core cloud container, GCC 13.3 Release, Mesa 25.2.8 llvmpipe (LLVM 20).

1. Build: 202 s, no warnings, no errors.
2. Unit tests (logs/unit_carve.log, logs/unit_full.log):
   - carve: 902 passed, 0 failed (31.7 s).
   - full: 4120 passed, 0 failed (102.9 s). The docs checks pass, so commands.md needs no regenerating.
   - carve: lines: dome 190.82 of 190.85; smooth ball r4.5 381.64 of 381.70; hollow ball 202.09 of 202.11;
     cylinder 226.17 of 226.19; cone 75.39 of 75.40; tilted disc 55.22 of 55.23;
     stone less a ball block 1978.0 (exact 1951.3).
3. Tour carve_pc (GL, 1280x720): exit 0, 17 PNGs, 295.2 s. Both waitworlds still ran to their limits.
4. Tour carve_phone (--gles --size 2400x1080 --density 3): exit 0, 4 PNGs, 161.2 s. The line carve is built
   this time ("build: built: Line: carved 54 blocks").

## Commit times (ms; frame-bound, about 0.1-0.3 s a frame)

| commit | carve3 result | carve3 ms | carve2 ms |
|---|---|---|---|
| smooth ball place | Ball: 565 blocks | 660 | 630 |
| dome place | Ball: 289 blocks | 520 | 640 |
| cylinder place | Prism: 693 blocks | 350 | 300 |
| cone place | Prism: 301 blocks | 250 | 220 |
| disc place | Circle: 77 blocks | 40 | 90 |
| stepped ball place | Ball: 389 blocks | 50 | 50 |
| smooth ball break | Ball: broke 565 blocks | **2310** | 1000 |
| smooth prism break | Prism: broke 315 blocks | 360 | 220 |
| stepped ball break | Ball: broke 389 blocks | 80 | 100 |
| carve sphere48 x2 | Carved 18 / 18 blocks (carve2: 34 / 35) | 160 / 0 | 80 / 40 |
| carve cylinder32 turned x2 | Carved 9 / 9 blocks | 10 / 0 | 0 / 0 |
| carve slab turned x2 | Carved 3 / 3 blocks | 0 / 0 | 0 / 0 |
| line carve (sphere32) | Line: carved 96 blocks (carve2: 109) | **16730** | 2600 |
| phone: carve sphere32 x2 | Carved 12 / 12 blocks (carve2: 14 / 14) | 70 / 0 | 30 / 10 |
| phone: build (line carve) | Line: carved 54 blocks (carve2: build: nothing) | **8410** | - |
| phone: build (ball break) | Ball: broke 64 blocks | **1640** | 220 |

The line carve is one blocking step: the log goes from 133.61 (second point) straight to 150.34 (commit) with
nothing in between. It got slower, not faster: 16.7 s for 96 blocks against 2.6 s for 109 blocks in carve2.

## Pictures

- a_*: placed ball, dome (now a true half ball), cylinder, cone, disc and stepped ball all look right. Their
  shadows on the grass have a sawtooth edge (a_ball, a_dome).
- b_holes: round, smooth prism well. One thin bright vertical streak on its right inside wall. Over the smooth
  ball break, the top shows only a small black jagged speck (the cavity is under the surface).
- d_hole_close1/2: the carve2 spray of dark hairlines round that speck is gone. What's left is a compact torn
  patch about one block wide, made of black and white fragments.
- d_well_inside (inside the broken ball): dashed bright dots along the mesh seams (rings round the cavity), and
  one bright square face with a dark frame next to the selection box.
- d_prism_close: round, smooth well with a flat floor. A few bright speckles along the seams on the shaded right
  wall.
- e_cyl_close: the cylinder carves are now round holes (they were square in carve2). Thin bright crescent on the
  rim.
- e_ball_close / c_carve1: the ball dents are round and smooth in shape. The lighting inside is blocky: the top
  half is black and the middle has a bright square.
- f_groove_close / c_carve2: one continuous groove with round ends. The top edge is still a little lumpy
  (scallops), and the lighting changes block by block along it.
- Phone q3_carved: groove built and continuous. Its lower-left half is lighter, and you can see a row of ball
  rims (scallops).
- Phone q4_bowl: "Ball: broke 64 blocks", but the view shows only a small black speck on the top face, so no
  bowl is visible.
