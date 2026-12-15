# sel4: the phone copy bar on 7abe524

The worktree was `S4` at 7abe524. This was a Release build; the phone run used
`--gles --size 2400x1080 --density 3`.

| Step | Result | Time |
|---|---|---|
| build | exit 0, 0 warnings | 202 s |
| unit group select | **564 passed, 0 failed**, exit 0 | 0.5 s |
| select_phone (sel3's tour) | **EXIT 0**, no FAILED line | 196 s |

## p_float: the row of eight under the floating copy

The 2× crop is `p_float_bar_2x.png`.

- Widths are outer border to outer border, in px. Borders are 2 px.
- "Clear" is the room from the border's inner edge to the nearest bright text pixel.
- All the buttons span y 907-983. Each two-line label is 10 px from the top and 15 px from the bottom.

| Button | Width | × How | Glyph height | Text x-extent | Clear left / right |
|---|---|---|---|---|---|
| How / Exact | 145 (600-744) | 1.00 | 21 / 21 | 618-725 | 16 / 17 |
| Overwrite / All | 217 (751-967) | **1.50** | **21 / 21** | 764-952 | 11 / 13 |
| − | 101 (974-1074) | 0.70 | (a dash, 3 px thick) | 1015-1032 | centred |
| 1 copy (no border; dark panel) | 174 (1081-1254) | 1.20 | 21 (24 with p, y) | 1109-1225 | 28 / 29 |
| + | 101 (1261-1361) | 0.70 | 15 | 1302-1319 | centred |
| Turn / 15° | 145 (1368-1512) | 1.00 | 21 / 21 | 1397-1483 | 27 / 27 |
| Stamp | 137 (1519-1655) | 0.94 | 21 (24 with p) | 1533-1640 | 12 / 14 |
| Done | 137 (1662-1798) | 0.94 | 21 | 1689-1772 | 25 / 24 |

- "Overwrite / All" is now on two lines at full size (21 px), the same as "How / Exact" and
  "Turn / 15°". In sel3 it was one line at 14 px.
- **No text touches or crosses its box edge.** The tightest is "Overwrite" at 11 px from the left border.
- The copies label stays at full size. "1 copy" fits, so its new shrink-to-fit was not needed here.
