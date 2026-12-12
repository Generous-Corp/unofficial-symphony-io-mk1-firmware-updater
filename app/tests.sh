#!/bin/zsh
# 1. Compiles the core with the tests and runs them (state machine against DemoBackend, the
#    appearance setting). No window, no USB.
# 2. Builds both configurations of the app and checks that the release one contains no demo,
#    snapshot or self-check code and takes no options.
# Exits non-zero on any failure.
set -euo pipefail
cd "$(dirname "$0")"
WORK_DIR="build/work"
mkdir -p "$WORK_DIR/module-cache"
swiftc -Onone -module-cache-path "$WORK_DIR/module-cache" -target arm64-apple-macosx14.0 -swift-version 5 \
  -D DEMO -module-name UpdaterTests Sources/Core/*.swift Tests/main.swift -o "$WORK_DIR/updater-tests"
"$WORK_DIR/updater-tests"

failed=0
ok() { echo "  ok: $1" }
bad() { echo "  FAIL: $1"; failed=1 }

echo "configurations:"
./build.sh >/dev/null && ok "demo configuration builds" || bad "demo configuration builds"
./build.sh release >/dev/null && ok "release configuration builds" || bad "release configuration builds"
DEMO_BIN="build/Symphony IO Firmware Updater.app/Contents/MacOS/SymphonyFirmwareUpdater"
RELEASE_BIN="build/release/Symphony IO Firmware Updater.app/Contents/MacOS/SymphonyFirmwareUpdater"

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

code=0; "$RELEASE_BIN" --demo >/dev/null 2>&1 || code=$?
(( code == 2 )) && ok "release binary refuses --demo (exit 2)" || bad "release binary --demo exit $code, want 2"
code=0; "$RELEASE_BIN" --snapshot "$WORK_DIR/none" >/dev/null 2>&1 || code=$?
(( code == 2 )) && ok "release binary refuses --snapshot (exit 2)" || bad "release binary --snapshot exit $code, want 2"
code=0; "$RELEASE_BIN" --self-check >/dev/null 2>&1 || code=$?
(( code == 2 )) && ok "release binary refuses --self-check (exit 2)" || bad "release binary --self-check exit $code, want 2"
code=0; "$DEMO_BIN" --demo nonsense >/dev/null 2>&1 || code=$?
(( code == 2 )) && ok "demo binary refuses an unknown scenario (exit 2)" || bad "demo binary --demo nonsense exit $code, want 2"
[[ ! -e "build/release/Symphony IO Firmware Updater.app/Contents/Resources/MaestroIcon.icns" || "$(source ./config.sh; echo $APP_ICON)" == maestro ]] \
  && ok "release bundle carries only the chosen icon" || bad "release bundle carries the other icon too"

if (( failed )); then echo "CONFIGURATION CHECKS FAILED"; exit 1; fi
echo "CONFIGURATION CHECKS PASSED"
