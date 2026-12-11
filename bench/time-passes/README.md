# Time-passes test (c648bcb, one run, not an A/B)

phone.sh from 96062fa plus `cmd /rule time passes off` after `time 0.4`, with the third waitworld removed.
272 s per run instead of 600 s: re-lighting dropped from 37 ms a second to 0; the second waitworld settled in 30 s instead of 181 s.
The change went into the repository as da58442.
