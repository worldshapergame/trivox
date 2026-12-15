# CHECK-RESULT carveprof (23a4754): where the line carve and the smooth ball break spend their time

The build used RelWithDebInfo with `-fno-omit-frame-pointer` for C and C++: 174 s and no compiler warnings (the 4
"XML failed validation" lines come from SDL3's wayland-scanner). The tour (carveprof.txt) ran at 1280x720 under
`perf record -k mono -F 999 -g`, using perf 6.8 from linux-tools-6.8.0-155. This VM has no hardware PMU, so the event
is task-clock (software): one sample per ms of CPU on each thread. Frame-pointer call graphs work. The log lines are
stamped with CLOCK_MONOTONIC, so each step's window is cut out exactly with `perf report --time`
(logs/windows.txt). perf.data (62 MB) isn't committed.

## Commit times under perf (unchanged)

| step | carve3 (no perf) | under perf | window |
|---|---|---|---|
| smooth ball break (Ball: broke 565 blocks) | 2310 ms | 2458 ms | 1418.512-1420.970 |
| line carve, sphere32 (Line: carved 96 blocks) | 16730 ms | 16810 ms | 1420.970-1437.780 |

Both steps block the main thread. Line carve: 100% of the window's samples are on the main thread (16770 ms of
16810). Ball break: 82% on the main thread (2454 ms); the rest is three mesh workers that start once cells change.
The tables below cover the main thread only.

## Line carve (16.8 s)

What gdb counted (logs/gdb_counts.txt): `carveCPs` ran **364 times for 96 cells**. Every time a later sphere of
the stroke reaches a cell, the cell's whole model is rebuilt from the base with all its cuts so far:

| cuts in the rebuild | 1 | 2 | 3 | 4 | 5 |
|---|---|---|---|---|---|
| carveCPs calls | 132 | 88 | 73 | 55 | 16 |

That's 827 cut applications. `isConvex` runs once per cut on the solid as it stands, with faces min 6, median 194,
p90 2633, max 7638. It checks every face against every corner, so the cost is about faces x corners: the sum of
faces^2 is 2.06e9. `csgSubtract` (the BSP way) ran 447 times, once for each cut after a cell's first.

Inclusive time on the main thread:

| function | incl % | ms |
|---|---|---|
| carveState / carveLayer / buildCarved | 100 / 95.5 / 91.3 | 15310 in buildCarved |
| carveCPs | 75.6 | 12683 |
| **isConvex (inlined in carveCPs, carve.cpp:551-553)** | **41.8** | **~7000** |
| csgSubtract (Bsp::build 8.9, Bsp::clipTo 19.2) | 29.5 | 4953 |
| closeCracks | 14.1 | 2362 |
| Registry::intern + addMadeModel (shapes, BVH) | 8.1 | ~1360 |

Self time by source line (tables/lines_line.txt): carve.cpp:553 `if (dot(f.pn, v.p) - f.pw > kEps * 10)` 35.1%,
552 `for (const CV& v : g.v)` 6.1%, 551 0.6%; closeCracks 957/959/929 4.9/2.3/1.7%; split<CP> 110/111 2.7/3.0%;
Bsp::clip 212 2.8%.

Why `isConvex` is slow: once a cell has been cut, the cube faces round the hole are split into many coplanar
wedges. For each of those faces f, every corner of every face g is behind f, so the check never returns early and
reads every corner. Some ways out: a carved solid stays non-convex after any `!keep` cut that leaves cutter
surface, so `isConvex` could be skipped by a flag carried through the loop; dedupe the planes and corners first;
check the newest (cutter) faces first. Separately, the whole-cell rebuild for each new cut (364 rebuilds for 96
cells) makes this roughly quadratic in the overlap between spheres. Batching the stroke's cuts per cell before
rebuilding would do each cell once with all its cuts.

### Top 30, self % (main thread; tables/top30_line_self.txt)

