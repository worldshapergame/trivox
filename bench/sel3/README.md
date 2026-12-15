# sel3: full check on 9b8fb09 (before stages 3–6 go to main)

The worktree was `S3` at 9b8fb09. This was a Release build with `TOUR_TIMEOUT=600`.
Phone runs used `--gles --size 2400x1080 --density 3`; PC runs used `--size 1280x720`.

| Step | Result | Time |
|---|---|---|
| build | exit 0, 0 warnings | 186 s |
| tests/multiplayer_build.sh | exit 0, "multiplayer build tools: all checks passed" | 45 s |
| trivox_tests, full suite (no TRIVOX_TEST_ONLY) | **4234 passed, 0 failed**, exit 0 | 85 s |
| rep_phone (sel2's tour) | EXIT 0 | 195 s |
| select_phone (rep3's tour) | EXIT 0 | 196 s |
| pow_phone (sel2's tour) | EXIT 0; both Fast waitfors pass (waitfingers 3.6 s each) | 208 s |
| select_pc (sel2's tour) | EXIT 0; 4-copy waitfor passes ("220 cells (4 copies), 30 pieces merged") | 200 s |

None of the logs has a FAILED line.

**About the unit suite:** I ran it as one part.
- Every named group in tests.cpp is a subset of the run with no group set.
- 14 tests run only in that full run: GenSettings, DecoVariants, NoFloating, TreeCost,
  RetiredModels, Materials, Sim, Bodies, Blasts, ModImport, Occlusion, Transforms,
  Surfaces and WorldGrid.
- Not run: the debug and timing groups (parse, complete, lodscenes, lodtime, lodexact,
  crowns, lodtruth), which print measurements rather than pass or fail.
- `git status` was clean afterwards, apart from my own untracked `tours/`.

## Glyph heights

Heights are pixels from the top of the tallest letter to the bottom of the lowest one,
measured in the full-size shot. A descender such as p, y or "," adds 2 px.
The phone font sizes are 7, 14 and 21 px.

### rep_phone p_wheel

Crops: `crops/p_wheel_radial_2x.png`, `crops/p_wheel_addrow_2x.png`.

| Label | sel2 (09dbb67) | sel3 (9b8fb09) | Room inside the button, sel3 |
|---|---|---|---|
| "+ Mirror" | 7 | **14** | 7 px left, 8 px right |
| "+ Array" | 16 | 16 | 13 px left, 11 px right |
| "+ Radial" | 14 | 14 | 9 px left, 8 px right |
| "Radial 5 about Y" | 14 | **21** (same as "Slices 5") | 8-9 px each side; the ✕ is square |

### select_phone p_float (the bar under the floating copy)

Crop: `crops/p_float_bar_2x.png`.

Button widths in px: How 143, **Overwrite 185** (1.29× How), − 120, + 120, Turn 142, Stamp 140, Done 141.

| Label | Height |
|---|---|
| "How" / "Exact" | 21 / 21 (two lines) |
| "Turn" / "15°" | 21 / 21 (two lines) |
| "1 copy", "Stamp", "Done" | 21 (24 with a descender) |
| **"Overwrite: All"** | **14, on ONE line**; only 4-6 px clear at each edge |

The rep3 shot had this label at 7 px.

- "Overwrite" is still a size below its neighbours.
- At 21 px, "Overwrite" alone is about 194 px wide: about 21.6 px a letter, going by
  "Exact" (108 px) and "Stamp" (108 px).
- With 9 px clear at each side it would need a button about 212 px wide, which is about
  1.5 widths of "How", not 1.3.

### pow_phone c_powers_survival (the panel)

Crop: `crops/c_powers_survival_phone_panel_2x.png`.

- Air, Replace, Fast, Static, Far reach and No clip: all **14** (Replace and No clip are
  16 with a descender). Far reach and No clip are greyed out.
- "Powers: Air, Replace": 14 (16). "Air distance 9": 14. "Random blocks: off": 21.
- "+ Mirror", "+ Array" and "+ Radial": 14, 16 and 14.
- The survival note: two lines, at **14 px** (sel2: 7 px), with a 25 px line pitch.
  - It sits 38 px below the "Air distance" row and 48 px above the panel's bottom edge.
  - The text spans x 1671-2034, about 22 px in from each side of the panel.

### select_pc g_wheel

Crops: `crops/g_wheel_left_2x.png`, `crops/g_wheel_right_2x.png`,
`crops/g_wheel_centre_sel2_4x.png`, `crops/g_wheel_centre_sel3_4x.png`.

- **No crosshair in the wheel.**
- In sel2, a faint cross (brightness about 19 on a background of 4-8) sat just right of
  "Extrude" at the screen centre (640, 360). In sel3 that spot is plain button background (5-11).
- All labels are the same size as in sel2, and none is cut off.
