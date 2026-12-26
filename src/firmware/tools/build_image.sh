#!/bin/bash
# Builds one image of a release, in the build image of its chip. The workflow release.yml runs it.
#
#   build_image.sh <device> <chip> <board profile> <version> <output folder>
#
# Writes lanot-<device>-<chip>-<board>.full.bin, to write at offset 0 over USB, and .unsigned.bin, the application with the
# trailer for updates and without a signature. The web UI has to be in src/ui/dist.
set -euo pipefail
[ $# = 5 ] || { sed -n '2,8s/^# \{0,1\}//p' "$0"; exit 2; }
device=$1 chip=$2 board=$3 version=$4
mkdir -p "$5"
output=$(realpath "$5")
name=lanot-$device-$chip-$board
cd "$(dirname "$0")/.."
tools=$PWD/tools
web_ui=$(realpath ../ui/dist/index.html.gz)
if [ "$chip" = esp8266 ]; then
    [ "$device" = nodetest ] || { echo "there is no $device for esp8266"; exit 1; }
    cd esp8266
    build=$PWD/build/release-$board
    idf.py -B "$build" -DLANOT_BOARD="$board" -DPROJECT_VER="$version" -DLANOT_WEB_UI="$web_ui" build
    python3 tools/merge_bin.py "$build" "$output/$name.full.bin"
    application=$build/lanot-nodetest-esp8266.bin
else
    build=$PWD/build/release-$device-$chip-$board
    options=()
    [ "$device" = room-sensor ] || options+=(-DLANOT_WEB_UI="$web_ui")  # battery nodes have no servers
    idf.py -B "$build" -DSDKCONFIG="$build/sdkconfig" -DIDF_TARGET="$chip" -DLANOT_DEVICE="$device" -DLANOT_BOARD="$board" \
        -DPROJECT_VER="$version" "${options[@]}" build merge-bin -o "$name.full.bin"
    cp "$build/$name.full.bin" "$output"
    application=$build/lanot-$device.bin
fi
python3 "$tools/ota_image.py" pack "$application" "$output/$name.unsigned.bin"
python3 "$tools/ota_image.py" show "$output/$name.unsigned.bin"
