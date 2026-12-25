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
run qr '"test/golden/qr.txt"' test/qr_test.cpp
run bus '' test/bus_test.cpp
run drivers '' test/drivers_test.cpp
run local_events '' test/local_events_test.cpp components/prometheus_local_events/src/local_events.cpp
run golden_drivers '"test/golden/drivers.txt"' test/golden_drivers_test.cpp
for tree in localtest nodetest quirks values; do
  run "golden_$tree" "\"$tree\", \"test/golden/$tree.txt\"" test/golden_test.cpp
done
run stack '' test/lx106/stack_test.cpp test/lx106/stack_switch.S components/prometheus_local_events/src/local_events.cpp
exit "$failed"
