# paste1: paste turned / sized / carved (c56939e, worktree PW1, Release build from pow1)

## Unit tests

| Group | Result |
|---|---|
| shaper | 620 passed, 0 failed |
| select | 564 passed, 0 failed |
| commands | exit 1: 1122 passed, 3 failed (tests.cpp 7321, 7341, 8157) |
| docs | 561 passed, 0 failed |

diag1 explains the 3 commands fails: the stairs block was already in the box, and the turned stamp has new state ids. Local fixed them in dba2a8a and 0498913.

## Tours (PC, `--size 1280x720`)

- **paste_pc**: EXIT 0, 5/5 shots, 130 s. The shots are not usable: the tour gave `tp` in voxels, but `tp` takes metres. The camera was far off, and the 2-3 frame waits left chunks unloaded.
- **paste_pc_fixed**: EXIT 0, 7/7 shots, 291 s. `tp` is ÷3, `fly on`, and each view gets `waitworld 30` + `sleep 3`. Every `waitworld` ran to its limit because distant terrain was still busy, but the near chunks had settled (80-99 chunks).

The game log has no Pasted/Carved lines. The answers appear only in the on-screen chat (z_chat shots):

```
Selected 5 × 2 × 1 = 10 blocks (from 0 13 -20 to 4 14 -20)
Copied 3 blocks (5 × 2 × 1): paste puts them where you look
Pasted 36 blocks at 2 14 -20 (turned 30, 12 steps) (85 blocks changed)
Pasted 18 blocks at 22 13 -30 (turned 90, 6 copies) (59 blocks changed)
Pasted 3 blocks at 10 13 -46 (turned 30) (12 blocks changed)
Pasted 3 blocks at 22 13 -46 (sized 2) (24 blocks changed)
Filled 363 blocks with stone
Carved 7 blocks out with the copy at 37 15 -45 (turned 30)
```

### What the fixed shots show

- **a_overview**: the whole platform. Visible: the spiral at the left, the row of 6 in the middle, the single turned-30 copy and the sized-2 copy at the top, and the stone box with its carved slot at the top right.
- **b_spiral**: plank + marble steps that twist and rise. The top runs off the frame, so the steps cannot all be counted from this shot.
- **c_row**: misses most of the row. Only 2 of the 6 are in frame (bottom right); the frame mostly shows the turned-30 and sized-2 copies and the box. In a_overview the 6 can be seen, each turned a little more than the one before.
- **d_turned_sized**: the turned-30 copy (planks + marble, visibly turned) on the left. The sized-2 copy is cut off at the right edge.
- **e_carved**: the box from above with a slot about 2 blocks long, turned about 30°. Only the plank layer cuts into the box; the marble would sit above its top.
- **z_chat_pastes1**: was taken before the world remeshed, so it shows only grass and the selection box. The chat is readable.
- **z_chat_pastes**: the chat with the spiral and the row behind it.
