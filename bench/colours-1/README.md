# BENCH-RESULT colours-1

Phone bench A/B for the colour stage: does nothing-coloured cost the phone anything?

- A = 944fdc3 (before colours), B = 8a5ec40 (= 11644fd's code)
- `SCALES="1" DIST=4 LODDETAIL=1 REFLECT=1 LODCARDS=0 tests/bench/phone.sh BIN WORKDIR 2400x1080`,
  `LIBGL_ALWAYS_SOFTWARE=1`, Xvfb :98 2560x1440x24, order A1 B1 A2 B2, one fresh work dir per run
- Machine: cloud container, 4 cores (Intel Xeon @ 2.10GHz, 1 thread per core), 15 GB, Ubuntu 24.04,
  Mesa 25.2.8 llvmpipe (LLVM 20), GCC 13.3 Release builds. Nothing else running during timing.

Frame avg / p95 (ms). `*` = the CPU light tracer was still working during the timed frames (texel evals > 0).

| view | A1 | B1 | A2 | B2 | B1/A1 | B2/A2 | B/A pooled | A2/A1 (noise) |
|------|----|----|----|----|-------|-------|------------|---------------|
| wide | 237.8/251.7 | 261.4/278.4* | 281.7/305.9* | 280.8/313.1 | +9.9% | -0.3% | +4.4% | +18.5% |
| down | 99.2/104.3 | 110.4/123.1 | 113.2/130.4* | 118.8/145.4* | +11.3% | +4.9% | +7.9% | +14.1% |
| flat | 271.0/305.9 | 302.4/364.4 | 311.3/350.6 | 291.4/325.9* | +11.6% | -6.4% | +2.0% | +14.8% |
| lake | 338.1/358.0 | 347.2/377.5 | 361.3/417.5 | 375.5/397.1 | +2.7% | +3.9% | +3.3% | +6.9% |

Minutes per run: A1 4.8, B1 5.4, A2 5.4, B2 5.4.

Lake is the only view clean in all four runs. It climbs steadily, run after run: 338, 347, 361, 376. Allowing
for that drift (about 13 ms per run), the B-minus-A difference is about -0.3%. Every B/A difference is
smaller than the A1-to-A2 change in the same view.

Verdict: no cost from colours shows above noise. But this run's noise is 7-15%, not "a few percent", so it
cannot resolve a 2-3% change.

The `result_*.txt` files are the script's output for each run.
