#!/bin/sh
# Stops and starts this project's Maestro USB helper (launchd job
# com.danielraffel.Maestro.volumeproxy). Run as root, from the updater's one
# administrator prompt:
#
#   helper-control.sh stop <app-pid> <trigger-file>
#       Installs a watcher as its own transient launchd job, then boots the
#       helper out. The watcher starts the helper again when the trigger file
#       appears or the app's process ends (quit, crash), at most 24 hours later.
#   helper-control.sh watch <app-pid> <trigger-file>
#       The watcher (run by launchd, never by hand).
#   helper-control.sh start
#       Bootstraps the helper now, with retries. Prints what happened.
#
# Why a launchd job: a background process started from the administrator
# prompt belongs to the prompt's process group and session, which end when the
# prompt returns; on the first hardware run that watcher never started the
# helper. A job launchd owns has stdin from /dev/null, no tie to the prompt, and
# survives the app.
#
# Every action, with launchctl's exit status and output, is appended to
# /Library/Logs/SymphonyFirmwareUpdater/helper.log (root-written, world-readable).
# Only this project's helper and the watcher's own job are touched; nothing of
# Apogee's is stopped, unloaded or changed.

set -u
PATH=/usr/bin:/bin:/usr/sbin:/sbin
export PATH

LABEL=com.danielraffel.Maestro.volumeproxy
PLIST=/Library/LaunchDaemons/com.danielraffel.Maestro.volumeproxy.plist
WATCHER=com.danielraffel.SymphonyFirmwareUpdater.helper-watcher
LAUNCHCTL=/bin/launchctl
ROOT=
# At most about 6 s for the watcher (3 tries, 2 s apart, after up to 1 s of polling): the app
# waits 10 s (MaestroHelper.restartWait) before it says the helper did not start.
TRIES=3
PAUSE=2
WAIT_LIMIT=86400
# Test overrides, honoured only when not running as root (app/Tests/helper-control-tests.sh).
if [ "$(id -u)" != 0 ]; then
  LAUNCHCTL=${SYMFW_LAUNCHCTL:-$LAUNCHCTL}
  ROOT=${SYMFW_ROOT:-}
  PAUSE=${SYMFW_PAUSE:-$PAUSE}
  WAIT_LIMIT=${SYMFW_WAIT_LIMIT:-$WAIT_LIMIT}
fi
SUPPORT="$ROOT/Library/Application Support/SymphonyFirmwareUpdater"
LOGDIR="$ROOT/Library/Logs/SymphonyFirmwareUpdater"
LOG="$LOGDIR/helper.log"
WATCHER_PLIST="$SUPPORT/$WATCHER.plist"
COPY="$SUPPORT/helper-control.sh"
ECHO=0

mkdir -p "$LOGDIR" 2>/dev/null && chmod 755 "$LOGDIR" 2>/dev/null

log() {
  line="$(date '+%Y-%m-%d %H:%M:%S') [$$] $*"
  printf '%s\n' "$line" >>"$LOG" 2>/dev/null
  [ "$ECHO" = 1 ] && printf '%s\n' "$*"
  return 0
}

# Runs a command, logs it with its exit status and output (one line).
run() {
  out=$("$@" 2>&1)
  st=$?
  out=$(printf '%s' "$out" | tr '\n' ' ')
  log "$* -> exit $st${out:+: $out}"
  return $st
}

loaded() { "$LAUNCHCTL" print "system/$1" >/dev/null 2>&1; }

start_helper() {
  if [ ! -f "$ROOT$PLIST" ]; then
    log "the helper's job file $PLIST is missing; nothing to start"
    return 2
  fi
  i=1
  while [ "$i" -le "$TRIES" ]; do
    if loaded "$LABEL"; then
      log "helper $LABEL is loaded"
      return 0
    fi
    run "$LAUNCHCTL" bootstrap system "$PLIST"
    if loaded "$LABEL"; then
      log "helper $LABEL is loaded (try $i of $TRIES)"
      return 0
    fi
    [ "$i" -lt "$TRIES" ] && sleep "$PAUSE"
    i=$((i + 1))
  done
  log "helper $LABEL is NOT loaded after $TRIES tries"
  return 1
}

