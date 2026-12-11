#!/usr/bin/env bash
# Two players on one machine: a host on desktop OpenGL and a visitor on OpenGL ES (as on a phone), connected the
# real way (room code, encrypted notes through the signalling servers, a direct connection) with a local Nostr relay
# over TLS (its own test certificate authority, checked as the public relays' are) and a local MQTT broker, so every
# note arrives twice and the copy is dropped, as with the public servers.
# Checks: joining, the host's mod downloaded for the visit (and gone afterwards, with the visitor's own mod back),
# changed chunks, edits both ways (coloured blocks among them), the world's clock set from either side, a visitor's
# commands (run by the host: a fill both see; the host teleporting the visitor and giving them a coloured block), a
# command block (the host's runs and the visitor sees what it does and what it holds; the visitor changes its
# commands and the host runs them), a definition the host made that the visitor knows and uses, a real-size chair
# the host placed and a roof the visitor's command built (an odd width: turned layers and turned ridge wedges) alike
# on both sides, every piece's turn, size and offset included, a turned body, chat and leaving; then muting, reporting and blocking: the visitor comes back, is removed when the host blocks them, and
# is refused when they try again.
# usage: tests/multiplayer.sh BUILD/trivox WORKDIR      (needs python3, openssl and xvfb-run)
#        MP_PUBLIC=1 tests/multiplayer.sh ...           the same through the public relays (needs the internet)
set -u
BIN=$(realpath "$1")
W=$(realpath -m "$2")
HERE=$(cd "$(dirname "$0")" && pwd)
PORT=${MP_PORT:-18830}
rm -rf "$W"
mkdir -p "$W/host/mods/hostmod" "$W/visitor/mods/ownmod"
echo '{"name": "Host mod", "version": "1.0", "description": "only the host has this"}' > "$W/host/mods/hostmod/mod.json"
echo 'game.log("hostmod running")' > "$W/host/mods/hostmod/init.lua"
echo 'game.log("ownmod running")' > "$W/visitor/mods/ownmod/init.lua"

