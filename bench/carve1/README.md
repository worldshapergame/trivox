# CHECK-RESULT carve1 (b2c2e9a)

4-core cloud container, GCC 13.3 Release, Mesa 25.2.8 llvmpipe (LLVM 20), GL 4.5 path, default window 1280x720
(under Xvfb 1920x1080).

1. Build: trivox and trivox_tests built in 178 s with no warnings.
2. `TRIVOX_TEST_ONLY=carve`: 881 passed, 0 failed, 25.7 s (logs/unit_carve.log).
3. Full suite in one job (97.1 s, under 10 min, so not split): 4068 passed, 0 failed (logs/unit_full.log).
4. Tour (carve_pc.txt as sent): exit 0, all 10 pictures in shots/carve_pc/, 238.7 s in all. There were no
   FAILED/error lines and no "build:" lines in the log (logs/tour_carve_pc.log, with times in seconds).
   Both waitworlds ran to their limits (120 s and 60 s): "world still busy at the wait's limit: distant terrain:
   1 jobs, 1365 queued" (256 km view distance, 1612 columns).

## Shape commit times (from the log times; whole frames, about 0.1-0.3 s each here)

| commit | result | ms |
|---|---|---|
| smooth ball place | Ball: 565 blocks | 940 |
| dome (ball cut 0.5) place | Ball: 533 blocks | 3260 |
| cylinder (prism equal) place | Prism: 693 blocks | 530 |
| cone (prism top 0) place | Prism: 301 blocks | 530 |
| disc (circle smooth) place | Circle: 77 blocks | 120 |
| stepped ball place | Ball: 389 blocks | 70 |
| smooth ball break | Ball: broke 565 blocks | 1350 |
| smooth prism break | Prism: broke 45 blocks | 50 |
| stepped ball break | Ball: broke 389 blocks | 90 |
| carve sphere 48 #1 / #2 | Carved 34 / 35 blocks | 90 / 30 |
| carve cylinder 32 turned #1 / #2 | Carved 9 / 9 blocks | 0 / 0 |
| carve slab turned 30 #1 / #2 | Carved 3 / 3 blocks | 10 / 0 |
| line carve (sphere 32) | Line: carved 101 blocks | 330 |
