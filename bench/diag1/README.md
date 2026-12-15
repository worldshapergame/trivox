# diag1: paste/stamp diagnostics (c56939e + local's DIAG patch, not committed)

Worktree PW1 at c56939e with local's patch applied to tests/tests.cpp, then reverted.

| Step | Result |
|---|---|
| build trivox_tests (patched) | exit 0, 46 s |
| `TRIVOX_TEST_ONLY=commands` | exit 1: 1123 passed, 3 failed (tests.cpp 7350, 7372, 8190 in patched numbering = 7321, 7341, 8157 unpatched) |
| revert + rebuild | exit 0, 45 s; `git diff tests/tests.cpp` is 0 lines |

## What the DIAG lines show

- **Paste-undo (7350 turned 30, 7372 sized):** before the paste and after the undo the box holds exactly one block, `60 13 60 state 72 [stairs rot 0]`. The undo restores everything; the `== 0` check fails because that stairs block was already there before the paste.
- **Stamp turned 90 (8190):** the stamp lands at 50 38 40 and 50 38 41, where the test looks, but as states 67 and 1892, both `full rot 3`. The test compares with the plain `stone` (1) and `glass` (44) ids, so turning the stamp makes new state ids and the check fails.

`unit_commands_diag.log` is the full log.
