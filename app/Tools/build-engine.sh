#!/bin/zsh
# Compiles the engine (../engine) into a static library for the app or for the app's tests.
#
#   Tools/build-engine.sh app  <out-dir>   real USB transport (IOKit), no simulator:
#                                          <out-dir>/libsymfw-app.a
#   Tools/build-engine.sh sim  <out-dir>   the simulator and engine/real_transport_absent.cpp (no IOKit):
#                                          <out-dir>/libsymfw-sim.a
# The engine's sources are compiled unchanged; engine/app_facade.cpp is the app's C interface.
set -euo pipefail
cd "$(dirname "$0")/../.."
VARIANT="$1"
OUT="$2"
TARGET="arm64-apple-macosx14.0"
CXXFLAGS=(-std=c++17 -Wall -Wextra -Wpedantic -O2 -target "$TARGET" -Isim -Iengine)
COMMON=(engine/log.cpp engine/images.cpp engine/decide.cpp engine/guard.cpp engine/engine.cpp engine/host_inspect.cpp
        sim/sha256.cpp)
case "$VARIANT" in
  app) SOURCES=("${COMMON[@]}" engine/real_transport.cpp engine/app_facade.cpp); DEFINES=() ;;
  sim) SOURCES=("${COMMON[@]}" engine/real_transport_absent.cpp engine/sim_transport.cpp engine/app_facade.cpp
                sim/images.cpp sim/at45.cpp sim/bootflash.cpp sim/sim.cpp); DEFINES=(-DSYMFW_FACADE_SIM) ;;
  *) echo "usage: build-engine.sh app|sim <out-dir>" >&2; exit 2 ;;
esac
mkdir -p "$OUT/obj-$VARIANT"
OBJECTS=()
pids=()
for src in "${SOURCES[@]}"; do
  obj="$OUT/obj-$VARIANT/${${src//\//_}%.cpp}.o"
  OBJECTS+=("$obj")
  if [[ ! -f "$obj" || "$src" -nt "$obj" || -n "$(find engine sim -name '*.hpp' -newer "$obj" -print -quit)" || engine/app_facade.h -nt "$obj" ]]; then
    clang++ "${CXXFLAGS[@]}" "${DEFINES[@]}" -c "$src" -o "$obj" &
    pids+=($!)
  fi
done
for pid in "${pids[@]}"; do wait "$pid"; done
rm -f "$OUT/libsymfw-$VARIANT.a"
ar rcs "$OUT/libsymfw-$VARIANT.a" "${OBJECTS[@]}"
