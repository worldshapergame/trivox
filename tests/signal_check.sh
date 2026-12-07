#!/usr/bin/env bash
# Signalling through local servers, the way players use the public ones, with certificates checked for real:
#  - a Nostr relay over TLS, and one that makes clients identify themselves first (NIP-42);
#  - an MQTT broker over TLS, and one on plain TCP;
#  - refused: a relay whose certificate comes from an authority nobody trusts, and one whose certificate is for
#    another name.
# usage: tests/signal_check.sh BUILD/trivox_tests WORKDIR      (needs python3 and openssl)
set -u
BIN=$(realpath "$1")
W=$(realpath -m "$2")
HERE=$(cd "$(dirname "$0")" && pwd)
rm -rf "$W"
mkdir -p "$W"
"$HERE/make_test_ca.sh" "$W/ca" || exit 1
python3 "$HERE/nostr_relay.py" --selftest || exit 1
P=${SIGNAL_PORT:-17440}
python3 "$HERE/nostr_relay.py" $P "$W/ca/server.pem" "$W/ca/server.key" > "$W/relay.log" 2>&1 &
PIDS="$!"
python3 "$HERE/nostr_relay.py" $((P + 1)) "$W/ca/server.pem" "$W/ca/server.key" --auth > "$W/relay-auth.log" 2>&1 &
PIDS="$PIDS $!"
python3 "$HERE/nostr_relay.py" $((P + 2)) "$W/ca/other.pem" "$W/ca/other.key" > "$W/relay-untrusted.log" 2>&1 &
PIDS="$PIDS $!"
python3 "$HERE/nostr_relay.py" $((P + 3)) "$W/ca/wrongname.pem" "$W/ca/wrongname.key" > "$W/relay-wrongname.log" 2>&1 &
PIDS="$PIDS $!"
python3 "$HERE/mqtt_broker.py" $((P + 4)) --tls "$W/ca/server.pem" "$W/ca/server.key" > "$W/broker-tls.log" 2>&1 &
PIDS="$PIDS $!"
python3 "$HERE/mqtt_broker.py" $((P + 5)) > "$W/broker.log" 2>&1 &
PIDS="$PIDS $!"
# a server that takes connections and then says nothing, like one behind a firewall that drops its replies
python3 -c "
import socket, time
s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(('127.0.0.1', $((P + 6)))); s.listen(16); held = []
while True: held.append(s.accept()[0])
" > /dev/null 2>&1 &
PIDS="$PIDS $!"
trap 'kill $PIDS 2>/dev/null' EXIT
sleep 1
export SSL_CERT_FILE="$W/ca/ca.pem"
fail=0
check() {  # check WANT NOSTR MQTT WHAT
  out=$(TRIVOX_NOSTR=$2 TRIVOX_MQTT=$3 timeout 60 "$BIN" --net 2>&1)
  got=$?
  echo "$out" | sed 's/^/    /'
  if [ "$1" = ok ] && [ $got -ne 0 ]; then echo "FAILED: $4"; fail=1; fi
  if [ "$1" = refused ] && { [ $got -eq 0 ] || ! echo "$out" | grep -q "certificate not trusted"; }; then
    echo "FAILED: $4"; fail=1
  fi
  # errors that mean Mbed TLS itself went wrong (as when it was built without thread safety and two connections
  # raced): never acceptable, even when a retry then worked
  if echo "$out" | grep -q "bug in the library\|Generic error"; then echo "FAILED: $4 (Mbed TLS errors)"; fail=1; fi
}
echo "-- a relay over TLS, and one that asks clients to identify themselves first"
check ok "wss://localhost:$P,wss://localhost:$((P + 1))" none "notes through both relays"
grep -q "identified" "$W/relay-auth.log" || { echo "FAILED: the client identified itself (NIP-42)"; fail=1; }
echo "-- brokers over TLS and plain TCP"
check ok none "mqtts://localhost:$((P + 4)),127.0.0.1:$((P + 5))" "notes through both brokers"
echo "-- a certificate from an authority nobody trusts"
check refused "wss://localhost:$((P + 2))" none "the untrusted certificate was refused"
echo "-- a trusted certificate for another name"
check refused "wss://localhost:$((P + 3))" none "the certificate for another name was refused"
echo "-- a broker's certificate from an authority nobody trusts"
SSL_CERT_FILE="$W/ca/other.pem" check refused none "mqtts://localhost:$((P + 4))" "the broker's certificate was refused"
echo "-- stopping while the servers say nothing"
out=$(TRIVOX_NOSTR="wss://127.0.0.1:$((P + 6))" TRIVOX_MQTT="mqtts://127.0.0.1:$((P + 6)),10.255.255.1:1883" timeout 60 "$BIN" --stop 2>&1)
got=$?
echo "$out" | sed 's/^/    /'
[ $got -eq 0 ] || { echo "FAILED: signalling stopped at once"; fail=1; }
if echo "$out" | grep -q "bug in the library\|Generic error"; then echo "FAILED: no Mbed TLS errors while stopping"; fail=1; fi
grep -q "refused" "$W/relay.log" && { echo "FAILED: the relay refused a note:"; grep refused "$W/relay.log"; fail=1; }
[ $fail -eq 0 ] && echo "signalling: all checks passed"
exit $fail
