#!/bin/sh
# Phone-sized frame benchmark: one scene at a phone's screen size (default 2400x1080) on the OpenGL ES path,
# with the 3D view at full resolution, at 70% and 50%, and on Auto. Screenshots of each view at full
# resolution are kept for comparing builds.
# Run it on Mesa's software renderer (LIBGL_ALWAYS_SOFTWARE=1): like a phone GPU, its frame time follows the
# cost of shading each pixel, which is what limits the game on phones.
# usage: tests/bench/phone.sh [path/to/trivox] [workdir] [WxH]
#        needs a display at least that large, e.g. Xvfb :98 -screen 0 2560x1440x24 and DISPLAY=:98
#        SCALES="1 0.7 0.5 auto" picks the runs; DIST=3 a short render distance (fewer vertices, mostly pixels;
#        set before the world is made: chunks loaded at a longer distance stay until the player moves away, and
#        until 10 December 2026 a DIST under 5 measured the chunks out to 5 that the start had loaded);
#        SURFACE=0|1|2 the surface depth (Flat, Shaded, Parallax; unset: the default, which is Parallax on computers)
#        LODDETAIL=0..3 distant detail (Low to Ultra; unset: High, what computers started with until 11 December 2026)
#        LODCARDS=0|1|2 distant trees (Blocks, Cards near, Cards; unset: 2), LODKM the view distance (unset: 4 km),
#        LIGHT=0|1 shadows or path traced (unset: 0) and QUALITY=0..3 its quality (unset: 2, High): unset, every run
#        measures what it did before the defaults went up to the best looking ones (11 December 2026)
#        REFLECT=0|1|2 reflections (Sky only, Near, Far; unset: 2, Far). The fourth view looks over a pool behind
#        the start, with walls and lamps around it (water covers most of the screen: what reflections cost most on).
#        The pool is built once every chunk around is there: built earlier, parts of its walls were left out, other
#        parts in every run, and the fourth view's time varied by a fifth.
# Comparing two builds: run them old, new, new, old (a steady drift between runs then counts the same against
# both). The 3D resolution is fixed before the world is made (the first of SCALES; 100% for Auto), so distant
# terrain is made once at that size. Before each timed view the light settles everywhere, not only in view (up to
# a minute): turning to a view brings new light work, which on a software renderer shares the CPU with the drawing
# (December 2026: 5 of 16 views were timed with it still working, out of view, and varied by up to a fifth).
# Time stands still at 0.4: a moving sun had distant terrain re-lighting all the time (37 ms a second on a software
# renderer), so no wait for the world ever settled and each ran to its 3-minute limit (until 11 December 2026 a run
# took 10 minutes, now about 4½).
set -e
BIN=$(realpath "${1:-build/trivox}")
DIR=${2:-/tmp/trivox_phone_bench}
SIZE=${3:-2400x1080}
SCALES=${SCALES:-"1 0.7 0.5 auto"}
mkdir -p "$DIR" && cd "$DIR"
views() {  # $1: label suffix; $2: 1 to take screenshots
cat <<S
look 30 -18
wait 3
lightbench settle 60 all
S
[ "$2" = 1 ] && echo "shot view_wide.png"
cat <<S
framebench wide_$1 6
look 30 -60
wait 3
lightbench settle 60 all
S
[ "$2" = 1 ] && echo "shot view_down.png"
cat <<S
framebench down_$1 6
look 120 0
wait 3
lightbench settle 60 all
S
[ "$2" = 1 ] && echo "shot view_flat.png"
cat <<S
framebench flat_$1 6
look 225 -14
wait 3
lightbench settle 60 all
S
[ "$2" = 1 ] && echo "shot view_lake.png"
cat <<S
framebench lake_$1 6
S
}
FIRSTRES=${SCALES%% *}
[ "$FIRSTRES" = auto ] && FIRSTRES=1
{
cat <<S
setting resauto 0
setting res $FIRSTRES
setting distance ${DIST:-8}
setting lodkm ${LODKM:-4}
setting loddetail ${LODDETAIL:-2}
setting lodcards ${LODCARDS:-2}
setting quality ${QUALITY:-2}
setting reflect ${REFLECT:-2}
create 42
waitready 120
setting stats 1
setting light ${LIGHT:-0}
setting detail 1
${SURFACE:+setting surface $SURFACE}
time 0.4
fly on
cmd /rule time passes off
cmd /rule liquids flow off
waitcmds 20
waitworld 180
fill 0 -1 -20 14 -1 -6 full stone
fill 0 0 -20 14 10 -6 full air
fill 4 0 -10 4 5 -10 full stone
fill 10 0 -10 10 5 -10 full stone
fill 4 0 -16 4 5 -16 full stone
fill 10 0 -16 10 5 -16 full stone
fill 4 6 -16 10 6 -10 slab stone_bricks
fill 6 0 -13 6 0 -13 wedge stone
fill 8 0 -13 8 0 -13 stairs stone
fill 2 0 -8 2 3 -8 pillar_4 stone
fill -44 -3 4 -4 -3 44 full stone
fill -44 -2 4 -4 -1 44 full water
fill -44 0 4 -4 12 44 full air
fill -45 -2 44 -4 7 45 full bricks
fill -45 -2 4 -45 7 44 full stone_bricks
fill -40 0 43 -36 4 43 full wool_red
fill -30 0 43 -26 4 43 full wool_yellow
fill -20 0 43 -16 4 43 full wool_blue
fill -33 6 43 -33 6 43 full lamp_warm
fill -23 6 43 -23 6 43 full glowstone
fill -44 0 20 -44 3 24 full gold
fill -44 0 30 -44 3 34 full glass
wait 20
waitworld 180
lightbench warm 400 all
S
first=1
for s in $SCALES; do
  # (Auto starts from 100% and comes down over some seconds, and distant terrain follows it a few seconds later:
  # timed before both have settled, the first views showed tiles made for a larger picture, twice as many, with
  # their replacements being made behind)
  # (the first, at the size the world was made at, has its world settled already)
  if [ "$first" = 1 ] && [ "$s" = "$FIRSTRES" ]; then :
  elif [ "$s" = auto ]; then echo "setting res 1"; echo "wait 1"; echo "setting resauto 1"; echo "wait 8"; echo "sleep 30";
  else echo "setting res $s"; fi
  # (distant terrain follows the resolution: its tiles are there before the frames are timed)
  [ "$first" = 1 ] && [ "$s" = "$FIRSTRES" ] || { echo "wait 2"; echo "waitworld 180"; }
  views "$s" "$first"
  first=0
done
echo quit
} > phone.txt
LIBGL_ALWAYS_SOFTWARE=${LIBGL_ALWAYS_SOFTWARE:-1} timeout 3000 "$BIN" --gles --size "$SIZE" --test phone.txt --shots . --data data > phone.log 2>&1 || true
grep "\[bench\]" phone.log | grep -v "drawn \|\] settle" | sed 's/ | detail.*//'
