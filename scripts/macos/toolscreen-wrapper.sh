#!/bin/sh
# Launchers run this as: toolscreen-wrapper <java> <java arguments...>
# It runs prelaunch.txt and adds Toolscreen to the JVM. A failed pre-launch command stops the game.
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

# Keep the game's folder and the launcher's stdin for Java. Each line gets a fresh shell in the instance folder.
run_prelaunch() (
  instance=${INST_DIR:-}
  if [ ! -d "$instance" ]; then
    # As in install.sh, an instance itself can be named minecraft.
    instance=$(pwd -P) || exit 1
    parent=${instance%/*}
    case "${instance##*/}" in
      [Mm]inecraft|.[Mm]inecraft)
        if [ ! -f instance.cfg ] && [ ! -f instance.json ] &&
           { [ "${parent##*/}" != profiles ] || [ -f ../instance.cfg ] || [ -f ../instance.json ]; }; then
          instance=$parent
        fi
        ;;
    esac
  fi
  file="$instance/prelaunch.txt"
  [ -f "$file" ] && [ -s "$file" ] || exit 0
  CDPATH='' cd -- "$instance" || exit 1
  bom=$(printf '\357\273\277')
  number=0
  while IFS= read -r line || [ -n "$line" ]; do
    number=$((number + 1))
    if [ "$number" = 1 ]; then line=${line#"$bom"}; fi
    line=${line#"${line%%[![:space:]]*}"}
    line=${line%"${line##*[![:space:]]}"}
    case "$line" in ''|'#'*|';'*|'//'*) continue ;; esac
    /bin/sh -c -- "$line" </dev/null >&2 || {
      say "prelaunch.txt line $number failed with exit code $?. The game does not start."
      exit 1
    }
  done <prelaunch.txt
)

run_prelaunch || exit 1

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

# Damage that Java would not notice until the game uses that part of the file. Whose signature it is does not matter, and none is
# fine too, because you can build Toolscreen yourself.
for file in "$library" "$logger"; do
  problem=$(/usr/bin/codesign --verify "$file" </dev/null 2>&1) && continue
  case "$problem" in
    *"not signed at all"*) ;;
    *) start_without "$file is damaged. Install Toolscreen again." "$@" ;;
  esac
done

# Java ends when it cannot load one of them, and the game with it. So the same Java tries it here without the game.
# Java 8 writes a report of a crash only into a new file, else into the folder of the game.
report="${TMPDIR:-/tmp}/toolscreen-check-$$.log"
rm -f "$report"
answer=$(TOOLSCREEN_CHECK_ONLY=1 "$1" "-XX:ErrorFile=$report" "-agentpath:$logger" "-agentpath:$library" -version </dev/null 2>&1)
rm -f "$report"
case "$answer" in
  *' version "'*) ;;
  *)
    say "$answer"
    start_without "This Java cannot load Toolscreen. Install Toolscreen again." "$@"
    ;;
esac

say "Loading Toolscreen $(cat "$directory/VERSION" 2>/dev/null)"
java=$1
shift
# Java loads them in this order. liblogger records what is loaded into the game, for the moderators of speedrun.com.
exec "$java" "-agentpath:$logger" "-agentpath:$library" "$@"
