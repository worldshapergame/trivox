#!/bin/sh
# Measures what view-dependent lighting saves: runs the same scene with it on and off, in shadows and
# path-traced mode, at light detail 4, plus Auto detail for a wide view and a close-up one.
# Then the same for cave culling (chunks hidden behind solid ground): frame times and draw calls for four
# views, path-traced detail 4, and Auto.
# usage: tests/bench/light_detail.sh [path/to/trivox] [workdir]      (needs a display, e.g. Xvfb :99)
#        ONLY=detail|auto|cave runs one section
set -e
BIN=$(realpath "${1:-build/trivox}")
DIR=${2:-/tmp/trivox_light_bench}
mkdir -p "$DIR" && cd "$DIR"
scene() {
cat <<S
setting distance 5
setting lodkm 4
setting loddetail 2
setting quality 2
create 42
waitready 120
setting stats 1
time 0.4
fly on
fill 0 -1 -20 14 -1 -6 full stone
fill 0 0 -20 14 10 -6 full air
fill 4 0 -10 4 5 -10 full stone
fill 10 0 -10 10 5 -10 full stone
fill 4 0 -16 4 5 -16 full stone
fill 10 0 -16 10 5 -16 full stone
fill 4 6 -16 10 6 -10 slab stone_bricks
fill 6 0 -13 6 0 -13 wedge stone
fill 8 0 -13 8 0 -13 stairs stone
fill 12 0 -9 12 0 -9 slab stone
fill 12 1 -9 12 1 -9 full stone
fill 2 0 -8 2 3 -8 pillar_4 stone
wait 20
look 30 -18
S
}
# MODE (0 shadows, 1 path traced) CULL (1 on, 0 off): light the loaded world plainly, then raise detail to 4
# and time how long until the view is lit in detail ("view"), until everything is ("rest"), and after a
# half turn ("turn")
detail_script() {
scene
cat <<S
setting light $1
setting detail 1
setting lightcull $2
setting cavecull 0
waitworld 180
lightbench warm 400 all
setting detail 4
lightbench view 400
lightbench rest 400 all
look 210 -18
lightbench turn 400
quit
S
}
# CULL: Auto detail in path-traced mode, a wide view and then looking down (few faces in view)
auto_script() {
scene
cat <<S
setting light 1
setting lightcull $1
setting cavecull 0
setting detail 1
waitworld 180
lightbench warm 400 all
setting detailauto 1
wait 40
lightbench auto_wide 400
look 30 -85
wait 40
lightbench auto_down 400
quit
S
}
# CAVE (1 on, 0 off): cave culling, with the other view-dependent work on in both
cave_script() {
scene
cat <<S
setting cavecull $1
setting light 0
setting detail 1
waitworld 180
lightbench warm 400 all
look 30 -18
wait 5
framebench frames_wide 6
look 30 -85
wait 5
framebench frames_down 6
look 120 0
wait 5
framebench frames_flat 6
look 200 30
wait 5
framebench frames_up 6
look 30 -18
setting light 1
lightbench pt_plain 600 all
setting detail 4
lightbench pt_view 600
setting detailauto 1
wait 40
lightbench auto_wide 400
look 30 -85
wait 40
lightbench auto_down 400
quit
S
}
run() {  # name script-text
  echo "$2" > "$1.txt"
  rm -rf "data_$1"
  timeout 1500 "$BIN" --test "$1.txt" --shots . --data "data_$1" > "$1.log" 2>&1 || true
  echo "== $1"
  grep -h "\[bench\]" "$1.log" | sed 's/^.*\[bench\] /  /'
}
want() { [ -z "$ONLY" ] || [ "$ONLY" = "$1" ]; }
if want detail; then for m in 0 1; do for c in 1 0; do run "detail_mode${m}_cull${c}" "$(detail_script $m $c)"; done; done; fi
if want auto; then for c in 1 0; do run "auto_cull${c}" "$(auto_script $c)"; done; fi
if want cave; then for c in 1 0; do run "cave${c}" "$(cave_script $c)"; done; fi
