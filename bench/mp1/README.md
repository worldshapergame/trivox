# CHECK-RESULT mp1 (run on c56939e)

c56939e build (the same as pow1's; its tests/multiplayer_build.sh is 4a5b130's, with the timeout inside xvfb-run).
Release, GCC 13.3, Mesa 25.2.8 llvmpipe.

| step | result |
|------|--------|
| build | 216 s, 0 warnings (pow1's build) |
| TRIVOX_TEST_ONLY=docs | PASS: 561 passed, 0 failed (pow1's run on the same build); commands.md is current |
| tests/multiplayer_build.sh | **FAIL** (exit 1, 151 s) |
| tests/multiplayer.sh | PASS: "multiplayer: all checks passed" (103 s) |

## multiplayer_build.sh: what failed

```
FAILED: the host's test run (exit 1)
FAILED: the host's checks:
ERROR: [test] FAILED: waitfor 120 game.get(30, 13, 12) ~= 0 (false)
FAILED: the host refused the visitor's far edit
```

Sections A to E pass:
- box ghost seen, then built (27 blocks);
- wall ghost seen ("ghost of player 1: look 1, 25 cells");
- carve seen;
- stamp seen;
- the visitor's /undo took back only the stamp.

F (survival) fails. The host's log at that point:

```
[test] survival on
[test] survival: on, reach 15.0
[test] say survival on
[test] waitfor 120 game.get(30, 13, 12) ~= 0
[net] survival: 2 cells from player 1 refused (out of reach: 21 voxels at most)
ERROR: [test] FAILED: waitfor 120 game.get(30, 13, 12) ~= 0 (false)
```

The visitor's log:

```
[test] tapray 30.5 18 12.5 0 -1 0: placed (hit 30 13 12 face 2)
[test] waitfor 60 game.get(30, 13, 12) ~= 0          (passes at once: its own copy)
[test] lua game.set(60, 13, 60, ...)                  (the far edit)
[test] sleep 1
[test] say far edit sent
[test] waitfor 60 game.get(60, 13, 60) == 0           (passes: the host gave the cells back)
```

### How this reads

- **One refusal, not two:** the near tap and the far edit reached the host as one C_SETS frame of 2 cells, and
  netgame.cpp refuses a frame whole. The script expects `[net] survival: 1 cells from player`, so its last check
  fails too.
  - Why one frame: the visitor's tapray, its waitfor (which passes at once on its own copy) and the `lua game.set`
    all ran before the next send.
- **The near cell was judged out of reach too.** netgame.cpp sets `a.farthest = min(cellReach(eye, cell))` over the
  frame, and the frame was still "out of reach: 21". So the nearest cell was more than 21 from where the host
  thinks player 1's eye is.
  - The visitor was moved with `tp 10 4.3334 5`, which is voxel 30 13 15 if tp is in metres, as the pow tours'
    comments say. That is about 5 voxels from the tap at 30 13 12.
  - So the host's `c.r.pos` for player 1 looks stale or wrong at that moment.
  - The log does not show which. Printing `eye` and the min reach in the refusal line would tell.
- **Possible test fix:** put a sleep (or a waitfor on a host-confirmed state) between the tap and the far edit, so
  that they go as separate frames. The position question remains either way.