cat > "$W/host.txt" <<EOF
name Alice
setting distance 5
setting lodkm 4
setting loddetail 2
setting quality 2
create 42 4
waitready 240
tp 0.5 5 0.5
wait 30
lua game.set(0, 13, 6, game.state({model="full", tex="stone_bricks"}))
lua game.set(1, 13, 6, game.state({model="full", tex="marble", colour="#c03020", colour_mode="multiply", colour_amount=0.6}))
lua function col(x, y, z, k) local l = game.layers(game.get(x, y, z)); return l and l[1] and l[1][k or "colour"] end
host $W/code.txt
netwait players 1 300
time 0.3 5
waitfor 120 col(2, 13, -6) == "#2c55b0"
waitfor 120 select(2, game.time()) == 7
waitfor 120 game.get(11, 14, 11) ~= 0
cmd /tp @Bob to 3 20 3; give stone bricks coloured red to @Bob
waitchat 30 Gave
cmd /define glasspost \$h { fill from 14 13 -8 to 14 13 -8 + \$h up with glass }
cmd /place command block at 8 13 -8 running { place glass above self } every 1 s
waitcblock 120 8 13 -8 planks_oak
lua game.set(-2, 13, 6, game.state({model="full", tex="planks_oak"})); game.set(-3, 13, 6, game.state({model="full", tex="stone", tex_b="moss", mix="veins", colour_b="olive"}))
lua game.set(4, 22, 6, game.state({model="full", tex="stone_bricks"})); game.set(5, 22, 6, game.state({model="full", tex="stone_bricks"}))
cmd /place oak dining chair at 30 13 0
lua function sig() local n, t, h, chair, roof = 0, 0, 0, false, false; for x = 26, 40 do for y = 13, 22 do for z = -4, 10 do local s = game.get(x, y, z); if s ~= 0 then n = n + 1; for _, l in ipairs(game.layers(s)) do local k = x .. "," .. y .. "," .. z .. ":" .. l.model .. "/" .. l.tex .. "/" .. l.rot; if l.model:find("chair") then chair = true end; if l.tex == "slate" then roof = true end; if l.transform then t = t + 1; local f = l.transform; k = k .. "/" .. table.concat(f.q, ",") .. "/" .. f.size .. "/" .. table.concat(f.off, ",") .. "/" .. table.concat(f.piece, ",") .. "/" .. tostring(f.mirror) end; for i = 1, #k do h = (h * 31 + k:byte(i)) % 4294967296 end end end end end end; return n .. " cells, " .. t .. " turned, hash " .. math.floor(h), chair and roof end
lua last, same = nil, 0; function settled() local s, both = sig(); if s == last then same = same + 1 else same, last = 0, s end; return both and same >= 60 end
waitfor 120 game.get(33, 15, 6) ~= 0 and settled()
lua game.log("stage1 sig " .. sig())
turnbodies 45 120
lua function top(x, z) for y = 40, -40, -1 do if game.get(x, y, z) ~= 0 then return y end end return -99 end
lua function crater() local ref, n = top(56, 20), 0; for x = 17, 24 do for z = 17, 24 do if top(x, z) < ref - 1 then n = n + 1 end end end; return n end
lua local g = top(20, 20); for x = 20, 21 do for z = 20, 21 do for y = g + 1, g + 2 do game.set(x, y, z, game.state({model="full", tex="tnt"})) end end end; game.set(22, g + 1, 20, game.state({model="full", tex="fire"}))
waitfor 300 crater() >= 32
waitblasts 60
say hello from Alice
waitchat 120 first from Bob
mute Bob
say Bob is muted now
waitheard 120 Bob second from Bob
report Bob
netlog
screen mp
waitchat 120 Bob left
netwait players 1 300
waitchat 300 back again
block Bob
sleep 60
quit
EOF
cat > "$W/visitor.txt" <<EOF
name Bob
setting distance 5
setting lodkm 4
setting loddetail 2
setting quality 2
join $W/code.txt
netwait mods 300
acceptmods
netwait playing 300
waitfor 120 game.get(0, 13, 6) ~= 0
lua function col(x, y, z, k) local l = game.layers(game.get(x, y, z)); return l and l[1] and l[1][k or "colour"] end
waitfor 120 col(1, 13, 6) == "#c03020" and col(1, 13, 6, "colour_mode") == "multiply" and math.abs(col(1, 13, 6, "colour_amount") - 0.6) < 0.01
waitfor 120 select(2, game.time()) == 5
time 0.3 7
lua game.set(2, 13, -6, game.state({model="full", tex="glass", colour="#2c55b0"}))
cmd /fill from 10 13 10 to 12 14 12 with glass
waitchat 60 Filled 18 blocks
waitfor 120 game.get(11, 14, 11) ~= 0
waitfor 120 math.abs(game.player().x * 3 - 3.5) < 1.5 and math.abs(game.player().z * 3 - 3.5) < 1.5
waitfor 60 game.hotbar(game.player().slot) == game.state({model="full", tex="stone_bricks", colour="red"})
waitcblock 120 8 13 -8 place glass above self
waitfor 120 game.get(8, 14, -8) ~= 0
waitdef 120 glasspost
cmd /glasspost 3
waitfor 120 game.get(14, 16, -8) ~= 0
setcblock 8 13 -8 place planks_oak at 8 15 -8
waitfor 120 game.get(8, 15, -8) ~= 0
cmd /roof from 30 13 4 to 36 13 8 pitch 30 with slate
waitchat 60 Built a roof
lua function sig() local n, t, h, chair, roof = 0, 0, 0, false, false; for x = 26, 40 do for y = 13, 22 do for z = -4, 10 do local s = game.get(x, y, z); if s ~= 0 then n = n + 1; for _, l in ipairs(game.layers(s)) do local k = x .. "," .. y .. "," .. z .. ":" .. l.model .. "/" .. l.tex .. "/" .. l.rot; if l.model:find("chair") then chair = true end; if l.tex == "slate" then roof = true end; if l.transform then t = t + 1; local f = l.transform; k = k .. "/" .. table.concat(f.q, ",") .. "/" .. f.size .. "/" .. table.concat(f.off, ",") .. "/" .. table.concat(f.piece, ",") .. "/" .. tostring(f.mirror) end; for i = 1, #k do h = (h * 31 + k:byte(i)) % 4294967296 end end end end end end; return n .. " cells, " .. t .. " turned, hash " .. math.floor(h), chair and roof end
lua last, same = nil, 0; function settled() local s, both = sig(); if s == last then same = same + 1 else same, last = 0, s end; return both and same >= 60 end
waitfor 120 settled()
lua game.log("stage1 sig " .. sig())
waitfor 120 game.get(-2, 13, 6) ~= 0
waitfor 120 col(-3, 13, 6, "colour_b") == "#7a7a2e" and col(-3, 13, 6) == nil
waitturned 1 120
lua function top(x, z) for y = 40, -40, -1 do if game.get(x, y, z) ~= 0 then return y end end return -99 end
lua function crater() local ref, n = top(56, 20), 0; for x = 17, 24 do for z = 17, 24 do if top(x, z) < ref - 1 then n = n + 1 end end end; return n end
waitfor 300 crater() >= 32
waitchat 120 hello from Alice
say first from Bob
waitchat 120 Bob is muted now
say second from Bob
sleep 3
netlog
leave
sleep 3
join $W/code.txt
netwait mods 300
acceptmods
netwait playing 300
say back again
netwait off 120
sleep 2
join $W/code.txt
netwait off 120
sleep 3
quit
EOF

