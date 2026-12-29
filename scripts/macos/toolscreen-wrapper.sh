#!/bin/sh
# Launchers run this as: toolscreen-wrapper <java> <java arguments...>
# It adds Toolscreen to the JVM. When something is wrong, the game starts without Toolscreen.
# The launcher talks to the game through stdin and can pass the login token as an argument: do not read stdin, do not print "$@".

say() { printf '[Toolscreen] %s\n' "$1" >&2; }

if [ "$#" -eq 0 ]; then
  say "Launchers use this file as a wrapper command. Toolscreen.app sets it up."
  exit 64
fi

start_without() {
  say "$1 The game starts without Toolscreen."
  shift
  exec "$@"
}

directory=$(CDPATH='' cd -- "$(dirname -- "$0")" 2>/dev/null && pwd -P) || start_without "Could not find the install folder." "$@"
library="$directory/Toolscreen.dylib"
logger="$directory/liblogger.dylib"

[ "${TOOLSCREEN_DISABLE:-0}" = 1 ] && start_without "TOOLSCREEN_DISABLE is set." "$@"
[ "${1##*/}" = java ] || start_without "The command after the wrapper is not java." "$@"
for file in "$library" "$logger"; do
  [ -r "$file" ] || start_without "$file is missing. Install Toolscreen again." "$@"
done

# Asks the player when there is a newer version, and then replaces the files that are used below. Without a connection it gives up
# after a few seconds.
updater="$directory/Toolscreen.app/Contents/MacOS/Toolscreen"
if [ -x "$updater" ] && [ "${TOOLSCREEN_NO_UPDATE:-0}" != 1 ] && [ ! -e "$directory/no-update-check" ]; then
  "$updater" --before-launch </dev/null >&2 || say "The search for updates did not work."
fi

# "=" would end the path in -agentpath.
case "$library" in *=*) start_without "The install folder has a = in its name." "$@" ;; esac

for argument in "$@"; do
  case "$argument" in
    -agentpath:*Toolscreen.dylib*)
      say "The Java arguments load Toolscreen already."
      exec "$@"
      ;;
  esac
done

minimum=$(cat "$directory/min-macos" 2>/dev/null)
current=$(/usr/bin/sw_vers -productVersion </dev/null 2>/dev/null)
if [ -n "$minimum" ] && [ -n "$current" ] && ! printf '%s %s\n' "$current" "$minimum" |
  awk '{ split($1, a, "."); split($2, b, "."); exit !(a[1] + 0 > b[1] + 0 || (a[1] + 0 == b[1] + 0 && a[2] + 0 >= b[2] + 0)) }'; then
  start_without "Toolscreen needs macOS $minimum or newer, and this is $current." "$@"
fi

for file in "$library" "$logger"; do
  if /usr/bin/xattr -p com.apple.quarantine "$file" </dev/null >/dev/null 2>&1; then
    start_without "macOS has ${file##*/} in quarantine. Install Toolscreen again." "$@"
  fi
done

say "Loading Toolscreen $(cat "$directory/VERSION" 2>/dev/null)"
java=$1
shift
# Java loads them in this order. liblogger records what is loaded into the game, for the moderators of speedrun.com.
exec "$java" "-agentpath:$logger" "-agentpath:$library" "$@"
