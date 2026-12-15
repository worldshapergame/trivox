# pow2: powers tours on 6b5e450 (worktree R3, rep3's Release build)

| tour | exit | shots | seconds |
|---|---|---|---|
| pow_pc (`--size 1280x720`) | 1: only `waitlit 45` failed (4 chunks unsettled) | 6 of 6 | 232 |
| pow_phone (`--gles --size 2400x1080 --density 3`) | 1: the fast-break `waitfor` and `waitlit 45` failed | 5 of 5 | 247 |

## pow_pc: every waitfor passed

- **Air:** `power air on` → `reach 96.0, air 1 (9.0)`.
  - Tap into the air at 10.5 30.5 -20.5 → `placed`; the waitfor for the block at 10 30 -30 passed.
  - Tap at 10.5 14.5 -36.5 → `placed (hit 10 13 -37 face 2)`; its waitfor passed.
- **Replace:** `power replace on`; tapray at 14.5 16.5 -20.5 → `placed (hit 14 12 -21 face 2)`. The corrected waitfor (14 12 -21 ≠ 15 12 -21, 14 13 -21 empty) passed.
- **Fast:** fastsweep place → `4 placed`, its waitfor passed; fastsweep break → `5 broken`, its waitfor passed.
- **Survival:**
  - `survival: on, reach 15.0`; a tap at 30.5 15.5 -10.5 → `not placed`.
  - A line out of reach → `Survival: out of reach: 15 voxels at most`; its waitfor (nothing built) passed.
  - A line in reach → `Line: 11 blocks`; its waitfor passed.
  - Paste with copies 12 → `stamp: nothing … Survival: 8 copies at most`; its waitfor passed.

## pow_phone

- The fast place (`holddrag`, then `sleep 1.5`) passed: at least 3 blocks on y 13.
- **The fast break failed.** The waitfor `n <= 1` was still false after 10 s (FAILED at 137.98). Planks are still visible at the bottom of the later shots (b_over_wall, c_powers_survival). holddrag does not log a count, so how many broke is unknown.
- `waitlit 45` failed: 5 chunks at `conv 1 busy 0 upload 1 sub 1/1`, which is the old upload-pending pattern.

## Pictures

- **pow_pc a_over_float**: the "3 × 1 × 1  12 copies  8 copies at most" tag is whole and centred on screen, with "3 × 1 × 1 = 3 blocks" at the bottom left.
- **pow_pc c_powers_survival**: the survival note is on two lines inside the panel ("Survival: 15 away, 32 a side," / "1024 blocks, 8 copies at most"). There is a blank line's gap between the two. Far reach and No clip are greyed.
- **pow_phone c_powers_survival**: the Powers buttons sit two to a row (Air | Replace, Fast | Static, Far reach | No clip) and are readable. The survival note is on two lines inside the panel. "Far reach" is in a smaller font, and greyed.
- **pow_phone a_fast_row**: shows only one plank block, near the middle left. A row is not visible, although the waitfor found at least 3.
- **pow_phone b_over_wall**: the "Wall  out of reach: 15 voxels at most" tag is whole on screen.
