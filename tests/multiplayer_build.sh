#!/usr/bin/env bash
# The build tools with two players (as tests/multiplayer.sh connects them: a host on desktop OpenGL, a visitor on
# OpenGL ES as on a phone, through a local relay and broker). Checks: each sees the other's shape while it is being
# drawn (its ghost), the host's box and the visitor's wall, carve (a slab's notch: a carved model the host learns)
# and stamp (a copy of the host's box) built alike on both sides, the visitor's undo taking back only its own last
# action, and survival building: the visitor learns it from the host (its reach is 15), a tap near the visitor is
# taken, and an edit 40 voxels away from it is refused by the host and given back.
# (each game under timeout -k inside xvfb-run: a game at its time limit may not stop on SIGTERM, and a timeout around
# xvfb-run would leave it running)
# usage: tests/multiplayer_build.sh BUILD/trivox WORKDIR      (needs python3, openssl and xvfb-run)
set -u
BIN=$(realpath "$1")
W=$(realpath -m "$2")
HERE=$(cd "$(dirname "$0")" && pwd)
PORT=${MP_PORT:-18840}
rm -rf "$W"
mkdir -p "$W/host" "$W/visitor"

cat > "$W/host.txt" <<EOF
name Alice
setting distance 5
setting lodkm 4
setting loddetail 2
setting quality 2
create 42 4
waitready 240
tp 0.5 5 0.5
fly on
wait 20
controls touch
mode place
item 0 full stone_bricks
slot 0
host $W/code.txt
netwait players 1 300
waitchat 120 Bob ready
# A: the host's box, drawn: the visitor sees its ghost; then it is built
shape box stepped
point 10.5 30 0.5 0 -1 0
point 12.5 30 2.5 0 -1 0
waitchat 120 Bob sees the box
build
waitfor 30 game.get(10, 13, 0) ~= 0 and game.get(12, 13, 2) ~= 0
shape single
say box built
# B: the visitor's wall, drawn: its ghost shows here; then it is built
waitchat 120 wall drawn
waitghost 1 60
say I see the wall
waitfor 120 game.get(20, 13, 0) ~= 0 and game.get(24, 13, 0) ~= 0
lua wallcell = game.get(22, 13, 0)
say wall here
# C: the visitor carves a notch into it with a slab (a carved model, made here from its recipe)
waitfor 120 game.get(22, 13, 0) ~= wallcell and game.get(22, 13, 0) ~= 0
lua game.log("mpbuild carved: " .. #game.layers(game.get(22, 13, 0)) .. " layers, model " .. game.layers(game.get(22, 13, 0))[1].model)
say carve seen
# D: the visitor stamps a copy of the host's box 10 south; E: its undo takes back only that
waitfor 120 game.get(10, 13, 10) ~= 0 and game.get(12, 13, 12) ~= 0
say stamp seen
waitfor 120 game.get(10, 13, 10) == 0 and game.get(12, 13, 12) == 0
check game.get(10, 13, 0) ~= 0 and game.get(20, 13, 0) ~= 0 and game.get(22, 13, 0) ~= wallcell
lua game.log("mpbuild undo: only the stamp")
# F: survival building: the visitor learns it; a tap near them is taken, an edit 40 away is refused here
survival on
say survival on
waitfor 120 game.get(30, 13, 12) ~= 0
waitchat 120 far edit sent
sleep 5
check game.get(60, 13, 60) == 0
lua game.log("mpbuild survival: near tap taken, far edit refused")
survival off
say all done
waitchat 120 Bob done
sleep 3
quit
EOF

cat > "$W/visitor.txt" <<EOF
name Bob
setting distance 5
setting lodkm 4
setting loddetail 2
setting quality 2
join $W/code.txt
netwait playing 300
# (once the world is ready: a visitor is set down beside the host then, which would undo an earlier tp)
waitready 180
wait 10
tp 10 4.3334 5
wait 10
controls touch
mode place
item 0 full stone
item 1 slab stone
slot 0
say Bob ready
# A: the host's box being drawn
waitghost 1 120
say Bob sees the box
waitchat 120 box built
waitfor 60 game.get(10, 13, 0) ~= 0
# B: a wall, drawn (the host sees its ghost), then built
shape wall stepped
point 20.5 30 0.5 0 -1 0
point 24.5 30 0.5 0 -1 0
say wall drawn
waitchat 120 I see the wall
build
shape single
waitchat 120 wall here
# C: a slab's notch carved into the wall
mode break
slot 1
shape single carve
carve 22.5 13.5 -5 0 0 1
shape single
mode place
slot 0
waitchat 120 carve seen
# D: a copy of the host's box, stamped 10 south
mode select
select 10 13 0 12 13 2
selact copy
selact paste
float 11 13 11
stamp
float drop
mode place
waitchat 120 stamp seen
# E: undo (the host runs it): only the stamp goes
cmd /undo
waitfor 60 game.get(10, 13, 10) == 0
# F: survival building, from the host: reach 15; a tap near here is taken, an edit far away is given back
waitchat 120 survival on
sleep 3
power far on
power far off
tapray 30.5 18 12.5 0 -1 0
waitfor 60 game.get(30, 13, 12) ~= 0
# (apart: a frame's edits go to the host as one message, judged as one)
sleep 1
lua game.set(60, 13, 60, game.state({model="full", tex="stone"}))
sleep 1
say far edit sent
waitfor 60 game.get(60, 13, 60) == 0
waitchat 120 all done
say Bob done
sleep 3
quit
EOF

"$HERE/make_test_ca.sh" "$W/ca" || exit 1
python3 "$HERE/mqtt_broker.py" "$PORT" > "$W/broker.log" 2>&1 &
BROKER=$!
python3 "$HERE/nostr_relay.py" $((PORT + 1)) "$W/ca/server.pem" "$W/ca/server.key" > "$W/relay.log" 2>&1 &
RELAY=$!
python3 -u "$HERE/fake_nat.py" stun open $((PORT + 2)) > "$W/stun.log" 2>&1 &
STUN=$!
trap 'kill $BROKER $RELAY $STUN 2>/dev/null' EXIT
sleep 1
export TRIVOX_MQTT=127.0.0.1:$PORT TRIVOX_NOSTR=wss://localhost:$((PORT + 1)) SSL_CERT_FILE="$W/ca/ca.pem"
export TRIVOX_STUN=127.0.0.1:$((PORT + 2)),127.0.0.2:$((PORT + 2))
export TRIVOX_UPNP=none TRIVOX_NATPMP=none LIBGL_ALWAYS_SOFTWARE=1
xvfb-run -a -s "-screen 0 960x540x24" timeout -k 10 600 "$BIN" --size 960x540 --test "$W/host.txt" --data "$W/host" > "$W/host.log" 2>&1 &
HOST=$!
sleep 3  # (two xvfb-run -a at once can pick the same display)
xvfb-run -a -s "-screen 0 960x540x24" timeout -k 10 600 "$BIN" --gles --size 960x540 --test "$W/visitor.txt" --data "$W/visitor" > "$W/visitor.log" 2>&1
V=$?
wait $HOST
H=$?

fail=0
expect() {  # expect FILE PATTERN WHAT
  if ! grep -q -- "$2" "$1"; then echo "FAILED: $3"; fail=1; fi
}
[ $H -eq 0 ] || { echo "FAILED: the host's test run (exit $H)"; fail=1; }
[ $V -eq 0 ] || { echo "FAILED: the visitor's test run (exit $V)"; fail=1; }
for f in host visitor; do
  if grep -q "\[test\] FAILED" "$W/$f.log"; then echo "FAILED: the $f's checks:"; grep "\[test\] FAILED" "$W/$f.log"; fail=1; fi
done
expect "$W/visitor.log" "\[net\] welcome to" "the visitor was let in"
expect "$W/host.log" "mpbuild carved" "the visitor's carve reached the host"
expect "$W/host.log" "mpbuild undo: only the stamp" "the visitor's undo took back only its stamp"
expect "$W/visitor.log" "power far on: reach 15.0" "the visitor learned survival building (reach 15, no Far reach)"
expect "$W/host.log" "\[net\] survival: 1 cells from player" "the host refused the visitor's far edit"
expect "$W/host.log" "mpbuild survival" "survival building held on the host"
if [ $fail -ne 0 ]; then
  echo "---- host"; grep -E "\[net\]|\[test\]|error" "$W/host.log" | tail -40
  echo "---- visitor"; grep -E "\[net\]|\[test\]|error" "$W/visitor.log" | tail -40
  echo "---- host log, last lines"; tail -15 "$W/host.log"
  echo "---- visitor log, last lines"; tail -15 "$W/visitor.log"
  exit 1
fi
echo "multiplayer build tools: all checks passed"
