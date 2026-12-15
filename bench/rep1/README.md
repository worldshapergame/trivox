# CHECK-RESULT rep1 (071672a: 02a1bdf Repeats + 071672a carve speed fix, on 23a4754)

4-core cloud container, GCC 13.3 Release, Mesa 25.2.8 llvmpipe (LLVM 20). Each job ran on its own, one at a time.

1. Build: 264 s (a gdb run of carveprof overlapped it, so the time is high). No compiler warnings or errors; the
   4 "XML failed validation" lines come from SDL3's wayland-scanner.
2. Unit tests: all pass.
   - `TRIVOX_TEST_ONLY=build`: there's no "build" group (the groups are arch, arches, big, buildundo, carve,
     climb, colours, columns, commands, complete, docs, framed, mouldings, parse, shaper, strokes, truder,
     worldgen), so it ran the full suite: 4151 passed, 0 failed (84 s). testShaper is in the **shaper** group:
     614 passed, 0 failed (0.6 s).
   - carve: 920 passed, 0 failed (18.9 s; carve3 had 902). carve: lines are the same as carve3: dome 190.82 of
     190.85, ..., stone less a ball block 1978.0 (exact 1951.3).
   - full: 4151 passed, 0 failed (84.4 s). The docs checks pass (634 command lines, 38 pictures), so commands.md
     needs no regenerating.
3. Tours: carve_pc exit 0, 17 PNGs, 263 s. carve_phone exit 0, 4 PNGs, 151 s. rep_pc exit 0, 11 PNGs, 218 s.
   rep_phone exit 0, 3 PNGs, 189 s. No error lines apart from the usual XDG/ALSA/UDP startup noise.

## Carve timings (ms) next to carve3 and carve2

| commit | rep1 result | rep1 | carve3 | carve2 |
|---|---|---|---|---|
| **line carve (sphere32)** | Line: carved 96 blocks | **4690** | 16730 | 2600 (109 blocks) |
| smooth ball break | Ball: broke 565 blocks | 2160 | 2310 | 1000 |
| prism break | Prism: broke 315 blocks | 260 | 360 | 220 |
| stepped ball break | Ball: broke 389 blocks | 80 | 80 | 100 |
| smooth ball place | Ball: 565 blocks | 710 | 660 | 630 |
| dome place | Ball: 289 blocks | 580 | 520 | 640 |
| cylinder place | Prism: 693 blocks | 340 | 350 | 300 |
| cone place | Prism: 301 blocks | 250 | 250 | 220 |
| disc place | Circle: 77 blocks | 50 | 40 | 90 |
| stepped ball place | Ball: 389 blocks | 50 | 50 | 50 |
| carve sphere48 x2 | Carved 18 / 18 | 120 / 0 | 160 / 0 | 80 / 40 |
| carve cylinder32 x2 | Carved 9 / 9 | 0 / 0 | 10 / 0 | 0 / 0 |
| carve slab x2 | Carved 3 / 3 | 10 / 0 | 0 / 0 | 0 / 0 |
| **phone: build (line carve)** | Line: carved 54 blocks | **2100** | 8410 | (not built) |
| **phone: build (ball break)** | Ball: broke **32** blocks (carve3: 64) | **140** | 1640 | 220 |
| phone: carve sphere32 x2 | Carved 12 / 12 | 70 / 0 | 70 / 0 | 30 / 10 |

The line carve is 3.6x faster than carve3, but at 4.7 s it's still 1.8x carve2's 2.6 s, so it misses the target
("near 2600 ms or below"). On the phone path the line build went from 8.4 s to 2.1 s.

## Repeats timings and log lines (logs/tour_rep_pc.log, tour_rep_phone.log)

rep_pc: every repeat/tapray/breakray/point line answered in the same frame (0-20 ms), except these:
mirrored carve "Carved 24 blocks" 130 ms; arrayed smooth ball "Ball: 234 blocks" 190 ms; arrayed smooth ball break
"Ball: broke 200 blocks" 680 ms.

