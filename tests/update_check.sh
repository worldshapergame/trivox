#!/usr/bin/env bash
# The game updating itself from a release, against a local HTTPS server standing in for GitHub
# (tests/release_server.py), with certificates checked for real. A copy of the game is put in a folder of its own
# and updated with `trivox --update`; its "new version" is a small script that says which build it is.
#  - no release yet, or one that is not newer: nothing changes;
#  - the newer of the "Latest build" pre-release (every build on main) and the newest proper release is the one taken;
#  - a private repository: refused without a token or with a wrong one, and updated with the one kept in the data
#    folder, which never goes to the host the downloads come from; GitHub's limit on checks is said as such;
#  - refused, and nothing changes: a download that doesn't match the release, one cut short, a missing file, a
#    server whose certificate nobody trusts;
#  - a newer release (sent plainly, in chunks, and until the connection closes): the executable and the files
#    beside it are replaced, nothing is left over, and the new version runs;
#  - a build that was installed but still starts as the old one is not installed again (no endless updates);
#  - with xvfb-run, the game itself: it finds, downloads and installs a release while running, and the title
#    screen offers Restart (WORKDIR/update.png).
# usage: tests/update_check.sh BUILD/trivox WORKDIR      (needs python3 and openssl)
set -u
BIN=$(realpath "$1")
W=$(realpath -m "$2")
HERE=$(cd "$(dirname "$0")" && pwd)
rm -rf "$W"
mkdir -p "$W"
"$HERE/make_test_ca.sh" "$W/ca" || exit 1
P=${UPDATE_PORT:-17460}
REL="$W/releases"
mkdir -p "$REL"
# the API, and the host its downloads are sent on to
python3 "$HERE/release_server.py" $P $((P + 1)) "$W/ca/server.pem" "$W/ca/server.key" "$REL" > "$W/server.log" 2>&1 &
PID=$!
python3 "$HERE/release_server.py" $P $((P + 1)) "$W/ca/server.pem" "$W/ca/server.key" "$REL" files > "$W/files.log" 2>&1 &
PID2=$!
trap 'kill $PID $PID2 2>/dev/null' EXIT
sleep 1
export SSL_CERT_FILE="$W/ca/ca.pem" TRIVOX_UPDATE_URL="https://localhost:$P/api" TRIVOX_UPDATE_BUILD=100
unset TRIVOX_GITHUB_TOKEN
TOKEN=ghp_testToken0123456789abcdefABCDEF
fail=0

# a release TAG of build BUILD: the package, and its update.json (TAG "latest": the "Latest build" pre-release; any
# other is then the newest proper release)
release() {
  local tag=$1 build=$2 d="$W/pkg/trivox-linux-x86_64"
  rm -rf "$W/pkg"
  mkdir -p "$d/licenses" "$REL/$tag"
  printf '#!/bin/sh\necho "new trivox, build %s"\n' "$build" > "$d/trivox"
  chmod 755 "$d/trivox"
  echo "read me, build $build" > "$d/README.md"
  echo "licence, build $build" > "$d/licenses/99-new.txt"
  (cd "$W/pkg" && tar -czf "$REL/$tag/trivox-linux-x86_64.tar.gz" trivox-linux-x86_64)
  python3 "$HERE/../tools/update_manifest.py" --build "$build" --tag "$tag" --out "$REL/$tag/update.json" \
    "$REL/$tag/trivox-linux-x86_64.tar.gz" > /dev/null || exit 1
  [ "$tag" = latest ] || echo "$tag" > "$REL/newest"
}
# the game as a player has it: unpacked, with its read-me and licences beside it
fresh_copy() {
  rm -rf "$W/game" "$W/data"
  mkdir -p "$W/game/licenses"
  cp "$BIN" "$W/game/trivox"
  echo "old read-me" > "$W/game/README.md"
}
# expect WANT(ok|failed) WHAT [TEXT]: one `trivox --update`, its exit code, and a line it must print
expect() {
  out=$("$W/game/trivox" --update --data "$W/data" 2>&1)
  got=$?
  echo "$out" | sed 's/^/    /'
  if [ "$1" = ok ] && [ $got -ne 0 ]; then echo "FAILED: $2 (exit $got)"; fail=1; fi
  if [ "$1" = failed ] && [ $got -eq 0 ]; then echo "FAILED: $2 (it said it worked)"; fail=1; fi
  if [ -n "${3:-}" ] && ! echo "$out" | grep -q "$3"; then echo "FAILED: $2 (no \"$3\")"; fail=1; fi
}
unchanged() {
  cmp -s "$BIN" "$W/game/trivox" || { echo "FAILED: $1 (the game was changed)"; fail=1; }
  [ "$(cat "$W/game/README.md")" = "old read-me" ] || { echo "FAILED: $1 (the read-me was changed)"; fail=1; }
  ls "$W/game" | grep -q '\.new$\|\.part$\|update-check' && { echo "FAILED: $1 (files left over)"; fail=1; }
}

echo "-- no release yet"
fresh_copy
expect ok "no release is not an error" "No release"
unchanged "no release"

echo "-- the newest release is this build"
release v1.0.0 100
expect ok "up to date" "Up to date"
unchanged "up to date"

echo "-- a download that doesn't match the release"
release v1.0.1 101
printf 'x' | dd of="$REL/v1.0.1/trivox-linux-x86_64.tar.gz" bs=1 seek=100 conv=notrunc status=none
expect failed "a damaged download was refused" "did not match"
unchanged "damaged download"

echo "-- a download longer than the release says"
release v1.0.1 101
printf 'x' >> "$REL/v1.0.1/trivox-linux-x86_64.tar.gz"
expect failed "a longer download was refused" "did not match"
unchanged "longer download"

