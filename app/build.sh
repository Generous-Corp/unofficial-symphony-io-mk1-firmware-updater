#!/bin/zsh
# Builds the app (arm64) with the Xcode command-line tools.
#
#   ./build.sh            demo-capable build (the default for now):
#                         build/Symphony IO Firmware Updater.app
#                         compiled with -D DEMO: --demo, the Demo menu, --snapshot, --self-check
#   ./build.sh release    release configuration:
#                         build/release/Symphony IO Firmware Updater.app
#                         compiled without DEMO: no DemoBackend, no snapshot or self-check code,
#                         no options; until the engine exists it shows "not connected"
set -euo pipefail
cd "$(dirname "$0")"
source ./config.sh

CONFIGURATION="${1:-demo}"
BUILD_DIR="build"
WORK_DIR="$BUILD_DIR/work"
case "$CONFIGURATION" in
  demo)    APP_DIR="$BUILD_DIR/Symphony IO Firmware Updater.app"; FLAGS=(-D DEMO) ;;
  release) APP_DIR="$BUILD_DIR/release/Symphony IO Firmware Updater.app"; FLAGS=() ;;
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

# 2. The app.
swiftc -O -module-cache-path "$WORK_DIR/module-cache" -target "$TARGET" -swift-version 5 \
  -module-name SymphonyFirmwareUpdater $FLAGS \
  Sources/Core/*.swift Sources/App/*.swift \
  -o "$APP_DIR/Contents/MacOS/$EXECUTABLE"

cat > "$APP_DIR/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleIdentifier</key><string>$BUNDLE_ID</string>
  <key>CFBundleName</key><string>Symphony I/O Firmware Updater</string>
  <key>CFBundleDisplayName</key><string>Symphony I/O Firmware Updater</string>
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
</dict>
</plist>
PLIST
plutil -lint "$APP_DIR/Contents/Info.plist" >/dev/null

echo "Built $APP_DIR ($CONFIGURATION, $(lipo -archs "$APP_DIR/Contents/MacOS/$EXECUTABLE"), version $APP_VERSION ($APP_BUILD), icon $APP_ICON)"