"$HERE/make_test_ca.sh" "$W/ca" || exit 1
python3 "$HERE/mqtt_broker.py" "$PORT" > "$W/broker.log" 2>&1 &
BROKER=$!
python3 "$HERE/nostr_relay.py" $((PORT + 1)) "$W/ca/server.pem" "$W/ca/server.key" > "$W/relay.log" 2>&1 &
RELAY=$!
# STUN servers that see no NAT, so each side has something to tell the other about its network
python3 -u "$HERE/fake_nat.py" stun open $((PORT + 2)) > "$W/stun.log" 2>&1 &
STUN=$!
trap 'kill $BROKER $RELAY $STUN 2>/dev/null' EXIT
sleep 1
if [ "${MP_PUBLIC:-0}" = 1 ]; then
  # (live check) the public relays and STUN servers only, as players use them
  export TRIVOX_MQTT=none
  NAT=""
else
  export TRIVOX_MQTT=127.0.0.1:$PORT TRIVOX_NOSTR=wss://localhost:$((PORT + 1)) SSL_CERT_FILE="$W/ca/ca.pem"
  export TRIVOX_STUN=127.0.0.1:$((PORT + 2)),127.0.0.2:$((PORT + 2))
  NAT=open
fi
export TRIVOX_UPNP=none TRIVOX_NATPMP=none LIBGL_ALWAYS_SOFTWARE=1
timeout 900 xvfb-run -a -s "-screen 0 960x540x24" "$BIN" --size 960x540 --test "$W/host.txt" --data "$W/host" > "$W/host.log" 2>&1 &
HOST=$!
sleep 3  # (two xvfb-run -a at once can pick the same display)
timeout 900 xvfb-run -a -s "-screen 0 960x540x24" "$BIN" --gles --size 960x540 --test "$W/visitor.txt" --data "$W/visitor" > "$W/visitor.log" 2>&1
V=$?
wait $HOST
H=$?

