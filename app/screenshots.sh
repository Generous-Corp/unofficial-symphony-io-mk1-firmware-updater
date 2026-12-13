#!/bin/zsh
# Builds the app and renders every state of the modern window, light and dark, the View menu
# and the icon candidates into build/screenshots. The View menu is opened for a moment to be
# rendered; nothing else is shown on screen. (See Sources/App/Snapshots.swift).
set -euo pipefail
setopt null_glob
cd "$(dirname "$0")"
./build.sh
OUT="build/screenshots"
for dir in "$OUT"/modern/light "$OUT"/modern/dark "$OUT"/icons; do
  for file in "$dir"/*.png; do rm -f "$file"; done
done
"build/Symphony IO MK1 Firmware Updater.app/Contents/MacOS/SymphonyFirmwareUpdater" --snapshot "$OUT"
