#!/bin/zsh
# Builds the app (arm64) with the Xcode command-line tools.
#
#   ./build.sh            demo-capable build (the default for now):
#                         build/Symphony IO MK1 Firmware Updater.app
#                         compiled with -D DEMO: --demo, the Demo menu, --snapshot, --self-check
#   ./build.sh release    release configuration:
#                         build/release/Symphony IO MK1 Firmware Updater.app
#                         compiled without DEMO: no DemoBackend, no snapshot or self-check code,
#                         no options
#
# Both link the engine (../engine, real USB transport, no simulator) and carry Apogee's 19
# firmware images and UpdateVersionsList.plist in Contents/Resources/Firmware, copied from
# config.sh's FIRMWARE_IMAGES_DIR and checked against the engine's sha256 table.
# Without --demo both run the engine against a real unit. arm64 only.
#
# Signing: SIGN_IDENTITY (environment) names a Developer ID Application identity; when it is set
# the bundle is signed with it, with the hardened runtime, a secure timestamp and
# Entitlements.plist. Unset: not signed with an identity (only the linker's ad-hoc signature of
# the executable). Notarization is not done here.
set -euo pipefail
cd "$(dirname "$0")"
source ./config.sh

CONFIGURATION="${1:-demo}"
BUILD_DIR="build"
WORK_DIR="$BUILD_DIR/work"
case "$CONFIGURATION" in
  demo)    APP_DIR="$BUILD_DIR/Symphony IO MK1 Firmware Updater.app"; FLAGS=(-D DEMO) ;;
  release) APP_DIR="$BUILD_DIR/release/Symphony IO MK1 Firmware Updater.app"; FLAGS=() ;;
  *) echo "usage: build.sh [demo|release]" >&2; exit 2 ;;
esac
EXECUTABLE="SymphonyFirmwareUpdater"
TARGET="arm64-apple-macosx14.0"

case "$APP_ICON" in
  updater) ICON_NAME="UpdaterIcon" ;;
  maestro) ICON_NAME="MaestroIcon" ;;
  *) echo "config.sh: APP_ICON must be updater or maestro" >&2; exit 2 ;;
esac

mkdir -p "$WORK_DIR/module-cache" "$APP_DIR/Contents/MacOS" "$APP_DIR/Contents/Resources"

# 1. The updater icon, drawn over the Maestro icon.
swiftc -O -module-cache-path "$WORK_DIR/module-cache" -target "$TARGET" -swift-version 5 \
  Tools/make-icon.swift -o "$WORK_DIR/make-icon"
mkdir -p "$WORK_DIR/UpdaterIcon.iconset"
"$WORK_DIR/make-icon" AppIcon.icns "$WORK_DIR/UpdaterIcon.iconset"
iconutil -c icns "$WORK_DIR/UpdaterIcon.iconset" -o "$WORK_DIR/UpdaterIcon.icns"
if [[ "$CONFIGURATION" == demo ]]; then
  # Both candidates, so that the snapshot mode can show them side by side.
  cp "$WORK_DIR/UpdaterIcon.icns" "$APP_DIR/Contents/Resources/UpdaterIcon.icns"
  cp AppIcon.icns "$APP_DIR/Contents/Resources/MaestroIcon.icns"
elif [[ "$APP_ICON" == updater ]]; then
  cp "$WORK_DIR/UpdaterIcon.icns" "$APP_DIR/Contents/Resources/UpdaterIcon.icns"
else
  cp AppIcon.icns "$APP_DIR/Contents/Resources/MaestroIcon.icns"
fi

# 2. The engine, as a static library with the real transport and no simulator.
Tools/build-engine.sh app "$PWD/$WORK_DIR/engine"

# 3. The firmware images: only the files of the engine's table, each checked against it.
clang++ -std=c++17 -O2 -target "$TARGET" -I../engine -I../sim Tools/verify-images.cpp ../engine/images.cpp ../sim/sha256.cpp \
  -o "$WORK_DIR/verify-images"
