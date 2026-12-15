# sel2: selection, wheel and powers check on 09dbb67

The worktree was `S2` at 09dbb67. This was a Release build with `TOUR_TIMEOUT=600`.
PC runs used `--size 1280x720`; phone runs used `--gles --size 2400x1080 --density 3`.

| Step | Result | Time |
|---|---|---|
| build | exit 0, 0 warnings | 205 s |
| select_pc (PC) | EXIT 0, 8 shots | 209 s |
| rep_phone (phone) | EXIT 0, 3 shots | 189 s |
| pow_phone (phone) | EXIT 0, 5 shots | 202 s |
| pow_pc (PC) | EXIT 0, 6 shots | 198 s |

None of the four logs has a FAILED line.

## select_pc

- **Four-copy waitfor (line 57, long form):** passed at once. The stamp line reads
  `Stamped: 220 cells (4 copies), 30 pieces merged`.
- **d_twist (`view 26 13 -32 0 -50 44`):** four plank huts with marble caps stand in
  the diagonal row, all in frame with space around them (crop: `crops/d_twist_row_2x.png`).
  - The farthest hut (x 40) is square to the grid.
  - Each nearer hut is turned a bit more: slightly, then about 45° (a diamond), then past
    45° (its faces mirror the second hut's).
  - This fits steps of about 22.5°. That angle is an estimate from the picture, not a measurement.
  - The turned float at 24 13 -30 was dropped without stamping, so nothing overlaps the row.
- **g_wheel (PC Alt wheel):** every label is the same size and none is cut off.
  - "How: Exact" and "Overwrite: All" each fit on one line.
  - "−", "1 copy" and "+" are greyed out, as expected with nothing floating.
  - Small blemish: the screen-centre crosshair shows through the panel, just right of
    "Extrude" (crops: `crops/g_wheel_left_2x.png`, `crops/g_wheel_right_2x.png`).

## rep_phone: p_wheel

Text heights are glyph heights in pixels at 2400x1080; the font steps by whole sizes, 7 / 14 / 21 px.

| Label | rep3 (6b5e450) | sel2 (09dbb67) |
|---|---|---|
| "Radial 5 about Y" | 21 px, touching both box edges | 14 px, about 55 px clear each side, 13-18 px above and below |
| "+ Mirror" | 14 px, nearly filling its button | **7 px: half size** |
| "+ Array", "+ Radial" | 14-16 px | 14-16 px (unchanged) |
| "Slices 5", "Repeats: on (5)" | 21 px | 21 px |

- "Radial 5 about Y" now has clear space around it. It is one font size smaller than its
  neighbours but still readable (`crops/p_wheel_radial_2x.png`).
- **Regression:** "+ Mirror" fell to the smallest font size (`crops/p_wheel_addrow_2x.png`).
  The same happens in the phone Powers panel (pow_phone c_powers_survival). On PC,
  "+ Mirror" is normal size (7 px, like every PC label).

## pow_phone

- **Fast place:** the holddrag plus `waitfingers 30` took 4.3 s, and the "n >= 3" waitfor
  passed. a_fast_row shows a row of **3 plank blocks**, one deep and one high. I counted
  one board joint per board row per block, about 400 px apart.
- **Fast break:** the holddrag plus `waitfingers 30` took 3.8 s, and the "n <= 1" waitfor passed.
- **c_powers_survival** (crop: `crops/c_powers_survival_phone_panel_2x.png`):
  - The six power labels (Air, Replace, Fast, Static, Far reach, No clip) are all one size,
    14 px. Far reach and No clip are greyed out.
  - "Powers: Air, Replace" is also 14 px.
  - The survival note ("Survival: 15 away, 32 a side, / 1024 blocks, 8 copies at most")
    has two lines about 6 px apart, inside the panel. It uses the smallest font (7 px, dim grey).
  - The note sits in the middle of an empty band: about 65 px above it and 58 px below.
  - "+ Mirror" is 7 px here too.
- **b_over_wall:** shows "Wall out of reach: 15 voxels at most". The "+ Point" button text
  is 14 px and fits (`crops/b_over_wall_buttons_2x.png`).
- **e_world_tab:** shows "Survival building: ON".

## pow_pc

- Every waitfor passed:
  - Air place: `tapray` placed the block at 9 out.
  - Replace swapped the floor block.
  - Fast: `fastsweep` placed 4, then `fastsweep` broke 5.
  - Survival refused the far line point ("out of reach: 15 voxels at most") and refused
    12 copies ("8 copies at most").
- **c_powers_survival** (crop: `crops/c_powers_survival_pc_panel_2x.png`):
  - All six power labels are one size (7 px, 8 with a descender), the same as every other PC label.
  - The survival note's two lines sit close together (about 6 px apart) inside the panel,
    above "Let go of Alt over a shape to pick it".
- **d_powers_creative:** Far reach and No clip are enabled, and the survival note is gone.
- **f_world_tab:** shows "Survival building: OFF" (creative).

## Files

| Folder | Contents |
|---|---|
| `shots/` | d_twist, g_wheel, p_wheel, and all pow_phone_* / pow_pc_* shots |
| `crops/` | 2× nearest-neighbour crops |
| `logs/` | all four tour logs, times.txt |
| `tours/` | the four tour files as run |
