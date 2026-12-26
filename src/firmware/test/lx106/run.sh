#!/bin/bash
# Builds and runs the tests, see the Dockerfile. Run from src/firmware.
set -euo pipefail

out="$(mktemp -d)"
flags=(-Os -mlongcalls -ffunction-sections -Wall -Wextra -Werror -DLANOT_NO_SOCKETS
       -Icomponents/prometheus_core/include -Icomponents/prometheus_drivers/include
       -Icomponents/prometheus_local_events/include -Itest)
cflags=("${flags[@]}" -std=gnu11)
cxxflags=("${flags[@]}" -std=gnu++17 -fno-exceptions -fno-rtti -fno-threadsafe-statics)

compile() {  # <source>...
  local source
  for source in "$@"; do
    local object="$out/${source//\//_}.o"
    case "$source" in
      *.cpp) xtensa-lx106-elf-g++ "${cxxflags[@]}" -c "$source" -o "$object" ;;
      *) xtensa-lx106-elf-gcc "${cflags[@]}" -c "$source" -o "$object" ;;
    esac
    objects+=("$object")
  done
}

objects=()
compile components/prometheus_core/src/*.c* components/prometheus_drivers/src/*.c test/lx106/startup.S test/lx106/{runtime,threads}.c
common=("${objects[@]}")

failed=0
run() {  # <name> <arguments> <source>...
  local name="$1" arguments="$2"
  shift 2
  objects=()
  compile "$@"
  xtensa-lx106-elf-gcc "${cflags[@]}" "-DTEST_ARGUMENTS=$arguments" -c test/lx106/arguments.c -o "$out/arguments.o"
  xtensa-lx106-elf-g++ -nostdlib -T test/lx106/link.ld -Wl,--gc-sections \
    "${objects[@]}" "$out/arguments.o" "${common[@]}" \
    -Wl,--start-group -lstdc++ -lc -lm -lgcc -Wl,--end-group -o "$out/$name"
  echo "--- $name"
  timeout 300 qemu-system-xtensa -M sim -cpu lx106 -m 8M -nographic -monitor none -semihosting \
    -kernel "$out/$name" </dev/null || { echo "$name failed"; failed=1; }
}

run unit '' test/unit_test.cpp test/c_module.c
run auth '' test/auth_test.cpp
run name '' test/name_test.cpp
run qr '"test/golden/qr.txt"' test/qr_test.cpp
run bus '' test/bus_test.cpp
run drivers '' test/drivers_test.cpp
run local_events '' test/local_events_test.cpp components/prometheus_local_events/src/local_events.cpp
run golden_drivers '"test/golden/drivers.txt"' test/golden_drivers_test.cpp
for tree in localtest nodetest quirks values; do
  run "golden_$tree" "\"$tree\", \"test/golden/$tree.txt\"" test/golden_test.cpp
done
# With the size that the firmware has, see components/prometheus_ota/CMakeLists.txt
ota=components/prometheus_ota
for list in cflags cxxflags; do declare -n flags_of="$list"; flags_of+=(-DLANOT_OTA_MAX_URL=192 "-I$ota/include"); done
run stack '' test/lx106/stack_test.cpp test/lx106/stack_switch.S components/prometheus_local_events/src/local_events.cpp \
  $ota/src/{ota_commands.c,update_rules.cpp,update_source.cpp}
run update_source '' test/ota_test.cpp $ota/src/{ota_commands.c,update_rules.cpp,update_source.cpp}

# Updates, with the mbedTLS of the SDK, configured as for the firmware. The other cryptography in it is not needed
sdk_mbedtls="$IDF_PATH/components/mbedtls/mbedtls_v2"
cflags+=(-DLANOT_TEST_LX106 -DLANOT_OTA_VERIFY_CHUNK=512 -DMBEDTLS_CONFIG_FILE='"mbedtls/esp_config.h"'
         -Icomponents/prometheus_net/include -I"${SDKCONFIG_DIR:?}"
         -isystem "$sdk_mbedtls/port/include" -isystem "$sdk_mbedtls/port/include/esp8266" -isystem "$sdk_mbedtls/mbedtls/include"
         -isystem "$IDF_PATH/components/esp8266/include" -isystem "$IDF_PATH/components/esp_common/include"
         -isystem "$IDF_PATH/components/util/include" -isystem "$IDF_PATH/components/log/include"
         -isystem "$IDF_PATH/components/heap/include" -isystem "$IDF_PATH/components/heap/port/esp8266/include")
cxxflags+=("${cflags[@]:${#flags[@]}+1}")
crypto=()
for name in bignum ecp ecp_curves ecdsa platform platform_util; do
  crypto+=("$sdk_mbedtls/mbedtls/library/$name.c")
done
crypto+=("$sdk_mbedtls"/port/{esp_sha256,esp8266/sha256}.c)
cflags+=(-w)  # not our code
bash test/update_files.sh "$PWD/tools/ota_image.py" "$out/update_files"
run trial '' test/trial_test.cpp $ota/src/{trial,image_check}.cpp
run signed_update "\"$out/update_files\"" test/signed_update_test.cpp test/lx106/heap.c \
  $ota/src/{http_head,image_trailer,signed_update,update_rules}.cpp "${crypto[@]}"
exit "$failed"
