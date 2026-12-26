#!/bin/sh
# Makes the files for signed_update_test: images like those for ESP8266, but small, packed and signed with
# tools/ota_image.py and openssl the way the documentation says. The keys exist in <folder> only.
#
#   update_files.sh <tools/ota_image.py> <new folder>
set -eu
tool=$1
mkdir "$2"
cd "$2"

image() {  # <file> <project> <version> <board> <key to build in>...
    python3 - "$@" <<'EOF'
import os, struct, sys
file, project, version, board, *keys = sys.argv[1:]
code = os.urandom(3000)
description = struct.pack('<II8s32s32s', 0xabcd5432, 0, b'', version.encode(), project.encode()) + bytes(176)
# Records with the board: normally one. A list with commas makes several, `none` leaves it out
boards = b''.join(struct.pack('<8s32s', b'LANOTBRD', name.encode()) for name in board.split(',') if name != 'none')
constants = bytes(8) + description + boards + b''.join(bytes.fromhex(open(key + '.hex').read()) for key in keys)
constants += os.urandom(-len(constants) % 4 + 1000)
data = struct.pack('<BBBBI', 0xe9, 2, 2, 0x40, 0x40210010)
for address, segment in (0x40210010, code), (0x40279628, constants):
    data += struct.pack('<II', address, len(segment)) + segment
open(file, 'wb').write(data + bytes(-len(data) % 16))
EOF
}
sign() {  # <image> <key> <output>
    python3 "$tool" prepare "$1" "$2.pub.pem" to_sign >/dev/null 2>warning
    openssl dgst -sha256 -sign "$2.pem" -out signature to_sign
    python3 "$tool" attach "$1" to_sign signature "$3"
    python3 "$tool" show "$3" >/dev/null
    python3 "$tool" verify "$3" "$2.pub.pem" >/dev/null 2>&1
}

for key in one two; do
    openssl ecparam -name prime256v1 -genkey -noout -out "$key.pem"
    openssl ec -in "$key.pem" -pubout -out "$key.pub.pem" 2>/dev/null
    python3 "$tool" public-key "$key.pub.pem" 2>/dev/null | tr -d '\n' >"$key.hex"
done

device=lanot-nodetest-esp8266
board=nodemcu-esp12e
image newer.bin "$device" v1.2.3-5-gabcdef0 "$board" one
sign newer.bin one newer.ota
if [ -s warning ]; then exit 1; fi
sign newer.bin two other_key.ota
grep -q WARNING warning
python3 "$tool" pack newer.bin unsigned.ota
image newest.bin "$device" v1.3.0 "$board"
sign newest.bin one newest.ota
image older.bin "$device" v1.2.2-99-gabcdef0 "$board" one
sign older.bin one older.ota
image same.bin "$device" v1.2.3-4-g1234567 "$board"
sign same.bin one same.ota
# For another board: as long as newer.ota and of the same version, and one with the version that runs already
image board.bin "$device" v1.2.3-5-gabcdef0 lanot-pcb-rev-c one
sign board.bin one board.ota
python3 "$tool" show board.ota | grep -q '^board  *lanot-pcb-rev-c$'
image board_same.bin "$device" v1.2.3-4-g1234567 lanot-pcb-rev-c
sign board_same.bin one board_same.ota
# The file is named after the image if only a folder is given
python3 "$tool" prepare board.bin one.pub.pem to_sign | grep -q 'board lanot-pcb-rev-c$'
openssl dgst -sha256 -sign one.pem -out signature to_sign
test "$(python3 "$tool" attach board.bin to_sign signature .)" = "$device-lanot-pcb-rev-c.ota.bin"
# What the tool does not write, but with a good signature: other names of boards, and the trailer before this one
for made in board_empty board_31 board_32 board_space version_2; do
    python3 -B - "$tool" "$made" <<'EOF'
import os, pathlib, subprocess, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(sys.argv[1])))
import ota_image
made = sys.argv[2]
payload = pathlib.Path('newer.bin').read_bytes()
header = ota_image.make_header(payload, 1, 1, ota_image.key_id_of(ota_image.read_public_key('one.pub.pem')), 64)
assert len(header) == 160
if made == 'version_2':
    header = header[:8] + b'\2' + header[9:128]
else:
    name = {'board_empty': b'', 'board_31': 31 * b'b', 'board_32': 32 * b'b', 'board_space': b'nodemcu esp12e'}[made]
    header = header[:128] + name.ljust(32, b'\0')
signature = subprocess.run(['openssl', 'dgst', '-sha256', '-sign', 'one.pem'], input=header, stdout=subprocess.PIPE,
                           check=True).stdout
pathlib.Path(made + '.ota').write_bytes(ota_image.join(payload, header, ota_image.raw_signature(signature)))
EOF
done
image device.bin lanot-greenhouse-esp8266 v9.0.0 lanot-pcb-rev-c
sign device.bin one device.ota
# For another chip: the description is at offset 32, and the trailer has the first version
{ printf '\351'; head -c 31 /dev/urandom; printf '\062\124\315\253'; head -c 252 /dev/urandom
  printf 'LANOTBRDnodemcu-32s'; head -c 21 /dev/zero; head -c 3768 /dev/urandom; } >chip.bin
sign chip.bin one chip.ota
# Module, signed like an image
head -c 1600 /dev/urandom >module.bin
python3 "$tool" prepare --type module module.bin one.pub.pem to_sign
openssl dgst -sha256 -sign one.pem -out signature to_sign
python3 "$tool" attach module.bin to_sign signature module.ota
# The tool refuses what no device would take
for version in 17f5219 v1.2 v1.2.3-fix0 v1.2.3-fix0-4-g1234567; do
    image bad.bin "$device" "$version" "$board"
    if python3 "$tool" prepare bad.bin one.pub.pem to_sign 2>warning; then exit 1; fi
    grep -q 'no device would take' warning
done
for boards in none '' a-name-with-24-characters 'nodemcu esp12e' nodemcu-esp12e,lanot-pcb-rev-c; do
    image bad.bin "$device" v1.3.0 "$boards"
    if python3 "$tool" prepare bad.bin one.pub.pem to_sign 2>warning; then exit 1; fi
    grep -q 'which board' warning
done
rm ./*.pem