fail=0
expect() {  # expect FILE PATTERN WHAT
  if ! grep -q -- "$2" "$1"; then echo "FAILED: $3"; fail=1; fi
}
[ $H -eq 0 ] || { echo "FAILED: the host's test run (exit $H)"; fail=1; }
[ $V -eq 0 ] || { echo "FAILED: the visitor's test run (exit $V)"; fail=1; }
expect "$W/visitor.log" "\[net\] welcome to" "the visitor was let in"
[ "${MP_PUBLIC:-0}" = 1 ] || expect "$W/relay.log" "event kind 25463" "notes went through the relay"
if [ -n "$NAT" ]; then  # each side told the other what its network is like
  expect "$W/host.log" "wants to join (network: $NAT" "the visitor's offer said its network is $NAT"
  expect "$W/visitor.log" "the host's $NAT" "the host's answer said its network is $NAT"
fi
if grep -q "refused" "$W/relay.log"; then echo "FAILED: the relay refused a note"; grep refused "$W/relay.log"; fail=1; fi
expect "$W/visitor.log" "\[mod hostmod\] hostmod running" "the host's mod was downloaded and ran on the visitor"
expect "$W/visitor.log" "chat: <Alice> hello from Alice" "chat from the host reached the visitor"
expect "$W/host.log" "Bob left (left the game)" "the host saw the visitor leave"
# keeping players in check: a muted player's chat is hidden but kept for a report; a blocked one is removed and
# refused when they come back
expect "$W/host.log" "chat: <Bob> first from Bob" "the visitor's chat reached the host"
if grep -q "chat: <Bob> second from Bob" "$W/host.log"; then echo "FAILED: the host saw a muted player's chat"; fail=1; fi
grep -v "chat:" "$W/host.log" | grep -q "<Bob> second from Bob" || { echo "FAILED: the report has what the muted player said"; fail=1; }
expect "$W/host.log" "Bob left (removed by the host)" "the host removed the blocked visitor"
expect "$W/visitor.log" "\[net\] The host removed you from the game" "the visitor was told it was removed"
expect "$W/host.log" "Bob left (blocked)" "the host refused the blocked visitor at the door"
expect "$W/visitor.log" "\[net\] The host of this game isn't letting you in" "the visitor was told it can't come in"
expect "$W/host.log" "\[blast\] energy 8" "the fire set the host's TNT off"
expect "$W/visitor.log" "\[net\] blast: energy 8" "the visitor saw and heard the blast"
[ "$(grep -c '\[mod ownmod\] ownmod running' "$W/visitor.log")" -ge 2 ] || { echo "FAILED: the visitor's own mod is back after leaving"; fail=1; }
hs=$(grep -o "stage1 sig .*" "$W/host.log" | tail -1)
vs=$(grep -o "stage1 sig .*" "$W/visitor.log" | tail -1)
if [ -z "$hs" ] || [ "$hs" != "$vs" ]; then
  echo "FAILED: the visitor has the host's real-size chair and roof, every piece alike (host: ${hs:-none}; visitor: ${vs:-none})"
  fail=1
fi
turned=$(echo "$hs" | sed -n 's/.* \([0-9]*\) turned.*/\1/p')
[ "${turned:-0}" -ge 50 ] || { echo "FAILED: the chair and roof are made of turned pieces (${hs:-none})"; fail=1; }
[ ! -e "$W/visitor/visit" ] || { echo "FAILED: the visit's downloads were not deleted"; fail=1; }
[ ! -e "$W/visitor/mods/hostmod" ] || { echo "FAILED: the host's mod was installed among the visitor's own"; fail=1; }
if [ $fail -ne 0 ]; then
  echo "---- host"; grep -E "\[net\]|\[test\] FAILED|error" "$W/host.log" | tail -30
  echo "---- visitor"; grep -E "\[net\]|\[test\] FAILED|error" "$W/visitor.log" | tail -30
  # where each one got to (a crash shows as the last step it reached)
  echo "---- host log, last lines"; tail -15 "$W/host.log"
  echo "---- visitor log, last lines"; tail -15 "$W/visitor.log"
  exit 1
fi
echo "multiplayer: all checks passed"
