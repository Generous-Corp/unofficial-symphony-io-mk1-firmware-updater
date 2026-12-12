#!/bin/bash
# Tests of Tools/helper-control.sh, unprivileged, against a fake launchctl that keeps
# job state in files. The fake runs the watcher job from the ProgramArguments of the
# plist that the script wrote, with stdin from /dev/null, in its own session, so the
# watcher is exercised the way launchd would start it (apart from root and launchd).
set -u
cd "$(dirname "$0")/.."
SCRIPT="$PWD/Tools/helper-control.sh"
WORK="$PWD/build/work/helper-control-tests"
mkdir -p "$WORK"

passed=0
failed=0
check() {
  if eval "$1"; then passed=$((passed + 1)); else failed=$((failed + 1)); echo "FAIL [$2]: $1"; fi
}

FAKE="$WORK/fake-launchctl"
cat >"$FAKE" <<'EOF'
#!/bin/bash
# Fake launchctl: state in $FAKE_STATE/<label> files.
s="$FAKE_STATE"
echo "$*" >>"$s/calls"
case "$1" in
print)
  label=${2#system/}
  [ -e "$s/jobs/$label" ] && { echo "$label = { state = running }"; exit 0; }
  echo "Could not find service \"$label\" in domain for system" >&2; exit 113 ;;
bootout)
  label=${2#system/}
  [ -e "$s/jobs/$label" ] || { echo "Boot-out failed: 3: No such process" >&2; exit 3; }
  rm -f "$s/jobs/$label"; exit 0 ;;
bootstrap)
  plist=$3
  label=$(plutil -extract Label raw -o - "$plist" 2>/dev/null) || label=$(basename "$plist" .plist)
  if [ "$label" = com.danielraffel.Maestro.volumeproxy ]; then
    n=$(cat "$s/helper-failures" 2>/dev/null || echo 0)
    if [ "$n" -gt 0 ]; then echo $((n - 1)) >"$s/helper-failures"; echo "Bootstrap failed: 5: Input/output error" >&2; exit 5; fi
    touch "$s/jobs/$label"; exit 0
  fi
  [ -n "${FAKE_WATCHER_FAILS:-}" ] && { echo "Bootstrap failed: 5: Input/output error" >&2; exit 5; }
  [ "$(plutil -extract StandardInPath raw -o - "$plist")" = /dev/null ] || exit 9
  touch "$s/jobs/$label"
  args=()
  i=0
  while a=$(plutil -extract "ProgramArguments.$i" raw -o - "$plist" 2>/dev/null); do args+=("$a"); i=$((i + 1)); done
  out=$(plutil -extract StandardOutPath raw -o - "$plist")
  ( trap '' HUP; exec /usr/bin/env -u FAKE_WATCHER_FAILS "${args[@]}" </dev/null >>"$out" 2>&1 ) &
  echo $! >"$s/watcher-pid"
  exit 0 ;;
esac
echo "fake launchctl: unsupported: $*" >&2
exit 64
EOF
chmod 755 "$FAKE"

# A fresh fake system for each test.
fresh() {
  T="$WORK/$1"
  if [ -d "$T" ]; then
    [ -f "$T/state/watcher-pid" ] && kill "$(cat "$T/state/watcher-pid")" 2>/dev/null
    find "$T" -type f -delete && find "$T" -depth -type d -empty -delete
  fi
  mkdir -p "$T/state/jobs" "$T/root/Library/LaunchDaemons" "$T/tmp"
  touch "$T/root/Library/LaunchDaemons/com.danielraffel.Maestro.volumeproxy.plist"
  export FAKE_STATE="$T/state" SYMFW_LAUNCHCTL="$FAKE" SYMFW_ROOT="$T/root" SYMFW_PAUSE=0
  unset FAKE_WATCHER_FAILS SYMFW_WAIT_LIMIT
  LOG="$T/root/Library/Logs/SymphonyFirmwareUpdater/helper.log"
  WPLIST="$T/root/Library/Application Support/SymphonyFirmwareUpdater/com.danielraffel.SymphonyFirmwareUpdater.helper-watcher.plist"
  HELPER="$T/state/jobs/com.danielraffel.Maestro.volumeproxy"
  WATCHER="$T/state/jobs/com.danielraffel.SymphonyFirmwareUpdater.helper-watcher"
}
# Waits at most 10 s for a shell condition.
wait_for() {
  local i=0
  while ! eval "$1"; do
    [ $i -ge 100 ] && return 1
    sleep 0.1
    i=$((i + 1))
  done
}

