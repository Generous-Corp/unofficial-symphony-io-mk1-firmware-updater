# Build settings of the Symphony I/O MK1 Firmware Updater app. Sourced by build.sh; the only
# place where the version and the icon choice are defined.

APP_VERSION="0.1.0"
APP_BUILD="1"
BUNDLE_ID="com.danielraffel.SymphonyFirmwareUpdater"

# Which icon the app carries (Finder, Dock, About panel, and the artwork at the left of the
# window): "updater" = the Maestro icon with the green download badge, "maestro" = the plain
# Maestro icon. Both are always in the bundle; this picks one.
APP_ICON="updater"

# Apogee's firmware images and version list, as shipped in the Symphony I/O Release 5.4c
# installer, kept unchanged in firmware/ at the repo root. build.sh copies them into the app's
# Resources/Firmware and checks each against the engine's sha256 table.
FIRMWARE_IMAGES_DIR="$(cd .. && pwd)/firmware"   # build.sh runs from app/
FIRMWARE_VERSIONS_LIST="$FIRMWARE_IMAGES_DIR/UpdateVersionsList.plist"
