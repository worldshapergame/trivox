# CHECK-RESULT carve2 (9ec272d)

4-core cloud container, GCC 13.3 Release, Mesa 25.2.8 llvmpipe (LLVM 20).

1. Build: 185 s, no warnings, no errors.
2. Unit tests (logs/unit_carve.log, logs/unit_full.log):
   - carve: 880 passed, 1 failed (18.4 s). tests/carve_tests.h:474 `near(v, want)`, "carve: dome: 190.82 of 381.70".
     The code now makes a true half ball (2/3 pi 4.5^3 = 190.85), but the check still wants the old bullet dome
     (2/3 pi 4.5*9*4.5).
   - full: 4095 passed, 4 failed (83.3 s): the dome check above; tests.cpp:8084 (lua: "test_jobs:2: carve with blocks 9",
     where the check wants J.cw.blocks == 1); tests.cpp:8971 `made == doc` and 8993 `missing == 0` (10x "not in the docs:
     whole blocks").
3. Docs: `./trivox_tests --docs ../data/docs/commands.md` from build/ wrote it (288 lines added, 30 removed): commands.md here.
   After a rebuild with it, `TRIVOX_TEST_ONLY=docs` gives 559 passed, 0 failed, so both docs failures go away
   (logs/unit_docs_after_regen.log).
4. Tour carve_pc (GL, 1280x720): exit 0, 15 PNGs, 234.9 s. Both waitworlds still ran to their limits even with lodkm 4.
5. Tour carve_phone (--gles --size 2400x1080 --density 3): exit 0, 4 PNGs, 144.9 s. The first `build` answered
   "build: nothing": the line carve's 2 pending points were not built (q3 looks the same as q1).

## Commit times (ms; frame-bound, about 0.1-0.3 s a frame)

| commit | result | ms |
|---|---|---|
| smooth ball place | Ball: 565 blocks | 630 |
| dome place | Ball: 289 blocks | 640 |
| cylinder place | Prism: 693 blocks | 300 |
| cone place | Prism: 301 blocks | 220 |
| disc place | Circle: 77 blocks | 90 |
| stepped ball place | Ball: 389 blocks | 50 |
| smooth ball break | Ball: broke 565 blocks | 1000 |
| smooth prism break | Prism: broke 315 blocks | 220 |
| stepped ball break | Ball: broke 389 blocks | 100 |
| carve sphere48 x2 | Carved 34 / 35 blocks | 80 / 40 |
| carve cylinder32 turned x2 | Carved 9 / 9 blocks | 0 / 0 |
| carve slab turned x2 | Carved 3 / 3 blocks | 0 / 0 |
| line carve (sphere32) | Line: carved 109 blocks | 2600 |
| phone: carve sphere32 x2 | Carved 14 / 14 blocks | 30 / 10 |
| phone: build (line carve) | build: nothing | 0 |
| phone: build (ball break) | Ball: broke 64 blocks | 220 |
