#!/bin/sh
# Distant terrain beside the real voxels, in the game. Four views are drawn with the chunks ending 3 chunks from the
# camera, so that all beyond is distant terrain: a village of the generator (houses, a well, a tower) with a small
# house built by hand between them (walls one voxel thick), and a taiga forest, each from near (the first level)
# and from farther away (the second and third). The two near views are drawn again with chunks out to 12 (384
# voxels: the whole first level as real voxels) and written side by side with them, real voxels left, with how
# much they differ. Farther real voxels take a software renderer too long: for the levels beyond, and for exact
# numbers, see TRIVOX_TEST_ONLY=lodscenes build/trivox_tests (tests/lodcompare.h).
# usage: tests/lodcompare.sh [path/to/trivox] [path/to/trivox_tests] [workdir]
#        on Mesa's software renderer by default; needs a display, e.g. xvfb-run -a -s "-screen 0 1280x720x24"
#        DETAIL=0..3 the Distant detail setting (default 1: Medium, which in a picture 720 high is the detail High
#        had before detail went by pixels: level k reaches 197 * 2^k voxels, against 192); MODES="far" only the
#        distant terrain pictures;
#        BEFORE=<workdir of an earlier run> also writes each view beside that run's (earlier left)
set -e
BIN=$(realpath "${1:-build/trivox}")
TESTS=$(realpath "${2:-build/trivox_tests}")
DIR=${3:-/tmp/trivox_lodcompare}
mkdir -p "$DIR" && cd "$DIR"

run() {  # $1: scene  $2: far | real  $3: arguments of create; the scene's script on stdin
  dist=3
  [ "$2" = real ] && dist=12
  {
    cat <<S
setting stats 0
setting light 0
setting res 1
setting daycycle 0
setting lod 1
setting lodkm 4
setting loddetail ${DETAIL:-1}
setting distance $dist
create $3
waitready 600
time 0.4
fly on
S
    cat
    echo quit
  } > "$1_$2.txt"
  rm -rf "data_$1_$2"
  LIBGL_ALWAYS_SOFTWARE=${LIBGL_ALWAYS_SOFTWARE:-1} timeout 3000 "$BIN" --size 1280x720 --test "$1_$2.txt" --shots "shots_$2" \
    --data "data_$1_$2" > "$1_$2.log" 2>&1 || true
  grep "distant terrain:" "$1_$2.log" | tail -1 | sed "s/^.*distant terrain:/$1 ($2):/"
  rm -rf "data_$1_$2"
}
view() {  # $1: picture  $2 $3 $4: where the camera is (metres)  $5 $6: yaw and pitch
  cat <<S
tp $2 $3 $4
look $5 $6
waitworld 1500
lightbench settle 30
shot $1.png
S
}
village() {  # $1: far | real
  # the house built by hand: a plinth down to the ground, plank walls one voxel thick, a door, windows, a roof
  cat <<S
tp -76 12 -50
wait 5
fill -6 -18 -5 6 -1 5 full stone
fill -6 0 -5 6 9 5 full planks_oak
fill -5 0 -4 5 8 4 full air
fill -1 0 -5 1 5 -5 full air
fill -4 3 -5 -3 5 -5 full glass
fill 3 3 -5 4 5 -5 full glass
fill -6 3 -1 -6 5 1 full glass
fill -7 10 -6 7 10 6 slab roof_tiles
wait 30
S
  view village_near -13.3 20.7 -33.3 295 -8
  [ "$1" = far ] && view village_far 66.7 30 20 298 -10
  return 0
}
taiga() {
  view taiga_near 20 23.3 20 315 -10
  [ "$1" = far ] && view taiga_far 100 36.7 100 315 -12
  return 0
}
for mode in ${MODES:-real far}; do
  village $mode | run village $mode "4242"
  taiga $mode | run taiga $mode "4242 0 biome=7"
done
for v in village_near taiga_near; do
  [ -f "shots_real/$v.png" ] && [ -f "shots_far/$v.png" ] || continue
  printf '%s, real voxels and distant terrain: ' "$v"
  "$TESTS" --imgdiff "shots_real/$v.png" "shots_far/$v.png" "$v.png"
done
if [ -n "$BEFORE" ]; then
  for v in village_near village_far taiga_near taiga_far; do
    [ -f "$BEFORE/shots_far/$v.png" ] && [ -f "shots_far/$v.png" ] || continue
    printf '%s, before and after: ' "$v"
    "$TESTS" --imgdiff "$BEFORE/shots_far/$v.png" "shots_far/$v.png" "${v}_before_after.png"
  done
fi
echo "pictures: $DIR/shots_far/*.png, side by side: $DIR/*.png"