echo "-- a download cut short"
release v1.0.1 101
echo truncate > "$REL/behavior"
expect failed "a download cut short was refused" "cut short"
unchanged "cut short"
rm -f "$REL/behavior"

echo "-- a release without this platform's file in place"
rm "$REL/v1.0.1/trivox-linux-x86_64.tar.gz"
expect failed "a missing file" "in its release yet"
unchanged "missing file"

echo "-- a server whose certificate nobody trusts"
release v1.0.1 101
SSL_CERT_FILE="$W/ca/other.pem" expect failed "the untrusted server was refused" "certificate"
unchanged "untrusted server"

for how in chunked close plain; do
  echo "-- a newer release, sent $how"
  fresh_copy
  echo "$how" > "$REL/behavior"
  expect ok "updated ($how)" "installed"
  [ "$("$W/game/trivox")" = "new trivox, build 101" ] || { echo "FAILED: the new version runs ($how)"; fail=1; }
  [ -x "$W/game/trivox" ] || { echo "FAILED: the new version is executable ($how)"; fail=1; }
  [ "$(cat "$W/game/README.md")" = "read me, build 101" ] || { echo "FAILED: the read-me was updated ($how)"; fail=1; }
  [ -f "$W/game/licenses/99-new.txt" ] || { echo "FAILED: the new licence came too ($how)"; fail=1; }
  ls "$W/game" | grep -q '\.new$\|\.part$\|update-check' && { echo "FAILED: files left over ($how)"; fail=1; }
done
rm -f "$REL/behavior"

echo "-- only the executable, when it is not in the package's folder"
fresh_copy
rm -rf "$W/game/licenses"
expect ok "updated alone" "installed"
[ "$("$W/game/trivox")" = "new trivox, build 101" ] || { echo "FAILED: the new version runs (alone)"; fail=1; }
[ "$(cat "$W/game/README.md")" = "old read-me" ] || { echo "FAILED: a file beside it was changed (alone)"; fail=1; }

echo "-- a build that was installed but starts as the old one is not installed again"
cp "$BIN" "$W/game/trivox"
expect ok "not installed again" "not installed again"
cmp -s "$BIN" "$W/game/trivox" || { echo "FAILED: build 101 was installed again"; fail=1; }

echo "-- the Latest build (every build on main), when it is newer than the newest release"
fresh_copy
release latest 103
expect ok "updated to the latest build" "installed"
[ "$("$W/game/trivox")" = "new trivox, build 103" ] || { echo "FAILED: the latest build is in place"; fail=1; }

echo "-- the newest release, when it is newer than the Latest build"
fresh_copy
release v1.0.2 104
expect ok "updated to the newest release" "installed"
[ "$("$W/game/trivox")" = "new trivox, build 104" ] || { echo "FAILED: the newest release is in place"; fail=1; }
rm -rf "$REL/latest"

echo "-- a private repository, without a token"
fresh_copy
echo "$TOKEN" > "$REL/token"
expect failed "refused without a token" "repository is private"
unchanged "no token"

echo "-- a private repository, with a wrong token"
TRIVOX_GITHUB_TOKEN=ghp_wrongToken0123456789abcdefABCD expect failed "a wrong token" "refused the token"
unchanged "wrong token"

echo "-- a private repository, with the token kept in the data folder (the files' host refuses any token)"
mkdir -p "$W/data"
printf '%s\n' "$TOKEN" > "$W/data/github-token"
expect ok "updated with the kept token" "installed"
[ "$("$W/game/trivox")" = "new trivox, build 104" ] || { echo "FAILED: the update came with the token"; fail=1; }
grep -q "/files/.*\" 200" "$W/files.log" || { echo "FAILED: the download came from the files' host"; fail=1; }
rm -f "$REL/token"

echo "-- GitHub's limit on checks"
fresh_copy
touch "$REL/ratelimit"
expect failed "the limit is said as such" "limits checks"
unchanged "limit"
rm -f "$REL/ratelimit"

if [ "$(id -u)" != 0 ]; then  # (root may write anywhere)
  echo "-- a folder this copy may not write"
  fresh_copy
  chmod a-w "$W/game"
  expect failed "a folder it can't write" "can't be written"
  chmod u+w "$W/game"
  unchanged "folder it can't write"
fi

if command -v xvfb-run > /dev/null; then
  echo "-- the game finds, downloads and installs a release while it runs"
  fresh_copy
  release v1.1.0 102
  printf 'screen title\nupdate\nwaitupdate 60\nwait 5\nshot update.png\nquit\n' > "$W/update.txt"
  LIBGL_ALWAYS_SOFTWARE=1 timeout 300 xvfb-run -a -s "-screen 0 1280x720x24" "$W/game/trivox" --test "$W/update.txt" \
    --data "$W/data" --shots "$W" > "$W/game.log" 2>&1
  got=$?
  grep "\[update\]\|\[test\] update" "$W/game.log" | sed 's/^/    /'
  [ $got -eq 0 ] || { echo "FAILED: the game's test run (exit $got)"; tail -20 "$W/game.log"; fail=1; }
  grep -q "\[test\] update: state 5, release v1.1.0" "$W/game.log" || { echo "FAILED: the game installed the release"; fail=1; }
  [ "$("$W/game/trivox")" = "new trivox, build 102" ] || { echo "FAILED: the new version is in place (game)"; fail=1; }
  [ -f "$W/update.png" ] || { echo "FAILED: the title screen's picture"; fail=1; }
fi

[ $fail -eq 0 ] && echo "updates: all checks passed"
exit $fail