```
  42.13%  carveCPs                (almost all of it isConvex, inlined)
  13.72%  closeCracks
  10.34%  void split<CP>          (5.35 from Bsp::clip, 4.64 from Bsp::build)
   6.11%  Bsp::clip const
   3.92%  std::vector<CP>::emplace_back<CP>
   3.37%  Builder::make           (PolyBvh)
   2.67%  malloc
   2.01%  _int_free
   1.18%  _int_malloc
   1.12%  std::vector<CP>::~vector
   1.06%  polySolid::{lambda#1}
   0.92%  cfree
   0.62%  Bsp::build
   0.62%  clipConvex
   0.53%  finishShape
   0.50%  std::vector<int>::_M_default_append
   0.48%  polyHeightAt
   0.45%  toModelPolys::{lambda#1}
   0.44%  rectMask
   0.43%  void split<CP&>
   0.41%  unlink_chunk
   0.35%  toModelPolys
   0.32%  Bsp::invert
   0.32%  ballFaces::{lambda#1}
   0.31%  _int_free_merge_chunk
   0.30%  operator new
   0.25%  carveLayer
   0.24%  operator delete
   0.23%  surfaceContacts
   0.23%  __tan_fma
```

### Top 30, inclusive % (main thread; tables/top30_line_children.txt)

```
  incl%    self%   symbol
 99.99%    0.00%   BuildTool::commit
 99.98%    0.00%   BuildTool::carveStroke const
 99.97%    0.00%   BuildTool::carveCells const
 99.97%    0.01%   carveWorld
 99.96%    0.00%   carveState
 95.45%    0.25%   carveLayer
 91.29%    0.00%   buildCarved [clone .constprop.0]
 75.63%   42.13%   carveCPs
 29.53%    0.01%   csgSubtract
 19.15%    0.01%   Bsp::clipTo
 18.20%    6.11%   Bsp::clip const
 14.08%   13.72%   closeCracks
 11.77%   10.34%   void split<CP>
  8.87%    0.62%   Bsp::build
  7.16%    3.92%   std::vector<CP>::emplace_back<CP>
  4.72%    0.30%   operator new
  4.46%    2.67%   malloc
  4.38%    0.00%   Registry::shapeOf / intern / internLayers / derive
  3.71%    0.00%   Registry::addMadeModel
  3.69%    0.10%   Registry::finalizeModel
  3.60%    0.17%   buildPolyBvh
  3.40%    0.01%   PolyBvh::build
  3.38%    3.37%   Builder::make
  3.20%    0.92%   cfree
  2.93%    0.53%   finishShape
  2.52%    2.01%   _int_free
```

### Callers of the top 5 self symbols (tables/callers_line.txt)

```
42.13% carveCPs      <- buildCarved <- carveLayer <- carveState <- carveWorld <- BuildTool::carveCells <- carveStroke
13.72% closeCracks   <- buildCarved <- carveLayer <- carveState <- carveWorld <- BuildTool::carveCells <- carveStroke
 5.35% split<CP>     <- Bsp::clip <- Bsp::clipTo <- csgSubtract <- carveCPs <- buildCarved <- carveLayer
 4.64% split<CP>     <- Bsp::build <- csgSubtract <- carveCPs <- buildCarved <- carveLayer <- carveState
 6.10% Bsp::clip     <- Bsp::clipTo <- csgSubtract <- carveCPs <- buildCarved <- carveLayer <- carveState
 3.92% emplace_back  <- (split<CP> / Bsp::clip)
```

## Smooth ball break (2.46 s)

gdb counted 362 `carveCPs` calls, each **one cut on a whole block** (6 faces). They all take the fast convex path
and never reach `csgSubtract`. The carving itself is cheap (293 ms, 0.8 ms a cell). The time goes into
closeCracks and into making the new carved models known to the registry:

| function | incl % | ms |
|---|---|---|
| carveState | 93.9 | 2305 |
| buildCarved | 43.2 | 1059 |
| **closeCracks** (362 calls, ~1.8 ms each) | **26.2** | **644** |
| carveCPs (ballFaces 5.9, clipConvex 5.1) | 11.9 | 293 |
| toModelPolys | 4.4 | 109 |
| **Registry::intern -> derive -> shapeOf** (finishShape 16.0, plainShape 8.9) | **26.4** | **647** |
| **Registry::addMadeModel -> finalizeModel** (polySolid lambda 14.1, buildPolyBvh 8.4) | **23.9** | **587** |
| buildPolyBvh, both callers (finishShape 8.8 + finalizeModel 8.4) | 17.1 | 420 |
| Game::buildEdit -> World::set (PalettedStorage::encode 4.2) | 6.0 | 148 |

So local's guess on closeCracks holds: it's the biggest single function, 26%. But about half the commit is the
registry building a shape and a BVH for each new carved model. `buildPolyBvh` runs from both `finishShape` and
`finalizeModel` in about equal amounts, which may mean the same model's BVH is built twice.

