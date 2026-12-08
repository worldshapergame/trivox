#!/bin/sh
# Checks that an APK is signed with the key in a debug keystore (password "android"). CI keeps one key for the test
# builds: an APK signed with any other key does not install over the build before it.
# Usage: tools/check_signing.sh <keystore> <apk>
set -eu
[ $# -eq 2 ] || { echo "usage: $0 <keystore> <apk>" >&2; exit 2; }
ks=$1
apk=$2

# the first SHA-256 fingerprint in keytool's output (32 bytes in hex with colons between them), as plain hex
fingerprint() { grep -oE '([0-9A-Fa-f]{2}:){31}[0-9A-Fa-f]{2}' | head -n 1 | tr -d ':' | tr 'A-F' 'a-f'; }

want=$(keytool -list -v -keystore "$ks" -storepass android 2>/dev/null | fingerprint || true)
[ -n "$want" ] || { echo "$ks is not a keystore with the password \"android\"." >&2; exit 1; }

got=$(keytool -printcert -jarfile "$apk" 2>/dev/null | fingerprint || true)
if [ -z "$got" ]; then
    # No JAR signature: an app for Android 7 and later only carries the newer kinds, which apksigner reads.
    sdk=${ANDROID_SDK_ROOT:-${ANDROID_HOME:-}}
    tool=$(ls "$sdk"/build-tools/*/apksigner 2>/dev/null | sort -V | tail -n 1 || true)
    [ -n "$tool" ] || { echo "$apk carries no certificate that keytool can read, and there is no apksigner." >&2; exit 1; }
    got=$("$tool" verify --print-certs "$apk" | grep -i 'certificate SHA-256 digest' | grep -oE '[0-9a-f]{64}' | head -n 1 || true)
fi

echo "the kept key: $want"
echo "the APK:      $got"
if [ "$want" != "$got" ]; then
    echo "The APK is not signed with the kept key: it would not install over the build before it." >&2
    exit 1
fi
