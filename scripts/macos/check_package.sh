#!/bin/bash
# Checks a package of build-macos.sh, and that Toolscreen loads into Java without a game.
#   bash check_package.sh <unpacked package folder> <java home>...
set -euo pipefail

fail() {
  printf 'FAILED: %s\n' "$1" >&2
  exit 1
}

[[ $# -ge 2 ]] || fail "Usage: check_package.sh <unpacked package folder> <java home>..."
app="$(cd "$1/Toolscreen.app" && pwd -P)"
files="$app/Contents/Resources/files"
shift

codesign --verify --strict "$app" || fail "The signature of Toolscreen.app is not valid."
xcrun lipo "$app/Contents/MacOS/Toolscreen" -verify_arch arm64 x86_64 || fail "Toolscreen.app is not universal."
[[ "$(plutil -extract CFBundleShortVersionString raw "$app/Contents/Info.plist")" == "$(cat "$files/VERSION")" ]] ||
  fail "Toolscreen.app and its files have different versions."

for name in Toolscreen liblogger; do
  library="$files/$name.dylib"
  codesign --verify --strict "$library" || fail "The signature of $name.dylib is not valid."
  xcrun lipo "$library" -verify_arch arm64 x86_64 || fail "$name.dylib is not universal."
  # The first line for each architecture is the library's own name.
  if xcrun otool -L "$library" | grep -E '^[[:space:]]' | grep -vE "@rpath/$name\.dylib|[[:space:]]/usr/lib/|[[:space:]]/System/Library/"; then
    fail "$name.dylib needs a library that macOS does not have."
  fi
done
exports="$(xcrun nm -gUj -arch all "$files/Toolscreen.dylib" | grep '^_' | sort -u | paste -sd' ' -)"
[[ "$exports" == "_Agent_OnLoad _Agent_OnUnload" ]] || fail "Toolscreen.dylib exports: $exports"
for arch in arm64 x86_64; do
  xcrun nm -gUj -arch "$arch" "$files/liblogger.dylib" | grep -x _Agent_OnLoad >/dev/null || fail "Java cannot load liblogger.dylib for $arch."
done

work="$(mktemp -d "${TMPDIR:-/tmp}/toolscreen-check.XXXXXX")"
trap 'rm -rf "$work"' EXIT

# An instance from a PC has the wrapper command of Windows, which has to go.
installer="$app/Contents/Resources/install.sh"
wrapper=/Users/me/toolscreen-wrapper
eval "$(sed -n -e '/^without_wrapper()/,/^}/p' -e '/^with_wrapper()/,/^}/p' "$installer")"
eval "$(sed -n '/^json_script()/,/^JXA$/p' "$installer")"$'\n}'
check_command() {   # <true for Prism, false for MultiMC> <old value> <new value>
  [[ "$(with_wrapper "$2" "$1")" == "$3" ]] || fail "The wrapper command $2 becomes $(with_wrapper "$2" "$1")."
}
pc='C:/Users/me/dlls/wrapper/toolscreen-wrapper.exe'
check_command true "\"\\\"$pc\\\"\"" "$wrapper"
check_command true '"\"C:/Users/John Doe/Jos\xe9/toolscreen-wrapper.exe\""' "$wrapper"
check_command true "\"\\\"C:/My Tools/w.exe\\\" -x \\\"$pc\\\"\"" "\"\\\"C:/My Tools/w.exe\\\" -x $wrapper\""
check_command true "\"C:/w.exe -x $pc\"" "\"C:/w.exe -x $wrapper\""
check_command true '"/usr/bin/time -l /old/toolscreen-wrapper"' "\"/usr/bin/time -l $wrapper\""
check_command false '\"C:/Users/John Doe/a\#b/toolscreen-wrapper.exe\"' "$wrapper"
check_command false '"C:/Users/John Doe/José/toolscreen-wrapper.exe"' "$wrapper"
check_command false "\"C:/My Tools/w.exe\" -x \"$pc\"" "\"C:/My Tools/w.exe\" -x $wrapper"
check_command false "$pc" "$wrapper"
check_command false '/a/toolscreen-wrapper-extra' "/a/toolscreen-wrapper-extra $wrapper"
printf '{"launcher":{"enableCommands":true,"wrapperCommand":"C:/w.exe %s"}}' "$pc" >"$work/instance.json"
[[ "$(json_script | osascript -l JavaScript - "$work/instance.json" "$work/none" "$work/none" "$work/new.json" "$wrapper" on)" == changed ]] &&
  grep -q "\"C:/w.exe $wrapper\"" "$work/new.json" || fail "ATLauncher keeps the wrapper command of Windows."

cat >"$work/Window.java" <<'JAVA'
public class Window {
    public static void main(String[] arguments) throws Exception {
        Thread.sleep(2000);
        System.out.println("Opening the window");
        java.awt.Frame window = new java.awt.Frame("Toolscreen check");
        window.setSize(300, 200);
        window.setVisible(true);
        Thread.sleep(3000);
        System.exit(0);
    }
}
JAVA

printf '#include <stdlib.h>\n__attribute__((constructor)) static void crash(void) { *(volatile int*)8 = 1; }\n' >"$work/crash.c"
env -u SDKROOT xcrun clang -dynamiclib -arch arm64 -arch x86_64 -o "$work/crash.dylib" "$work/crash.c"

# liblogger collects from the start and holds everything back until there is a window.
check_liblogger() {
  local first
  first="$(grep -nE 'Opening the window|LibLogger|moduleLoaded' "$work/output.txt" | cut -d: -f2- | sed -n 1,2p | cut -c1-17 | paste -sd'|' -)"
  [[ "$first" == "Opening the windo|Running LibLogger" ]] || fail "liblogger did not wait for the window: $first"
  [[ "$(grep -c 'Running LibLogger' "$work/output.txt")" == 1 ]] || fail "liblogger did not start exactly once."
  for name in liblogger Toolscreen; do
    grep -q "moduleLoaded $(printf '%s' "$files/$name.dylib" | base64 | tr -d '\n') " "$work/output.txt" || fail "liblogger did not report $name.dylib."
  done
}

run_java() {   # <java arguments>..., in a folder with its own Toolscreen settings
  rm -rf "$work/game"
  mkdir -p "$work/game/toolscreen"
  (cd "$work/game" && "$@" -version </dev/null) >"$work/output.txt" 2>&1 || {
    cat "$work/output.txt"
    fail "Java did not start: $*"
  }
}

for java_home in "$@"; do
  java="$java_home/bin/java"
  printf 'Java: %s\n' "$java"

  run_java "$files/toolscreen-wrapper" "$java"
  cat "$work/output.txt"
  grep -q 'Loading Toolscreen' "$work/output.txt" || fail "The wrapper left Toolscreen out."
  log="$(cat "$work"/game/toolscreen/logs/*.log)" || fail "Toolscreen wrote no log."
  printf '%s\n' "$log"
  [[ "$log" == *"[STARTUP] Loaded "* ]] || fail "Toolscreen did not start completely."
  if [[ "$log" == *"[STARTUP] ERROR"* || "$log" == *"Could not load liblogger"* ]]; then fail "The log has a startup error."; fi
  [[ -s "$work/game/toolscreen/config.toml" ]] || fail "Toolscreen did not save the config at exit."
  if [[ "$log" == *"Toolscreen loads liblogger"* ]]; then fail "Java did not load liblogger before Toolscreen."; fi

  "$java_home/bin/javac" -d "$work" "$work/Window.java"
  # Java shows no window over SSH without this.
  export AWT_FORCE_HEADFUL=true
  run_java "$files/toolscreen-wrapper" "$java" -cp "$work" Window
  check_liblogger

  run_java "$java" "-agentpath:$files/Toolscreen.dylib" -cp "$work" Window
  grep -q 'Toolscreen loads liblogger' "$work"/game/toolscreen/logs/*.log || fail "Toolscreen did not notice that Java left liblogger out."
  check_liblogger

  run_java "$java" "-agentpath:$files/Toolscreen.dylib" "-agentpath:$files/Toolscreen.dylib"
  grep -q 'loads this copy of Toolscreen twice' "$work"/game/toolscreen/logs/*.log || fail "Loading it twice went unnoticed."

  mkdir -p "$work/copy"
  cp "$files"/* "$work/copy/"
  run_java "$java" "-agentpath:$files/Toolscreen.dylib" "-agentpath:$work/copy/Toolscreen.dylib"
  grep -q 'stays inactive' "$work"/game/toolscreen/logs/*.log || fail "A second copy did not notice the first."

  # The game has to start in each case.
  for name in Toolscreen liblogger; do
    library="$work/copy/$name.dylib"
    refuse() {   # <reason>, after a change to the file
      run_java "$work/copy/toolscreen-wrapper" "$java"
      grep -q "$1.*starts without Toolscreen" "$work/output.txt" || { cat "$work/output.txt"; fail "$name.dylib: the wrapper did not say: $1"; }
      cp "$files/$name.dylib" "$library"
    }
    rm "$library"
    refuse "$name.dylib is missing"
    dd if="$files/$name.dylib" of="$library" bs=1000 count=100 2>/dev/null
    refuse "$name.dylib is damaged"
    printf 'XXXXXXXX' | dd of="$library" bs=1 seek=60000 conv=notrunc 2>/dev/null
    refuse "$name.dylib is damaged"
    : >"$library"
    refuse "This Java cannot load Toolscreen"
    cp /bin/ls "$library" # No library
    refuse "This Java cannot load Toolscreen"
    cp "$work/crash.dylib" "$library"
    refuse "This Java cannot load Toolscreen"
    if compgen -G "$work/game/hs_err*" >/dev/null; then fail "The check left a crash report in the folder of the game."; fi
    case "$(file -bL "$java")" in *arm64*) other=x86_64 ;; *) other=arm64 ;; esac
    xcrun lipo "$files/$name.dylib" -thin "$other" -output "$library"
    refuse "This Java cannot load Toolscreen"

    codesign --force --sign - --identifier custom.build "$library" 2>/dev/null # A build of your own
    run_java "$work/copy/toolscreen-wrapper" "$java"
    grep -q 'Loading Toolscreen' "$work/output.txt" || fail "The wrapper refused a $name.dylib with another signature."
    codesign --remove-signature "$library"
    if [[ "$other" == arm64 ]]; then # macOS loads code without a signature only for Intel.
      run_java "$work/copy/toolscreen-wrapper" "$java"
      grep -q 'Loading Toolscreen' "$work/output.txt" || fail "The wrapper refused a $name.dylib without a signature."
    else
      refuse "This Java cannot load Toolscreen"
    fi
    cp "$files/$name.dylib" "$library"
  done
done
printf 'The package works.\n'