FIRMWARE_OUT="$APP_DIR/Contents/Resources/Firmware"
mkdir -p "$FIRMWARE_OUT"
for file in "$FIRMWARE_OUT"/*(N); do rm -f "$file"; done
"$WORK_DIR/verify-images" --list | while IFS= read -r name; do
  if [[ "$name" == UpdateVersionsList.plist ]]; then source_file="$FIRMWARE_VERSIONS_LIST"; else source_file="$FIRMWARE_IMAGES_DIR/$name"; fi
  [[ -f "$source_file" ]] || { echo "build.sh: missing $source_file" >&2; exit 1; }
  cp "$source_file" "$FIRMWARE_OUT/$name"
done
"$WORK_DIR/verify-images" "$FIRMWARE_OUT" >/dev/null || { echo "build.sh: the firmware images failed the check" >&2; exit 1; }
# The root script that stops and starts Maestro's USB helper (run from the administrator prompt).
install -m 755 Tools/helper-control.sh "$APP_DIR/Contents/Resources/helper-control.sh"
# The Terms of Use, from the repository's TERMS.md (the only copy). Its "Effective date:" line is
# the version the user agrees to.
grep -q '^Effective date: ..*' ../TERMS.md || { echo "build.sh: ../TERMS.md has no 'Effective date:' line" >&2; exit 1; }
install -m 644 ../TERMS.md "$APP_DIR/Contents/Resources/TERMS.md"

# 4. The app.
swiftc -O -module-cache-path "$WORK_DIR/module-cache" -target "$TARGET" -swift-version 5 \
  -module-name SymphonyFirmwareUpdater $FLAGS \
  -import-objc-header ../engine/app_facade.h \
  Sources/Core/*.swift Sources/Engine/*.swift Sources/App/*.swift \
  "$WORK_DIR/engine/libsymfw-app.a" -lc++ -framework IOKit -framework CoreFoundation \
  -o "$APP_DIR/Contents/MacOS/$EXECUTABLE"

cat > "$APP_DIR/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleIdentifier</key><string>$BUNDLE_ID</string>
  <key>CFBundleName</key><string>Symphony I/O MK1 Firmware Updater</string>
  <key>CFBundleDisplayName</key><string>Symphony I/O MK1 Firmware Updater</string>
  <key>CFBundleExecutable</key><string>$EXECUTABLE</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
  <key>CFBundleIconFile</key><string>$ICON_NAME</string>
  <key>CFBundleShortVersionString</key><string>$APP_VERSION</string>
  <key>CFBundleVersion</key><string>$APP_BUILD</string>
  <key>LSMinimumSystemVersion</key><string>14.0</string>
  <key>LSApplicationCategoryType</key><string>public.app-category.utilities</string>
  <key>NSHighResolutionCapable</key><true/>
  <key>NSPrincipalClass</key><string>NSApplication</string>
  <key>NSHumanReadableCopyright</key><string>Unofficial. Not made or supported by Apogee.</string>
  <key>NSAppleEventsUsageDescription</key><string>The updater asks for an administrator password once to stop the Maestro USB helper during the update and to start it again afterwards.</string>
</dict>
</plist>
PLIST
plutil -lint "$APP_DIR/Contents/Info.plist" >/dev/null
plutil -lint Entitlements.plist >/dev/null

# 5. Signing (optional): the whole bundle, last, so that the images and Info.plist are sealed.
SIGNED="not signed with an identity"
if [[ -n "${SIGN_IDENTITY:-}" ]]; then
  codesign --force --options runtime --timestamp --entitlements Entitlements.plist \
    --sign "$SIGN_IDENTITY" "$APP_DIR"
  codesign --verify --strict --deep "$APP_DIR"
  SIGNED="signed by $SIGN_IDENTITY, hardened runtime"
fi

echo "Built $APP_DIR ($CONFIGURATION, $(lipo -archs "$APP_DIR/Contents/MacOS/$EXECUTABLE"), version $APP_VERSION ($APP_BUILD), icon $APP_ICON, $(ls "$FIRMWARE_OUT" | wc -l | tr -d ' ') firmware files verified, $SIGNED)"