# 1. Stop, then the app asks for the restart through the trigger file.
fresh trigger
touch "$HELPER"
sleep 600 &
app=$!
out=$(/bin/sh "$SCRIPT" stop "$app" "$T/tmp/restart-helper" 2>&1)
st=$?
check '[ $st = 0 ]' "stop exits 0 ($out)"
check '[[ "$out" == *"result: stopped"* ]]' "stop reports stopped"
check '[ ! -e "$HELPER" ]' "helper booted out"
check '[ -e "$WATCHER" ]' "watcher job loaded"
check 'plutil -lint "$WPLIST" >/dev/null' "watcher plist is valid"
check '[ "$(plutil -extract AbandonProcessGroup raw -o - "$WPLIST")" = true ]' "watcher abandons its process group"
check '[ -x "$T/root/Library/Application Support/SymphonyFirmwareUpdater/helper-control.sh" ]' "script copied for the watcher"
check 'grep -q "bootstrap system $WPLIST -> exit 0" "$LOG"' "watcher bootstrap logged with exit status"
check 'grep -q "bootout system/com.danielraffel.Maestro.volumeproxy -> exit 0" "$LOG"' "helper bootout logged"
check 'wait_for "grep -q \"watcher: waiting for app pid $app\" \"\$LOG\""' "watcher is running and waiting"
sleep 1.2
check '[ ! -e "$HELPER" ]' "watcher waits while the app runs"
touch "$T/tmp/restart-helper"
check 'wait_for "[ -e \"\$HELPER\" ]"' "trigger starts the helper"
check 'wait_for "grep -q \"watcher: finished\" \"\$LOG\" && [ ! -e \"\$WATCHER\" ]"' "watcher removes its own job"
check 'grep -q "the app asked" "$LOG"' "log says why"
check 'grep -q "bootstrap system /Library/LaunchDaemons/com.danielraffel.Maestro.volumeproxy.plist -> exit 0" "$LOG"' "helper bootstrap logged with exit status"
check '[ ! -e "$WPLIST" ] && [ ! -e "$T/tmp/restart-helper" ]' "plist and trigger removed"
kill $app 2>/dev/null
wait $app 2>/dev/null

# 2. The app's process ends without asking (crash, Quit): the helper still comes back,
#    after two failed bootstraps.
fresh appdies
touch "$HELPER"
echo 2 >"$T/state/helper-failures"
sleep 600 &
app=$!
out=$(/bin/sh "$SCRIPT" stop "$app" "$T/tmp/restart-helper" 2>&1)
check '[[ "$out" == *"result: stopped"* ]]' "stop reports stopped"
check 'wait_for "grep -q \"watcher: waiting\" \"\$LOG\""' "watcher waiting"
kill $app
wait $app 2>/dev/null
check 'wait_for "[ -e \"\$HELPER\" ]"' "helper started after the app ended"
check 'wait_for "grep -q \"watcher: finished\" \"\$LOG\""' "watcher finished"
check 'grep -q "app pid $app ended" "$LOG"' "log says the app ended"
check '[ "$(grep -c "volumeproxy.plist -> exit 5: Bootstrap failed: 5" "$LOG")" = 2 ]' "failed tries logged with launchctl output"
check 'grep -q "is loaded (try 3 of 3)" "$LOG"' "third try loaded"

# 3. The watcher cannot be installed: the helper is left running.
fresh nowatcher
touch "$HELPER"
export FAKE_WATCHER_FAILS=1
out=$(/bin/sh "$SCRIPT" stop $$ "$T/tmp/restart-helper" 2>&1)
st=$?
check '[ $st = 4 ] && [[ "$out" == *"result: watcher-failed"* ]]' "watcher failure reported ($st)"
check '[ -e "$HELPER" ]' "helper not booted out without a watcher"
check '! grep -q "bootout system/com.danielraffel.Maestro.volumeproxy" "$T/state/calls"' "no helper bootout"

# 4. Helper not loaded: nothing stopped, no watcher.
fresh notloaded
out=$(/bin/sh "$SCRIPT" stop $$ "$T/tmp/restart-helper" 2>&1)
check '[[ "$out" == *"result: not-loaded"* ]] && [ ! -e "$WATCHER" ]' "not loaded: no watcher"

# 5. Start directly, failing every time.
fresh startfails
echo 99 >"$T/state/helper-failures"
out=$(/bin/sh "$SCRIPT" start 2>&1)
st=$?
check '[ $st = 1 ] && [[ "$out" == *"result: not-loaded"* ]]' "start failure reported"
check '[ "$(grep -c "bootstrap system" "$T/state/calls")" = 3 ]' "three tries"
check '[[ "$out" == *"NOT loaded after 3 tries"* ]]' "start prints the outcome"

# 6. Start directly, succeeding; and with the job file missing.
fresh startok
out=$(/bin/sh "$SCRIPT" start 2>&1)
check '[ $? = 0 ] && [[ "$out" == *"result: loaded"* ]] && [ -e "$HELPER" ]' "start loads the helper"
rm "$T/root/Library/LaunchDaemons/com.danielraffel.Maestro.volumeproxy.plist"
rm "$HELPER"
out=$(/bin/sh "$SCRIPT" start 2>&1)
check '[ $? = 2 ] && [[ "$out" == *"missing"* ]]' "missing job file reported"

# 7. Arguments refused.
fresh args
touch "$HELPER"
/bin/sh "$SCRIPT" stop '1;x' "$T/tmp/t" >/dev/null 2>&1
check '[ $? = 64 ]' "non-numeric pid refused"
/bin/sh "$SCRIPT" stop $$ "$T/tmp/a b" >/dev/null 2>&1
check '[ $? = 64 ]' "space in trigger refused"
/bin/sh "$SCRIPT" stop $$ 'relative' >/dev/null 2>&1
check '[ $? = 64 ]' "relative trigger refused"
check '[ -e "$HELPER" ] && ! grep -q bootout "$T/state/calls" 2>/dev/null' "nothing touched"

# 8. The watcher's own time limit.
fresh limit
export SYMFW_WAIT_LIMIT=1
/bin/sh "$SCRIPT" watch $$ "$T/tmp/never" >/dev/null 2>&1
check '[ -e "$HELPER" ] && grep -q "the time limit passed" "$LOG"' "time limit starts the helper"

echo "helper-control tests: $passed passed, $failed failed"
[ "$failed" = 0 ]
