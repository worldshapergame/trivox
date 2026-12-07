#!/usr/bin/env bash
# The network check and port forwarding against stand-ins on this machine (tests/fake_nat.py):
#  - STUN servers that report no NAT, a moderate NAT (one outside address for every server) and a strict one (a
#    different outside port per server): the probe names each;
#  - a NAT-PMP gateway and a UPnP router: each is found, says its outside address, forwards a port and takes it
#    back when asked.
# usage: tests/nat_check.sh BUILD/trivox_tests WORKDIR      (needs python3; uses UDP 5351 on 127.0.0.1)
set -u
BIN=$(realpath "$1")
W=$(realpath -m "$2")
HERE=$(cd "$(dirname "$0")" && pwd)
rm -rf "$W"
mkdir -p "$W"
P=${NAT_PORT:-34780}
PIDS=""
trap 'kill $PIDS 2>/dev/null' EXIT
fail=0
start() {  # start NAME ARGS...: a stand-in, logging to WORKDIR/NAME.log
  local name=$1
  shift
  python3 -u "$HERE/fake_nat.py" "$@" > "$W/$name.log" 2>&1 &
  PIDS="$PIDS $!"
  for _ in $(seq 1 50); do grep -q " on \| at " "$W/$name.log" && return 0; sleep 0.1; done
  echo "FAILED: $name did not start"; cat "$W/$name.log"; fail=1
}
stop() { kill $PIDS 2>/dev/null; wait $PIDS 2>/dev/null; PIDS=""; }
run() {  # run WHAT: trivox_tests --nat with the environment given before it
  out=$(timeout 60 "$BIN" --nat 2>&1)
  echo "$out" | grep -v "^\s*$" | sed 's/^/    /'
}
expect() {  # expect PATTERN WHAT: the last run's output has PATTERN
  echo "$out" | grep -q -- "$1" || { echo "FAILED: $2"; fail=1; }
}
expect_log() {  # expect_log NAME PATTERN WHAT
  grep -q -- "$2" "$W/$1.log" || { echo "FAILED: $3"; sed 's/^/    log: /' "$W/$1.log"; fail=1; }
}
export TRIVOX_UPNP=none TRIVOX_NATPMP=none
STUN="127.0.0.1:$P,127.0.0.2:$P"

for mode in open moderate strict; do
  echo "-- STUN servers that see a network with $([ $mode = open ] && echo "no NAT" || echo "a $mode NAT")"
  start "stun-$mode" stun $mode $P
  TRIVOX_STUN=$STUN run
  expect "nat: $mode udp=1" "the probe calls the network $mode"
  expect "answered=2 of 2" "both servers answered"
  [ $mode != open ] && expect "public=203.0.113.7:" "the outside address is the one the servers saw"
  stop
done

echo "-- a NAT-PMP gateway"
start natpmp natpmp
TRIVOX_STUN=none TRIVOX_NATPMP=127.0.0.1 run
expect "router: NAT-PMP 203.0.113.8" "the gateway was found, with its outside address"
expect "mapped: 43210 -> 203.0.113.8:43210 by NAT-PMP" "the gateway forwarded the port"
expect_log natpmp "natpmp: mapped UDP 43210 -> 43210" "the gateway was asked to forward UDP 43210"
expect_log natpmp "natpmp: unmapped UDP 43210" "the port was given back"
stop

echo "-- a UPnP router"
start upnp upnp $((P + 10))
TRIVOX_STUN=none TRIVOX_UPNP="http://127.0.0.1:$((P + 10))/rootDesc.xml" run
expect "router: UPnP 203.0.113.9" "the router was found, with its outside address"
expect "mapped: 43210 -> 203.0.113.9:43210 by UPnP" "the router forwarded the port"
expect_log upnp "upnp: mapped UDP 43210 -> 43210 for 127.0.0.1" "the router was asked to forward UDP 43210 to this device"
expect_log upnp "upnp: unmapped UDP 43210" "the port was given back"
stop

echo "-- no router, no STUN"
TRIVOX_STUN=none run
expect "router: none" "no router found"
expect "mapped: no" "nothing forwarded"

[ $fail -eq 0 ] && echo "nat: all checks passed"
exit $fail