check_args() {
  case "$1" in '' | *[!0-9]*) log "refused: app pid '$1' is not a number"; exit 64 ;; esac
  case "$2" in /*) ;; *) log "refused: trigger '$2' is not an absolute path"; exit 64 ;; esac
  case "$2" in *[!A-Za-z0-9/._-]*) log "refused: trigger '$2' has a character that is not allowed"; exit 64 ;; esac
}

verb=${1:-}
case "$verb" in
stop)
  ECHO=1
  pid=${2:-}
  trigger=${3:-}
  check_args "$pid" "$trigger"
  log "stop: requested by app pid $pid, trigger $trigger"
  if ! loaded "$LABEL"; then
    log "helper $LABEL is not loaded; nothing to stop, no watcher"
    echo "result: not-loaded"
    exit 0
  fi
  # The watcher first: if anything below fails, the helper still comes back.
  mkdir -p "$SUPPORT" && chmod 755 "$SUPPORT"
  if [ "$(id -u)" = 0 ]; then owner="-o root -g wheel"; else owner=; fi
  # shellcheck disable=SC2086
  if ! run install $owner -m 755 "$0" "$COPY"; then echo "result: watcher-failed"; exit 4; fi
  rm -f "$WATCHER_PLIST"
  cat >"$WATCHER_PLIST" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>Label</key><string>$WATCHER</string>
  <key>ProgramArguments</key>
  <array>
    <string>/bin/sh</string>
    <string>$COPY</string>
    <string>watch</string>
    <string>$pid</string>
    <string>$trigger</string>
  </array>
  <key>RunAtLoad</key><true/>
  <key>KeepAlive</key><false/>
  <key>AbandonProcessGroup</key><true/>
  <key>StandardInPath</key><string>/dev/null</string>
  <key>StandardOutPath</key><string>$LOG</string>
  <key>StandardErrorPath</key><string>$LOG</string>
</dict>
</plist>
EOF
  chmod 644 "$WATCHER_PLIST"
  [ "$owner" ] && chown root:wheel "$WATCHER_PLIST"
  loaded "$WATCHER" && run "$LAUNCHCTL" bootout "system/$WATCHER"
  run "$LAUNCHCTL" bootstrap system "$WATCHER_PLIST"
  if ! loaded "$WATCHER"; then
    log "the watcher job did not load; the helper is left running"
    rm -f "$WATCHER_PLIST"
    echo "result: watcher-failed"
    exit 4
  fi
  run "$LAUNCHCTL" bootout "system/$LABEL"
  if loaded "$LABEL"; then
    log "helper $LABEL is still loaded after bootout"
    echo "result: still-loaded"
    exit 3
  fi
  log "helper $LABEL stopped; watcher $WATCHER is waiting"
  echo "result: stopped"
  exit 0
  ;;
watch)
  pid=${2:-}
  trigger=${3:-}
  check_args "$pid" "$trigger"
  log "watcher: waiting for app pid $pid to end or for $trigger"
  n=0
  while kill -0 "$pid" 2>/dev/null && [ ! -e "$trigger" ] && [ "$n" -lt "$WAIT_LIMIT" ]; do
    sleep 1
    n=$((n + 1))
  done
  if [ -e "$trigger" ]; then
    why="the app asked"
  elif [ "$n" -ge "$WAIT_LIMIT" ]; then
    why="the time limit passed"
  else
    why="app pid $pid ended"
  fi
  log "watcher: $why; starting the helper"
  start_helper
  log "watcher: finished (exit $?); removing its own job"
  rm -f "$trigger" "$WATCHER_PLIST"
  # Last: this ends the watcher itself.
  run "$LAUNCHCTL" bootout "system/$WATCHER"
  exit 0
  ;;
start)
  ECHO=1
  log "start: requested"
  start_helper
  st=$?
  if [ "$st" = 0 ]; then echo "result: loaded"; else echo "result: not-loaded"; fi
  exit "$st"
  ;;
*)
  echo "usage: helper-control.sh stop <app-pid> <trigger-file> | watch <app-pid> <trigger-file> | start" >&2
  exit 64
  ;;
esac