```
repeat mirror 6 13 -20 x z -> 1 repeats, 4 copies; 4 taps placed (hit 2 13/14/15 -17, 3 13 -17); Line: 16 blocks; breakray: broke
repeat array 18 13 -14 5 3 0 0 -> 1 repeats, 5 copies; 2 taps placed (hit 18 13 -14, 18 14 -14)
repeat array 22 13 -26 10 0 1 0 turn 15 -> 10 copies; Line: 50 blocks (20 ms)
repeat radial 40 13 -20 6 y -> 6 copies; Line: 30 blocks; tap placed (hit 43 14 -20)
repeat path 9 follow 52 13 -12 60 13 -18 54 13 -28 -> 9 copies; Line: 27 blocks (20 ms)
random any 0 1 2 3 -> Floor: 100 blocks (10 ms); random turn 1 2 -> Line: 10 blocks
repeat mirror 27 13 -45 x -> 2 copies; carve: Carved 24 blocks (130 ms)
repeat array 40 13 -40 2 10 0 0 -> Ball: 234 blocks (190 ms)
repeat array 41 17 -57 2 10 0 0 -> Ball: broke 200 blocks (680 ms)
repeat mirror 6 13 -20 x z + repeat radial 40 13 -20 6 y -> 2 repeats, 24 copies (for the guides)
```
rep_phone: mirror (4 copies), 2 taps placed, "build: built: Line: 16 blocks" 0 ms; radial 5 about y,
"build: built: Line: 20 blocks" 0 ms.

## Pictures

Repeats (PC):
- a_mirror: four plank pillar groups, mirrored across x and z, each with a block beside it; every pillar ends 2
  high after the mirrored break. Four lines, and both mirror planes drawn as grids. OK.
- b_array: five marble pillars, 2 high, 3 apart along x. OK. b_twist: a stack of 10 plank beams twisting up, each
  turned further. OK (the top is above the frame).
- c_radial: six plaster spokes round the centre, each with a tap block on it; the axis line, spokes and ring are
  drawn. OK.
- d_path: nine 3-block plank lines along the curve, turning with it. OK.
- e_random: a 10x10 floor mixing stone, planks, marble and plaster, and a line alternating planks and marble. OK.
- f_carve: two round dents, mirrored. OK. f_balls: two smooth marble balls 10 apart. OK (faint square shading
  patches on the balls).
- **f_bowls: no bowls.** The top of the slab shows only two small black jagged specks, 10 apart. "Ball: broke 200
  blocks" happened, but the cavities are under the surface, the same as the carve_pc smooth ball break.
- g_guides: mirror grids, radial spokes and ring. OK. g_wheel: the wheel, with the Repeats panel on its right:
  Undo/Redo, "Repeats: on (24)", "Mirror XZ", "Radial 6 about Y", Slices, Y/X/Z, Middle/Edge, Here/2 points,
  +Mirror/+Array/+Radial, "Random blocks: off". It fits.

Repeats (phone):
- p_mirror: four pillars of 2, each with its line, mirrored. OK. The radial guides of the next repeat show at the
  top right (the mirror was cleared before the shot, so no mirror grids).
- p_radial: five marble spokes with ring, spokes and axis guides. OK.
- p_wheel: the Repeats panel fits on the phone screen, beside the touch pad and not over it. Two text overflows:
  the "+ Mirror / + Array / + Radial" labels run into each other, with "+ Radial" reaching the panel's right edge;
  and in the left Single panel, "Break: Cells" spills past its button on the left and under "Carve".

Carve:
- **f_groove_close and c_carve1/c_carve2: two new small bright square spots inside the groove** (not there in
  carve3). The top edge is still slightly scalloped.
- d_hole_close1/2: the same torn black and white patch as carve3 (pixel-identical).
- d_well_inside: the same; dashed bright seam dots in rings, and the one bright square face.
- d_prism_close: the same round smooth well; a few bright seam speckles on the shaded wall.
- e_ball_close / e_cyl_close: the dents are round. Their insides are darker than in carve3: the lower part is
  now black too, with the bright middle square still there.
- b_holes: the same as carve3 (round well, the cross-shaped stepped hole, and the small speck over the smooth
  ball break).
- Phone q4_bowl: the new view is very close. A round concave bowl shape is at the top left, but cut off by the
  frame edge. q3_carved: the groove is built and continuous, with ball-rim scallops on its lower-left half.

## Files

tours/ (the four tours as run), logs/ (unit logs, tour logs, commit_times_*.txt, times.txt, build_warnings.txt),
shots/<tour>/.
