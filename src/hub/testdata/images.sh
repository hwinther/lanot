#!/bin/sh
# Makes the files for image_test.go: small images for each chip, packed and signed with src/firmware/tools/ota_image.py and
# openssl the way the documentation says. The keys exist in <folder> while this runs, and only there.
#
#   images.sh <src/firmware/tools> <new folder>
set -eu
tool=$1/ota_image.py
release=$1/release.py
mkdir "$2"
cd "$2"

image() {  # <file> <chip> <version> <board> [<project>]
    python3 - "$@" <<'EOF'
import os, struct, sys
file, chip, version, board = sys.argv[1:5]
project = sys.argv[5] if len(sys.argv) > 5 else 'lanot-nodetest' + ('-esp8266' if chip == 'esp8266' else '')
description = struct.pack('<II8s32s32s', 0xabcd5432, 0, b'', version.encode(), project.encode()) + bytes(176)
record = struct.pack('<8s32s', b'LANOTBRD', board.encode()) if board != 'none' else b''
noise = lambda size: bytes(b | 1 for b in os.urandom(size))  # never the magic of a record
if chip == 'esp8266':
    code, constants = noise(3000), bytes(8) + description + record + noise(1000)
    data = struct.pack('<BBBBI', 0xe9, 2, 2, 0x40, 0x40210010)
    for address, segment in (0x40210010, code), (0x40279628, constants):
        data += struct.pack('<II', address, len(segment)) + segment
else:
    number = {'esp32': 0, 'esp32c6': 13, 'esp32s31': 32, 'esp32h2': 16}[chip]
    data = struct.pack('<BBBBIB3sH10s', 0xe9, 1, 2, 0x20, 0x40080000, 0xee, b'', number, b'')
    data += struct.pack('<II', 0x3f400020, 4000) + description + record + noise(4000 - 256 - len(record))
open(file, 'wb').write(data + bytes(-len(data) % 16))
EOF
}
sign() {  # <image> <key> <output>
    python3 "$tool" prepare "$1" "$2.pub.pem" to_sign >/dev/null 2>&1
    openssl dgst -sha256 -sign "$2.pem" -out signature to_sign
    python3 "$tool" attach "$1" to_sign signature "$3" >/dev/null
    python3 "$tool" show "$3" >/dev/null
}

for key in one two; do
    openssl ecparam -name prime256v1 -genkey -noout -out "$key.pem"
    openssl ec -in "$key.pem" -pubout -out "$key.pub.pem" 2>/dev/null
    python3 "$tool" public-key "$key.pub.pem" 2>/dev/null | tr -d '\n' >"$key.hex"
done

for chip in esp32 esp32c6 esp32s31 esp8266; do
    image "$chip.bin" "$chip" v1.3.0 "board-$chip"
    sign "$chip.bin" one "$chip.signed"
    sign "$chip.bin" two "$chip.other_key"
    python3 "$tool" pack "$chip.bin" "$chip.unsigned"
    image old.bin "$chip" v1.2.0-7-gabcdef0 "board-$chip"
    sign old.bin one "$chip.older"
done
# What must not get in
image chip.bin esp32h2 v1.3.0 board-esp32
python3 "$tool" pack chip.bin bad.chip
for project in greenhouse lanot-a/b lanot- lanot-UPPER; do
    image project.bin esp32 v1.3.0 board-esp32 "$project"
    python3 "$tool" pack project.bin "bad.project.$(echo "$project" | tr / _)"
done
for board in . .. .hidden; do  # the tool lets them pass, and they would be parts of a path
    image board.bin esp32 v1.3.0 "$board"
    python3 "$tool" pack board.bin "bad.board.$board"
done
image space.bin esp32 'v1 3' board-esp32
python3 "$tool" pack space.bin bad.version
head -c 1600 /dev/zero >module.bin
python3 "$tool" pack --type module module.bin bad.module
# A release with the files that release.py puts in one
mkdir release
python3 "$release" matrix | python3 -c 'import json, sys
for image in json.load(sys.stdin): print(image["device"], image["target"], image["board"])' >release.txt
while read -r device chip board; do
    project=lanot-$device
    if [ "$chip" = esp8266 ]; then project=$project-esp8266; fi
    image image.bin "$chip" v1.3.0 "$board" "$project"
    sign image.bin one "release/lanot-$device-$chip-$board.ota.bin"
    cp image.bin "release/lanot-$device-$chip-$board.full.bin"
done <release.txt
echo MicroPython >release/NODEMCU32S-v1.29.0.bin
echo checksums >release/SHA256SUMS
rm ./*.pem ./*.bin to_sign signature