closeCracks self by line: 957 `t = dot(q - a.p, d) / L2` 6.3%, 959 the on-the-side test 6.2%, 958 1.6%, 929 (the
dedupe loop) 1.3%, 955 1.3%.

### Top 30, self % (main thread; tables/top30_ball_self.txt)

```
  25.91%  closeCracks
  16.53%  Builder::make           (PolyBvh build)
   8.93%  polySolid::{lambda#1}
   5.07%  polyHeightAt
   4.28%  PalettedStorage::encode
   3.57%  rectMask
   3.07%  finishShape
   2.99%  malloc
   2.49%  _int_free
   1.95%  surfaceContacts
   1.74%  toModelPolys::{lambda#1}
   1.70%  ballFaces::{lambda#1}
   1.62%  void split<CP&>
   1.41%  clipConvex
   1.08%  toModelPolys
   1.04%  ballFaces
   1.00%  std::vector<ModelPoly>::push_back
   0.96%  cfree
   0.87%  PalettedStorage::decode
   0.83%  rotatePoint16
   0.75%  operator new
   0.66%  __tan_fma
   0.66%  buildPolyBvh
   0.62%  Registry::finalizeModel
   0.62%  __ieee754_acos_fma
   0.58%  [k] clear_page_erms
   0.58%  unlink_chunk
   0.50%  [k] exc_page_fault
   0.37%  plainShape
   0.29%  __memmove_avx512_unaligned_erms
```

### Top 30, inclusive % (main thread; tables/top30_ball_children.txt)

```
  incl%    self%   symbol
100.00%    0.00%   BuildTool::commit
 93.97%    0.04%   carveWorld / BuildTool::carveCells
 93.93%    0.00%   carveState
 67.52%    0.00%   carveLayer
 43.15%    0.08%   buildCarved [clone .constprop.0]
 26.37%    0.04%   Registry::intern / internLayers / derive / shapeOf
 26.24%   25.43%   closeCracks
 23.92%    0.00%   Registry::addMadeModel
 23.80%    0.61%   Registry::finalizeModel
 17.11%    0.65%   buildPolyBvh
 16.38%   16.22%   PolyBvh::build / Builder::make
 16.01%    3.02%   finishShape
 14.10%    8.76%   polySolid::{lambda#1}
 11.94%    0.12%   carveCPs
  8.92%    0.37%   plainShape
  6.03%    0.73%   operator new
  6.03%    0.00%   Game::buildEdit
  5.91%    0.00%   World::set
  5.87%    1.02%   ballFaces
  5.13%    2.93%   malloc
  5.09%    1.39%   clipConvex
  4.97%    4.97%   polyHeightAt
  4.44%    1.06%   toModelPolys
  4.32%    4.20%   PalettedStorage::encode
```

### Callers of the top 5 self symbols (tables/callers_ball.txt, callers_ball_tree.txt)

```
20.83% closeCracks        <- buildCarved <- carveLayer <- carveState <- carveWorld <- BuildTool::carveCells <- commit
13.31% Builder::make      <- PolyBvh::build <- buildPolyBvh <- {finishShape <- Registry::shapeOf (8.8%), Registry::finalizeModel (8.4%)}
 7.19% polySolid lambda   <- Registry::finalizeModel <- Registry::addMadeModel <- carveLayer <- carveState
 3.74% polyHeightAt       <- polySolid lambda <- Registry::finalizeModel <- Registry::addMadeModel <- carveLayer
 3.44% PalettedStorage::encode <- World::set <- Game::buildEdit <- BuildTool::commit
 2.88% rectMask           <- plainShape <- Registry::shapeOf <- Registry::derive <- Registry::intern <- carveState
```
(These percentages count all threads; the main thread is 82.05% of the window.)

## Files

- carveprof.txt: the tour. logs/tour_prof.log: the log, stamped with CLOCK_MONOTONIC. logs/windows.txt: the two
  windows.
- logs/gdb_counts.txt: call counts from a second run under gdb, using Python breakpoints at carve.cpp:1242
  (carveCPs, cuts), 549 (isConvex, faces), 236 (csgSubtract) and 919 (closeCracks). Sizes for csgSubtract and
  closeCracks were optimised out, so only their call counts are given.
- tables/: self by inlined source function and line (lines_*), top 30 self and inclusive, caller chains.
- scripts/: prof_run.sh, prof_report.sh, prof_lines.py (addr2line -i on each sample), prof_incl.py,
  prof_callers.py, gdb_count.py, gdb_stats.py.
