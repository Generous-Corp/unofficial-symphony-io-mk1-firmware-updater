#!/bin/zsh
# 1. Compiles the core with the tests and runs them (state machine against DemoBackend, the
#    appearance setting). No window, no USB.
# 2. EngineBackend end to end: the model, the backend and the engine (../engine) against the
#    engine's SIMULATED unit (../sim). The test binary links engine/real_transport_absent.cpp
#    and is checked to link no IOKit, so it cannot reach a USB device. The administrator step
#    and the power assertion are recorders. No window.
# 2a. Tools/helper-control.sh (the root script for Maestro's USB helper) against a fake
#    launchctl, unprivileged (Tests/helper-control-tests.sh).
# 3. Builds both configurations of the app and checks that the release one contains no demo,
#    snapshot, self-check or simulator code, takes no options, and is arm64 only.
# Exits non-zero on any failure.
set -euo pipefail
cd "$(dirname "$0")"
source ./config.sh
WORK_DIR="build/work"
TARGET="arm64-apple-macosx14.0"
mkdir -p "$WORK_DIR/module-cache"
swiftc -Onone -module-cache-path "$WORK_DIR/module-cache" -target "$TARGET" -swift-version 5 \
  -D DEMO -module-name UpdaterTests Sources/Core/*.swift Tests/main.swift -o "$WORK_DIR/updater-tests"
"$WORK_DIR/updater-tests"

echo "helper control script (fake launchctl, unprivileged):"
Tests/helper-control-tests.sh

echo "engine backend (simulated unit):"
Tools/build-engine.sh sim "$PWD/$WORK_DIR/engine-tests"
clang++ -std=c++17 -O2 -target "$TARGET" -I../engine -I../sim Tools/verify-images.cpp ../engine/images.cpp ../sim/sha256.cpp \
  -o "$WORK_DIR/verify-images"
TEST_FIRMWARE="$WORK_DIR/test-firmware"
mkdir -p "$TEST_FIRMWARE"
"$WORK_DIR/verify-images" --list | while IFS= read -r name; do
  if [[ "$name" == UpdateVersionsList.plist ]]; then cp "$FIRMWARE_VERSIONS_LIST" "$TEST_FIRMWARE/$name"
  else cp "$FIRMWARE_IMAGES_DIR/$name" "$TEST_FIRMWARE/$name"; fi
done
"$WORK_DIR/verify-images" "$TEST_FIRMWARE"
swiftc -Onone -module-cache-path "$WORK_DIR/module-cache" -target "$TARGET" -swift-version 5 \
  -module-name EngineTests -import-objc-header ../engine/app_facade.h -Xcc -DSYMFW_FACADE_SIM \
  Sources/Core/*.swift Sources/Engine/*.swift Tests/Engine/main.swift \
  "$WORK_DIR/engine-tests/libsymfw-sim.a" -lc++ -o "$WORK_DIR/updater-engine-tests"
ENGINE_TESTS="$WORK_DIR/updater-engine-tests"
# As the Makefile's engine-link-check: the binary that runs must not be able to reach a unit.
if otool -L "$ENGINE_TESTS" | grep -q 'IOKit.framework'; then echo "FAIL: $ENGINE_TESTS links IOKit"; exit 1; fi
if nm -u "$ENGINE_TESTS" | grep -E '^_IO[A-Z]'; then echo "FAIL: $ENGINE_TESTS imports the IOKit symbols above"; exit 1; fi
echo "  ok: the engine test binary links no IOKit and imports no IOKit symbol"
for file in "$WORK_DIR"/engine-test-logs/*.log(N); do rm -f "$file"; done
"$ENGINE_TESTS" "$PWD/$TEST_FIRMWARE" "$PWD/$WORK_DIR/engine-test-logs"

failed=0
ok() { echo "  ok: $1" }
bad() { echo "  FAIL: $1"; failed=1 }

echo "configurations:"
./build.sh >/dev/null && ok "demo configuration builds" || bad "demo configuration builds"
./build.sh release >/dev/null && ok "release configuration builds" || bad "release configuration builds"
DEMO_BIN="build/Symphony IO MK1 Firmware Updater.app/Contents/MacOS/SymphonyFirmwareUpdater"
RELEASE_BIN="build/release/Symphony IO MK1 Firmware Updater.app/Contents/MacOS/SymphonyFirmwareUpdater"

# Words that only the demo and verification code contains: type names in the symbol table,
# option names and demo texts among the strings.
MARKERS=(DemoBackend DemoScenario SelfCheck Snapshots AlwaysKeyWindow --demo --snapshot --self-check "self-check" "no unit is being touched")
for marker in "${MARKERS[@]}"; do
  demo_hits=$( { nm "$DEMO_BIN" 2>/dev/null; strings -a "$DEMO_BIN"; } | grep -c -F -e "$marker" || true)
  release_hits=$( { nm "$RELEASE_BIN" 2>/dev/null; strings -a "$RELEASE_BIN"; } | grep -c -F -e "$marker" || true)
  # The demo binary is the control: a marker it does not contain proves nothing.
  if (( demo_hits > 0 && release_hits == 0 )); then ok "release binary has no \"$marker\" (demo binary: $demo_hits)"
  else bad "\"$marker\": demo binary $demo_hits, release binary $release_hits (want >0 and 0)"; fi
done

# Simulator code: the engine test binary is the control.
for marker in symfw_session_new_sim SimTransport parseSimConfig MockOwnSoftware; do
  test_hits=$( { nm "$ENGINE_TESTS" 2>/dev/null; strings -a "$ENGINE_TESTS"; } | grep -c -F -e "$marker" || true)
  release_hits=$( { nm "$RELEASE_BIN" 2>/dev/null; strings -a "$RELEASE_BIN"; } | grep -c -F -e "$marker" || true)
  if (( test_hits > 0 && release_hits == 0 )); then ok "release binary has no \"$marker\" (engine test binary: $test_hits)"
  else bad "\"$marker\": engine test binary $test_hits, release binary $release_hits (want >0 and 0)"; fi
done
release_iokit=$(otool -L "$RELEASE_BIN" | grep -c 'IOKit.framework' || true)
(( release_iokit > 0 )) && ok "release binary links the real transport (IOKit)" || bad "release binary does not link IOKit"
RELEASE_APP="build/release/Symphony IO MK1 Firmware Updater.app"
non_arm64=0
while IFS= read -r -d '' file; do
  if file -b "$file" | grep -q 'Mach-O'; then
    archs=$(lipo -archs "$file")
    echo "    lipo -archs ${file#build/release/}: $archs"
    [[ "$archs" == arm64 ]] || non_arm64=1
  fi
done < <(find "$RELEASE_APP" -type f -print0)
(( non_arm64 == 0 )) && ok "every Mach-O in the release bundle is arm64 only" || bad "a Mach-O in the release bundle is not arm64 only"
firmware_count=$(ls "$RELEASE_APP/Contents/Resources/Firmware" | wc -l | tr -d ' ')
"$WORK_DIR/verify-images" "$RELEASE_APP/Contents/Resources/Firmware" >/dev/null && (( firmware_count == 20 )) \
  && ok "release bundle carries the 19 images and the version list, all verified ($firmware_count files)" \
  || bad "release bundle firmware: $firmware_count files or a failed check"

cmp -s ../TERMS.md "$RELEASE_APP/Contents/Resources/TERMS.md" \
  && ok "release bundle carries TERMS.md identical to the repository's" || bad "release bundle TERMS.md missing or different"
cmp -s Tools/helper-control.sh "$RELEASE_APP/Contents/Resources/helper-control.sh" \
  && ok "release bundle carries Tools/helper-control.sh unchanged" || bad "release bundle helper-control.sh missing or different"
code=0; "$RELEASE_BIN" --demo >/dev/null 2>&1 || code=$?
(( code == 2 )) && ok "release binary refuses --demo (exit 2)" || bad "release binary --demo exit $code, want 2"
code=0; "$RELEASE_BIN" --snapshot "$WORK_DIR/none" >/dev/null 2>&1 || code=$?
(( code == 2 )) && ok "release binary refuses --snapshot (exit 2)" || bad "release binary --snapshot exit $code, want 2"
code=0; "$RELEASE_BIN" --self-check >/dev/null 2>&1 || code=$?
(( code == 2 )) && ok "release binary refuses --self-check (exit 2)" || bad "release binary --self-check exit $code, want 2"
code=0; "$DEMO_BIN" --demo nonsense >/dev/null 2>&1 || code=$?
(( code == 2 )) && ok "demo binary refuses an unknown scenario (exit 2)" || bad "demo binary --demo nonsense exit $code, want 2"
[[ ! -e "build/release/Symphony IO MK1 Firmware Updater.app/Contents/Resources/MaestroIcon.icns" || "$(source ./config.sh; echo $APP_ICON)" == maestro ]] \
  && ok "release bundle carries only the chosen icon" || bad "release bundle carries the other icon too"

if (( failed )); then echo "CONFIGURATION CHECKS FAILED"; exit 1; fi
echo "CONFIGURATION CHECKS PASSED"
