#!/bin/sh
# Packs and signs files with tools/ota_image.py and openssl, the way the documentation says, and has
# image_trailer_test check them. The keys exist for the duration of this test.
set -eu
test_program=$1
tool=$2
keys=$3
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
cd "$dir"

ota_image() { python3 "$tool" "$@"; }
must_fail() {
    if "$@" 2>error.txt; then
        echo "should have failed: $*"
        exit 1
    fi
    if grep Traceback error.txt; then exit 1; fi
}

# An image starts with 0xe9, has a length that is a multiple of 16, and a record with its board: 40 bytes
{ printf '\351'; head -c 2039 /dev/urandom; printf 'LANOTBRDtest-board'; head -c 22 /dev/zero; head -c 2032 /dev/urandom; } >app.bin
{ printf '\351'; head -c 4111 /dev/urandom; } >no_board.bin
head -c 1001 /dev/urandom >module.bin
for key in one two; do
    openssl ecparam -name prime256v1 -genkey -noout -out "$key.pem"
    openssl ec -in "$key.pem" -pubout -out "$key.pub.pem" 2>/dev/null
    ota_image public-key "$key.pub.pem" >"$key.hex" 2>/dev/null
done

ota_image pack app.bin unsigned.ota
ota_image pack --type module module.bin module.ota
# Signing something that is packed already replaces the trailer
ota_image prepare unsigned.ota one.pub.pem to_sign
openssl dgst -sha256 -sign one.pem -out signature to_sign
ota_image attach app.bin to_sign signature signed.ota
ota_image prepare --type module module.bin two.pub.pem to_sign_module
openssl dgst -sha256 -sign two.pem -out signature_module to_sign_module
ota_image attach module.bin to_sign_module signature_module module_signed.ota
for file in unsigned.ota module.ota signed.ota module_signed.ota; do ota_image show "$file" >/dev/null; done

test "$(ota_image prepare app.bin one.pub.pem to_sign)" = 'board test-board'
ota_image show signed.ota | grep -q '^board  *test-board$'

ota_image verify signed.ota one.pub.pem >/dev/null 2>&1
ota_image verify signed.ota two.pub.pem one.pub.pem 2>/dev/null | grep -q '^signed with one.pub.pem$'
ota_image verify module_signed.ota two.pub.pem >/dev/null 2>&1
must_fail ota_image verify signed.ota two.pub.pem
grep -q 'signed with another key' error.txt
must_fail ota_image verify unsigned.ota one.pub.pem
grep -q 'not signed' error.txt
must_fail ota_image verify app.bin one.pub.pem
must_fail ota_image verify signed.ota one.pem           # never takes a private key
# The signature is 64 bytes before the last 16
python3 - <<'EOF'
data = bytearray(open('signed.ota', 'rb').read())
data[-20] ^= 1
open('wrong_signature.ota', 'wb').write(data)
EOF
must_fail ota_image verify wrong_signature.ota one.pub.pem
grep -q 'the signature is wrong' error.txt
# DER needs another length now and then
for _ in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do
    openssl dgst -sha256 -sign one.pem -out signature to_sign
    ota_image attach app.bin to_sign signature again.ota >/dev/null
    ota_image verify again.ota one.pub.pem >/dev/null 2>&1
done

must_fail ota_image pack module.bin out.ota             # not an app
must_fail ota_image pack no_board.bin out.ota
must_fail ota_image prepare no_board.bin one.pub.pem out
must_fail ota_image attach app.bin to_sign signature .  # it has no project name to make a file name of
must_fail ota_image prepare app.bin one.pem out         # never takes a private key
must_fail ota_image attach module.bin to_sign signature out.ota
must_fail ota_image attach app.bin to_sign to_sign out.ota
must_fail ota_image show app.bin
# Not one of the random bytes, which may already be what it is changed to
LC_ALL=C sed 's/LANOTBRDtest/LANOTBRDbest/' unsigned.ota >changed.ota
must_fail ota_image show changed.ota

# The keys that every image gets
for key in "$keys"/*.pub.pem; do
    if [ -e "$key" ]; then ota_image public-key "$key" >/dev/null; fi
done

"$test_program" "$dir"
