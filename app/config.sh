# Build settings of the Symphony I/O Firmware Updater app. Sourced by build.sh; the only
# place where the version and the icon choice are defined.

APP_VERSION="0.1.0"
APP_BUILD="1"
BUNDLE_ID="com.danielraffel.SymphonyFirmwareUpdater"

# Which icon the app carries (Finder, Dock, About panel, and the artwork at the left of the
# window): "updater" = the Maestro icon with the green download badge, "maestro" = the plain
# Maestro icon. Both are always in the bundle; this picks one.
APP_ICON="updater"

# Apogee's firmware images, copied into the app's Resources/Firmware at build time from here
# (never committed). The 19 images of the engine's table and the version list; build.sh checks
# every file against the sha256 table in engine/images.cpp and fails the build on any mismatch.
OG_SOURCE="/Users/danielraffel/Code/symphony-maestro/og_source"
FIRMWARE_UPDATER_DIR="$OG_SOURCE/symphonymk1/ext/SymphonyIO/Software/Tools/FirmwareUpdateGUI"
FIRMWARE_IMAGES_DIR="$FIRMWARE_UPDATER_DIR/Updater Bin Files"
FIRMWARE_VERSIONS_LIST="$FIRMWARE_UPDATER_DIR/UpdateVersionsList.plist"
