#!/bin/bash
# Builds Toolscreen on a Mac with Xcode 26 or newer, CMake, Ninja and a JDK.
#   ./build-macos.sh [release|debug] [--test] [--package]
# --package writes out/package-macos/Toolscreen-<version>-macos.zip. It signs with TOOLSCREEN_CODESIGN_IDENTITY, else ad hoc.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")"

fail() {
  printf '%s\n' "$1" >&2
  exit 1
}

config=release
run_tests=0
package=0
for argument in "$@"; do
  case "$argument" in
    release | debug) config="$argument" ;;
    --test) run_tests=1 ;;
    --package) package=1 ;;
    *) fail "Usage: ./build-macos.sh [release|debug] [--test] [--package]" ;;
  esac
done
[[ "$package" == 0 || "$config" == release ]] || fail "Only a release build can be packaged."
[[ "$(uname -s)" == Darwin ]] || fail "This script needs macOS. Use build.bat on Windows."
for tool in cmake ninja xcrun codesign; do
  command -v "$tool" >/dev/null || fail "$tool is missing. Install Xcode 26 or newer, then run: brew install cmake ninja"
done

if [[ "$config" == release ]]; then
  build_dir=out/build-macos
  library="$build_dir/bin/Release/Toolscreen.dylib"
else
  build_dir=out/build-macos-debug
  library="$build_dir/bin/Debug/Toolscreen.dylib"
fi

bash liblogger/build-macos.sh
cmake --preset "macos-$config"
cmake --build --preset "macos-$config" --parallel
cp liblogger/dist/macos/liblogger.dylib "$(dirname "$library")/"
if [[ "$run_tests" == 1 ]]; then ctest --preset "macos-$config"; fi
if [[ "$package" == 0 ]]; then
  printf 'Built %s\n' "$library"
  exit 0
fi

version="$(sed -nE 's/^set\(TOOLSCREEN_VERSION_(MAJOR|MINOR|PATCH) ([0-9]+)\).*/\2/p' ToolscreenVersion.cmake | paste -sd. -)"
minimum="$(sed -nE 's/^CMAKE_OSX_DEPLOYMENT_TARGET:[A-Z]+=(.*)$/\1/p' "$build_dir/CMakeCache.txt")"
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ && -n "$minimum" ]] || fail "Could not read the version or the deployment target."

output=out/package-macos
name="Toolscreen-$version-macos"
stage="$output/$name"
app="$stage/Toolscreen.app"
files="$app/Contents/Resources/files"
rm -rf "$output"
mkdir -p "$stage"
cp -R "$(dirname "$library")/Toolscreen.app" "$app"
mkdir -p "$files"
cp "$library" liblogger/dist/macos/liblogger.dylib "$files/"
cp scripts/macos/toolscreen-wrapper.sh "$files/toolscreen-wrapper"
cp scripts/macos/install.sh "$app/Contents/Resources/"
cp -R src/platform/macos/app/fonts "$app/Contents/Resources/"
cp scripts/macos/README.txt LICENSE "$stage/"
printf '%s\n' "$version" >"$files/VERSION"
printf '%s\n' "$minimum" >"$files/min-macos"
chmod 755 "$files/toolscreen-wrapper" "$app/Contents/Resources/install.sh"

icons="$output/AppIcon.iconset"
mkdir "$icons"
for size in 16 32 128 256 512; do
  sips -z "$size" "$size" src/platform/macos/app/icon.png --out "$icons/icon_${size}x$size.png" >/dev/null
  sips -z "$((size * 2))" "$((size * 2))" src/platform/macos/app/icon.png --out "$icons/icon_${size}x$size@2x.png" >/dev/null
done
iconutil -c icns "$icons" -o "$app/Contents/Resources/AppIcon.icns"
rm -r "$icons"

xcrun dsymutil "$library" -o "$output/Toolscreen.dylib.dSYM"
xcrun strip -x "$files/Toolscreen.dylib" "$app/Contents/MacOS/Toolscreen"
# Last: strip breaks a signature, and Apple Silicon refuses unsigned code.
sign=(codesign --force --sign "${TOOLSCREEN_CODESIGN_IDENTITY:--}")
if [[ -n "${TOOLSCREEN_CODESIGN_IDENTITY:-}" ]]; then sign+=(--options runtime --timestamp); fi
"${sign[@]}" "$files/Toolscreen.dylib"
"${sign[@]}" "$files/liblogger.dylib"
"${sign[@]}" "$app"

# ditto keeps the permissions. Without --norsrc it can add a "._" file for each file with extended attributes.
(cd "$output" && ditto -c -k --norsrc --keepParent "$name" "$name.zip")
printf 'Built %s\n' "$output/$name.zip"
