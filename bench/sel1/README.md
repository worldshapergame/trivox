# CHECK-RESULT sel1 (ccb3236)

Machine: cloud container, 4 cores (Xeon), Mesa 25.2.8 llvmpipe, GCC 13.3, Release build.

| step | result |
|------|--------|
| build | 189 s, 0 compiler warnings |
| TRIVOX_TEST_ONLY=select | 556 passed, 0 failed |
| TRIVOX_TEST_ONLY=shaper | 614 passed, 0 failed |
| TRIVOX_TEST_ONLY=carve | 920 passed, 0 failed |
| TRIVOX_TEST_ONLY=docs | 559 passed, 0 failed |
| full suite | 4177 passed, 0 failed (97 s) |
| tour select_pc (GL) | EXIT 1, 8/8 PNGs, 372 s |
| tour select_phone (GLES 2400x1080 density 3) | EXIT 1, 3/3 PNGs, 239 s |

**Why both tours exit 1:** only their `waitlit 45` lines failed (4 on PC, 1 on the phone), each after the full
45 s with 2-6 chunks "in view not settled". Every waitfor passed (9 on PC, 4 on the phone), and every select,
selact, float, copies and stamp line answered. The tours have no `slide` line.

All the lines are in test_lines_pc.txt and test_lines_phone.txt.

## Stamp results

**PC:**
- First paste stamped at 11 13 -19: "Stamped: 28 cells".
- Second stamp of the same float at 20 13 -19: "Stamped: 68 cells, 3 pieces merged".
- Stack: "Stamped: 84 cells (3 copies)".
- Move: "Moved: 56 cells".
- copies 4: "Stamped: 220 cells (4 copies), 30 pieces merged".
- stamphow carve: "Carved 28 blocks".
- fill: "Filled 27 blocks".
- extrude: "Extruded 2 blocks".
- mirror: "Mirrored (68 cells)".

**Phone:**
- duplicate: "Stamped: 28 cells".
- paste, stamped exact then stepped: 28 cells each.
- erase: "Erased 28 blocks".

The cell counts are bigger than the block counts once pieces merge (68 for a 28-block copy; 220 for 4 copies =
112 blocks). That may be expected; I'm noting it in case it isn't.

## Pictures

- **c_float:**
  - The floating copy is a see-through ghost over the original, in a solid double-line box labelled
    "5 × 4 × 5  28 blocks".
  - A hint line runs across the middle of the screen, over the blocks: "Left: follow again  Left held on it: drag
    Right or Enter: stamp  Wheel: slide (Shift: its length)  Ctrl+wheel: copies  Esc: done". It fits the width.
  - Bottom label: "Select Exact overwrite All".
- **c_float_carve:** the same, but the box is dashed and the ghost is darker (smoked). Bottom label: "Select Carve".
- **f_select:**
  - Selection box labelled "3×4×3 = 36 blocks". This label style differs from the float's "5 × 4 × 5  28 blocks".
  - The hint bar "Ctrl+C copy  Ctrl+X cut  Ctrl+V paste  Ctrl+D duplicate  Del: erase  Alt: more  Esc: drop" sits
    across the selected block.
  - Nothing is cut off.
- **g_wheel:**
  - Left panel:
    - Row 1: Copy, Cut, Paste, Duplicate, Move, Stack, Smear.
    - Row 2: Erase, Fill, Replace, Mirror, Extrude, Clear.
    - Row 3: How: Exact, Overwrite: All, then "−", "1 copy" and "+" dimmed.
  - Right panel: Undo/Redo, + Mirror/+ Array/+ Radial, "Random blocks: off" and "Let go of Alt over a shape to
    pick it".
  - All text fits.
  - The selection box's white lines show through the see-through buttons (across Move, Stack and Extrude).
  - The "Select" title at the top sits over the plank block above.
- **p_select:**
  - The action bar (two rows: Copy..Smear, Erase..Clear) fits above the hotbar.
  - "Duplicate" and "Extrude" are in a smaller font.
  - "Replace" and "Mirror" fill their buttons edge to edge.
  - The ◀ ▶ slide handles show on the selection.
  - **Cut off:** the mode button's label "Select" runs past its button's right edge (text to about x 2390; the
    button ends at about 2362). rep2's "Place" and "Break" mode buttons do the same.
- **p_float:**
  - The ghost copy is in a double-line box labelled "5 x 4 x 5  28 blocks".
  - Bottom bar: How: Exact, Overwrite: All, −, 1 copy, +, Stamp, Done. "Overwrite: All" is in a much smaller font
    than the rest.
  - ✕ / ✓ buttons and the rotate pad are on the right.
  - The source selection's box shows large and close on the left.
  - No overlaps.
- **p_wheel:**
  - Same grid as g_wheel. "Duplicate", "Overwrite: All" and "+ Mirror/+ Array/+ Radial" are in a smaller font.
  - Right panel: Undo/Redo/Close, + Mirror/+ Array/+ Radial, "Random blocks: off".
  - All text fits.
  - The right panel's right edge (about x 2375) sits slightly past the "Select" mode button below it (about 2362).
