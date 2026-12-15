# mp2: two-player tests on 6b5e450 (worktree R3, rep3's Release build)

| test | result | seconds |
|---|---|---|
| tests/multiplayer_build.sh | PASS ("multiplayer build tools: all checks passed") | 48 (mp1: FAIL, 151) |
| tests/multiplayer.sh | PASS ("multiplayer: all checks passed") | 102 (mp1: 103) |

multiplayer_build sections, in the order of their chat markers, all passed:

1. Bob ready.
2. The box: built, and Bob sees it.
3. The wall: drawn, seen, and present.
4. The carve was seen.
5. The stamp was seen.
6. Survival: the near tap was taken and the far edit refused.

In the survival section, the visitor's `tapray 30.5 18 12.5 0 -1 0` placed `(hit 30 13 12 face 2)`, and the far edit sent after it was refused. The host logged:

```
[net] survival: 1 cells from player 1 refused (out of reach: 21 voxels at most; seen at 30.0 13.0 15.0, nearest 54.3 away)
[mod ] mpbuild survival: near tap taken, far edit refused
```

The logs are build_host.log and build_visitor.log, with the test files beside them.
