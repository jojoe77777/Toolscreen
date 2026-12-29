#!/bin/bash
# Installs Toolscreen on macOS and turns it on for instances of Prism Launcher, MultiMC, Modrinth App, ATLauncher and MCSR Launcher.
#
#   bash install.sh                                 list the Prism and MultiMC instances and ask
#   bash install.sh <instance folder>...            install, and turn on for these instances
#   bash install.sh --remove <instance folder>...   turn off for these instances
#   bash install.sh --uninstall                     turn off everywhere, and delete the program files
#   bash install.sh --update                        replace the program files, and leave the instances alone
#
# Toolscreen.app runs this script for everything that it does. --kind and --installed are for the app.
# It edits instance.cfg or instance.json and keeps the file from before as *.before-toolscreen. Modrinth App has a database instead.
# Written for bash 3.2, which macOS ships.
set -euo pipefail

fail() {
  printf 'Error: %s\n' "$1" >&2
  exit 1
}

# The app has a text of its own for this one, so it gets only the path.
fail_file() {   # <file>
  if [[ -n "${TOOLSCREEN_APP:-}" ]]; then printf '%s\n' "$1" >&2; else printf 'Error: Could not change %s. Is it locked?\n' "$1" >&2; fi
  exit 76
}

# The app asks the player then, and runs this script again.
fail_open() {   # <launcher>
  printf 'Error: Quit %s first. It would overwrite the change.\n' "$1" >&2
  exit 75
}

usage() { sed -n '4,8s/^# *//p' "${BASH_SOURCE[0]}"; }

source_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
target="$HOME/.config/toolscreen/dylibs"
wrapper="$target/toolscreen-wrapper"
# For the database of Modrinth App
helper="$source_dir/../MacOS/Toolscreen"
# The instances that use Toolscreen, one folder on each line. --uninstall needs it for launchers whose folder can be anywhere.
registry="$target/instances.txt"
backup_suffix=".before-toolscreen"

# ---- Launchers ----

# The folders in which launchers keep their settings.
data_roots=(
  "$HOME/Library/Application Support/PrismLauncher"
  "$HOME/Library/Application Support/MultiMC"
  "/Applications/MultiMC.app/Data"
  "$HOME/Applications/MultiMC.app/Data"
)

is_running() { pgrep -U "$(id -u)" "$@" >/dev/null; }

require_closed_launcher() {   # <kind> <instance, or nothing>
  local port=""
  case "$1" in
    cfg)
      if is_running -ix prismlauncher; then fail_open "Prism Launcher"; fi
      if is_running -ix multimc; then fail_open "MultiMC"; fi
      ;;
    atlauncher)
      if is_running -if 'atlauncher(\.app/contents/macos/|[^/ ]*\.jar)|com\.atlauncher\.app'; then fail_open "ATLauncher"; fi
      ;;
    mcsr)
      if is_running -if 'mcsr-?launcher[^/]*\.jar'; then fail_open "MCSR Launcher"; fi
      # The launcher holds this port while it runs.
      if [[ -n "$2" ]]; then port="$(cat "$2/../../_app.port" 2>/dev/null || true)"; fi
      if [[ "$port" =~ ^[0-9]+$ ]] && nc -z -w 1 127.0.0.1 "$port" >/dev/null 2>&1; then fail_open "MCSR Launcher"; fi
      ;;
  esac
}

launcher_settings_file() {   # <data folder>
  local name
  for name in prismlauncher.cfg multimc.cfg; do
    if [[ -f "$1/$name" ]]; then
      printf '%s' "$1/$name"
      return 0
    fi
  done
}

instances_folder() {   # <data folder>
  local settings folder=""
  settings="$(launcher_settings_file "$1")"
  if [[ -n "$settings" ]]; then
    folder="$(cfg_get InstanceDir <"$settings" | sed -E 's/^"(.*)"$/\1/; s/\\(["\\])/\1/g')"
  fi
  case "${folder:=instances}" in
    /*) printf '%s' "$folder" ;;
    *) printf '%s' "$1/$folder" ;;
  esac
}

list_instances() {
  local root config
  for root in "${data_roots[@]}"; do
    [[ -d "$root" ]] || continue
    for config in "$(instances_folder "$root")"/*/instance.cfg; do
      if [[ -f "$config" ]]; then (cd "$(dirname "$config")" && pwd -P) || true; fi
    done
  done
}

# The launcher-wide settings that apply to an instance. Prints nothing when they are not found.
global_settings_for() {   # <instance>
  local root folder
  for root in "${data_roots[@]}"; do
    [[ -d "$root" ]] || continue
    folder="$(cd "$(instances_folder "$root")" 2>/dev/null && pwd -P)" || continue
    if [[ "$folder" -ef "$(dirname "$1")" ]]; then
      launcher_settings_file "$root"
      return 0
    fi
  done
  launcher_settings_file "$(dirname "$(dirname "$1")")"
}

# ---- instance.cfg ----
# Prism writes it with Qt: sections, and quotes around some values. MultiMC writes plain lines. Our keys belong to the general
# section, which is [General] or whatever stands before the first section. Values are kept as they are in the file.

cfg_get() {   # <key>, file on stdin
  KEY="$1" awk '
    { sub(/\r$/, "") }
    /^\[/ { outside = ($0 != "[General]"); next }
    !outside && index($0, ENVIRON["KEY"] "=") == 1 && !found { print substr($0, length(ENVIRON["KEY"]) + 2); found = 1 }'
}

cfg_has() {   # <key>, file on stdin
  [[ "$(KEY="$1" awk '/^\[/ { outside = ($0 !~ /^\[General\]/); next } !outside && index($0, ENVIRON["KEY"] "=") == 1 { n++ } END { print n + 0 }')" != 0 ]]
}

cfg_set() {   # <key> <value>, file on stdin, new file on stdout
  KEY="$1" VALUE="$2" awk '
    function put() { print ENVIRON["KEY"] "=" ENVIRON["VALUE"]; done = 1 }
    /^\[/ {
      if ($0 ~ /^\[General\]/) outside = 0
      else { if (!done && general) put(); outside = 1 }
      if (!outside) general = 1
      print
      next
    }
    !outside { general = 1 }
    !outside && index($0, ENVIRON["KEY"] "=") == 1 { if (!done) put(); next }
    { print }
    END { if (!done && outside) { print "[General]" } if (!done) put() }'
}

cfg_unset() {   # <key>, file on stdin, new file on stdout
  KEY="$1" awk '/^\[/ { outside = ($0 !~ /^\[General\]/) } !outside && index($0, ENVIRON["KEY"] "=") == 1 { next } { print }'
}

command_keys="PreLoadCommand PreLaunchCommand WrapperCommand PostExitCommand"

overrides_commands() {   # file on stdin
  local text value
  text="$(cat)"
  value="$(printf '%s\n' "$text" | cfg_get OverrideCommands)"
  if [[ -z "$value" ]]; then value="$(printf '%s\n' "$text" | cfg_get OverrideLaunchCmd)"; fi
  [[ "$value" == true ]]
}

# A wrapper command without ours, also when it names an older install folder or, in an instance from a PC, the wrapper of Windows.
# Prism puts \" around a path. MultiMC writes a plain " there, which Prism uses around the whole value.
without_wrapper() {   # <value>
  printf '%s' "$1" | sed -E 's#\\"([^"\\]|\\[^"])*/toolscreen-wrapper(\.exe)?\\"##g
      s#"([A-Za-z]:[^":]*|[^[:space:]"\\]*)/toolscreen-wrapper(\.exe)?"##g
      s#[^[:space:]"\\]*/toolscreen-wrapper(\.exe)?([[:space:]"]|$)#\2#g' |
    sed -E 's/[[:space:]]+$//; s/[[:space:]]+"$/"/; s/^("?)[[:space:]]+/\1/; s/^""$//'
}

# A wrapper command with ours at the end, so that java follows directly.
with_wrapper() {   # <value> <true when the file is Qt's, where quotes around the whole value belong to the file format>
  local value
  value="$(without_wrapper "$1")"
  if [[ -z "$value" ]]; then
    printf '%s' "$wrapper"
  elif [[ "$2" == true && "$value" == \"*\" ]]; then
    printf '%s %s"' "${value%\"}" "$wrapper"
  else
    printf '%s %s' "$value" "$wrapper"
  fi
}

change_cfg() {   # <instance> <on|off>
  local config="$1/instance.cfg" global old text value key qt=false same
  old="$(cat "$config")"
  text="$old"
  global="$(global_settings_for "$1")"
  if printf '%s\n' "$text" | cfg_has ConfigVersion; then qt=true; fi

  if [[ "$2" == on ]]; then
    if ! printf '%s\n' "$text" | overrides_commands; then
      # The instance stops using the launcher-wide commands, so copy them.
      if [[ -n "$global" ]]; then
        for key in $command_keys; do
          if cfg_has "$key" <"$global"; then text="$(printf '%s\n' "$text" | cfg_set "$key" "$(cfg_get "$key" <"$global")")"
          else text="$(printf '%s\n' "$text" | cfg_unset "$key")"; fi
        done
      else
        printf 'Note: commands from the launcher settings no longer apply to this instance.\n'
      fi
    fi
    value="$(printf '%s\n' "$text" | cfg_get WrapperCommand)"
    text="$(printf '%s\n' "$text" | cfg_set WrapperCommand "$(with_wrapper "$value" "$qt")" | cfg_set OverrideCommands true)"
  else
    value="$(without_wrapper "$(printf '%s\n' "$text" | cfg_get WrapperCommand)")"
    if printf '%s\n' "$text" | cfg_has WrapperCommand; then text="$(printf '%s\n' "$text" | cfg_set WrapperCommand "$value")"; fi
    # Go back to the launcher-wide commands when they applied before and nobody changed the copies.
    if [[ -f "$config$backup_suffix" ]] && ! overrides_commands <"$config$backup_suffix"; then
      # Where the settings of the launcher were not found, nothing was copied.
      if [[ -z "$global" ]]; then global="$config$backup_suffix"; fi
      same=true
      for key in $command_keys; do
        if [[ "$(printf '%s\n' "$text" | cfg_get "$key")" != "$(cfg_get "$key" <"$global")" ]]; then same=false; fi
      done
      if [[ "$same" == true ]]; then
        text="$(printf '%s\n' "$text" | cfg_set OverrideCommands false)"
        for key in $command_keys; do
          if cfg_has "$key" <"$config$backup_suffix"; then text="$(printf '%s\n' "$text" | cfg_set "$key" "$(cfg_get "$key" <"$config$backup_suffix")")"
          else text="$(printf '%s\n' "$text" | cfg_unset "$key")"; fi
        done
      fi
    fi
  fi

  if [[ "$text" == "$old" ]]; then return 0; fi
  clear_new_file "$config"
  { cp -p "$config" "$config.new" && printf '%s\n' "$text" >"$config.new"; } || fail_file "$config"
  replace_file "$config" "$2"
}

# A locked file would leave a locked copy behind, which would be in the way next time.
clear_new_file() {   # <file>
  if [[ ! -w "$1" ]]; then fail_file "$1"; fi
  if [[ -e "$1.new" ]]; then
    chflags nouchg "$1.new" 2>/dev/null || true
    rm -f "$1.new"
  fi
}

# Puts <file>.new in place of <file>. Before Toolscreen is turned on, the old file becomes the backup.
replace_file() {   # <file> <on|off>
  if [[ "$2" == on ]] && ! grep -q '/toolscreen-wrapper' "$1"; then cp -p "$1" "$1$backup_suffix" || fail_file "$1"; fi
  mv -f "$1.new" "$1" || fail_file "$1"
}

# ---- instance.json of MCSR Launcher and ATLauncher ----

# A function, because bash 3.2 cannot read such a text inside $(...).
json_script() {
  cat <<'JXA'
ObjC.import('Foundation');

// Options that MCSR Launcher takes from its own settings while useLauncherWorkarounds is on, which is the default.
const SHARED = ['customGLFWPath', 'useSystemGLFW', 'wrapperCommand', 'preLaunchCommand', 'postExitCommand', 'enableFeralGamemode',
  'enableMangoHud', 'useDiscreteGpu', 'useZink', 'disableGlThreadedOpt', 'enableEnvironmentVariables', 'environmentVariables'];

function read(path) {
  const text = ObjC.unwrap($.NSString.stringWithContentsOfFileEncodingError(path, $.NSUTF8StringEncoding, null));
  return text === undefined || text === null ? null : JSON.parse(text);
}

const isObject = value => typeof value === 'object' && value !== null && !Array.isArray(value);

function getKind(instance) {
  if (!isObject(instance)) return 'other';
  if (isObject(instance.lwjglVersion) && instance.minecraftVersion) return 'mcsr';
  if (isObject(instance.game_configuration)) return 'gdlauncher'; // It has no wrapper command.
  return 'launcher' in instance && !isObject(instance.launcher) ? 'other' : 'atlauncher';
}

function withoutWrapper(command) {
  // The wrapper of Windows is in instances from a PC.
  return (command || '').replace(/"[^"]*\/toolscreen-wrapper(\.exe)?"/g, '')
    .split(/\s+/).filter(part => part && !/\/toolscreen-wrapper(\.exe)?$/.test(part)).join(' ');
}

// ATLauncher puts java and its arguments in place of %command%, or at the end.
function withWrapper(command, wrapper) {
  const parts = withoutWrapper(command).split(' ').filter(part => part);
  const place = parts.indexOf('%command%');
  parts.splice(place < 0 ? parts.length : place, 0, wrapper);
  return parts.join(' ');
}

function sameValue(a, b) {
  const empty = value => value === undefined || value === null || value === false || value === '' ||
    (typeof value === 'object' && Object.keys(value).length === 0);
  if (typeof a === 'string' && typeof b === 'string') return withoutWrapper(a) === withoutWrapper(b);
  return (empty(a) && empty(b)) || JSON.stringify(a) === JSON.stringify(b);
}

// It takes a command from its own settings while the instance has none.
function changeAtLauncher(instance, shared, backupPath, wrapper, mode) {
  const launcher = instance.launcher = instance.launcher || {};
  const general = (shared && shared.enableCommands && shared.wrapperCommand) || '';
  const getWrapper = from => from.enableCommands === false ? '' : typeof from.wrapperCommand === 'string' ? from.wrapperCommand : general;
  if (mode === 'on') {
    const own = getWrapper(launcher);
    if (own.includes('%"command"%')) return 'shell-command';
    launcher.wrapperCommand = withWrapper(own, wrapper);
    launcher.enableCommands = true;
    return '';
  }
  if (!(launcher.wrapperCommand || '').includes('/toolscreen-wrapper')) return '';
  launcher.wrapperCommand = withoutWrapper(launcher.wrapperCommand);
  const backup = read(backupPath);
  const old = backup ? backup.launcher || {} : null;
  if (old && launcher.wrapperCommand === withoutWrapper(getWrapper(old)) &&
      ['preLaunchCommand', 'postExitCommand'].every(key => sameValue(launcher[key], old[key]))) {
    // Nobody changed the commands since.
    for (const key of ['wrapperCommand', 'enableCommands']) {
      delete launcher[key];
      if (key in old) launcher[key] = old[key];
    }
    if (!backup.launcher && Object.keys(launcher).length === 0) delete instance.launcher;
    return '';
  }
  if (!launcher.wrapperCommand || launcher.wrapperCommand === withoutWrapper(general)) delete launcher.wrapperCommand;
  // Without commands, this would hide those in the settings of the launcher.
  if (!['preLaunchCommand', 'wrapperCommand', 'postExitCommand'].some(key => launcher[key])) delete launcher.enableCommands;
  return '';
}

function run([path, sharedPath, backupPath, newPath, wrapper, mode]) {
  let instance = null;
  try { instance = read(path); } catch (error) { }
  const kind = getKind(instance);
  if (!sharedPath) return kind;
  const before = JSON.stringify(instance);
  const shared = read(sharedPath);
  const problem = kind === 'mcsr' ? changeMcsr(instance, shared, backupPath, wrapper, mode) : changeAtLauncher(instance, shared, backupPath, wrapper, mode);
  if (problem) return problem;
  if (JSON.stringify(instance) === before) return 'unchanged';
  // Not atomically: that would lose the permissions of the prepared file.
  const written = $(JSON.stringify(instance, null, kind === 'mcsr' ? 4 : 2)).writeToFileAtomicallyEncodingError(newPath, false, $.NSUTF8StringEncoding, null);
  return written ? 'changed' : 'not-written';
}

function changeMcsr(instance, shared, backupPath, wrapper, mode) {
  const options = instance.options = instance.options || {};
  const own = options.useLauncherWorkarounds === false;
  shared = shared || {};

  const current = (own ? options : shared).wrapperCommand || '';
  if (current.includes('GAME_SCRIPT') && (mode === 'on' || current.includes('/toolscreen-wrapper'))) return 'shell-command';

  if (mode === 'on') {
    if (!own) {
      for (const key of SHARED) {
        delete options[key];
        if (key in shared) options[key] = shared[key];
      }
      options.useLauncherWorkarounds = false;
    }
    options.wrapperCommand = (withoutWrapper(options.wrapperCommand) + ' ' + wrapper).trim();
  } else {
    if (options.wrapperCommand) options.wrapperCommand = withoutWrapper(options.wrapperCommand);
    const backup = read(backupPath);
    const backupOptions = backup ? backup.options || {} : null;
    if (own && backupOptions && backupOptions.useLauncherWorkarounds !== false &&
        SHARED.every(key => sameValue(options[key], shared[key]))) {
      for (const key of SHARED) {
        delete options[key];
        if (key in backupOptions) options[key] = backupOptions[key];
      }
      delete options.useLauncherWorkarounds;
    }
  }

  return '';
}
JXA
}

change_json() {   # <instance> <on|off> <mcsr|atlauncher>
  local config="$1/instance.json" shared="$1/../../options.json" result
  if [[ "$3" == atlauncher ]]; then shared="$1/../../configs/ATLauncher.json"; fi
  clear_new_file "$config"
  cp -p "$config" "$config.new" || fail_file "$config"
  if ! result="$(json_script | osascript -l JavaScript - "$config" "$shared" "$config$backup_suffix" "$config.new" "$wrapper" "$2")"; then
    rm -f "$config.new"
    fail "Could not change $config."
  fi
  if [[ "$result" == changed ]]; then
    replace_file "$config" "$2"
    return 0
  fi
  rm -f "$config.new"
  case "$result" in
    unchanged) ;;
    shell-command)
      if [[ "$2" == off ]]; then fail "The wrapper command of $1 is a script. Remove $wrapper from it yourself."; fi
      fail "The wrapper command of $1 is a script. Add this to its Java arguments instead: -agentpath:$target/liblogger.dylib -agentpath:$target/Toolscreen.dylib"
      ;;
    *) fail_file "$config" ;;
  esac
}

# ---- Actions ----

remember_instance() {   # <instance> <on|off>
  local list=""
  if [[ -f "$registry" ]]; then list="$(grep -vxF -- "$1" "$registry" || true)"; fi
  if [[ "$2" == on && -n "$list" ]]; then list="$list"$'\n'"$1"; elif [[ "$2" == on ]]; then list="$1"; fi
  if [[ -n "$list" ]]; then printf '%s\n' "$list" >"$registry"; else rm -f "$registry"; fi
}

# The folder of the instance that a folder belongs to: Toolscreen.app can also be in its game folder.
instance_root() {   # <folder>
  local folder parent
  folder="$(cd "$1" 2>/dev/null && pwd -P)" || fail "No such folder: $1"
  if [[ ! -f "$folder/instance.cfg" && ! -f "$folder/instance.json" ]]; then
    parent="${folder%/*}"
    # An instance of Modrinth App can have that name too.
    if [[ "${parent##*/}" != profiles || -f "$parent/instance.cfg" || -f "$parent/instance.json" ]]; then
      case "${folder##*/}" in [Mm]inecraft | .[Mm]inecraft) folder="$parent" ;; esac
    fi
  fi
  printf '%s' "$folder"
}

# cfg, mcsr, atlauncher, modrinth, gdlauncher (not supported), or nothing when it is none of them
instance_kind() {   # <instance>
  local kind="" parent="${1%/*}"
  if [[ -f "$1/instance.cfg" ]]; then
    kind=cfg
  elif [[ -f "$1/instance.json" ]]; then
    kind="$(json_script | osascript -l JavaScript - "$1/instance.json" "")" || fail "Could not read $1/instance.json."
    if [[ "$kind" == other ]]; then kind=""; fi
  elif [[ "${parent##*/}" == profiles && -x "$helper" ]]; then
    kind="$("$helper" --modrinth find "$1")" || exit 77 # No database
  fi
  printf '%s' "$kind"
}

change_instance() {   # <folder> <on|off>
  local instance kind
  instance="$(instance_root "$1")" || exit 1
  kind="$(instance_kind "$instance")" || exit "$?"
  if [[ -z "$kind" || "$kind" == gdlauncher ]]; then fail "$instance is not an instance of a launcher that Toolscreen supports."; fi
  require_closed_launcher "$kind" "$instance"
  case "$kind" in
    cfg) change_cfg "$instance" "$2" ;;
    modrinth) "$helper" --modrinth "$2" "$instance" "$wrapper" || exit 77 ;;
    *) change_json "$instance" "$2" "$kind" ;;
  esac
  if [[ -d "$target" ]]; then remember_instance "$instance" "$2"; fi
  printf 'Toolscreen is %s for: %s\n' "$2" "$instance"
}

is_older() {   # <version> <minimum>
  printf '%s %s\n' "$1" "$2" |
    awk '{ split($1, a, "."); split($2, b, "."); for (i = 1; i < 3 && a[i] + 0 == b[i] + 0; i++); exit !(a[i] + 0 < b[i] + 0) }'
}

# MCSR Launcher splits its wrapper command at each space, and "=" ends a path in -agentpath.
require_usable_home() {
  if printf '%s' "$target" | LC_ALL=C grep -q '[^A-Za-z0-9/._+@-]'; then
    fail "The path of your home folder has a space or a special character, so Toolscreen cannot be installed there:"$'\n'"$HOME"
  fi
}

# After an update, the app in the folder of an instance is older than the installed files, which all instances share.
is_newer_installed() {
  [[ -f "$target/VERSION" && -f "$target/Toolscreen.dylib" && -f "$target/liblogger.dylib" && -x "$wrapper" ]] &&
    is_older "$(cat "$source_dir/files/VERSION")" "$(cat "$target/VERSION")"
}

# Copies everything next to the installed files, checks it there and then puts it in place by rename. Writing into a library that a
# running game has loaded would end that game.
install_files() {
  local file app minimum current
  require_usable_home
  for file in Toolscreen.dylib liblogger.dylib toolscreen-wrapper min-macos VERSION; do
    [[ -f "$source_dir/files/$file" ]] || fail "files/$file is missing. Unpack the whole zip file and run install.sh from there."
  done
  minimum="$(cat "$source_dir/files/min-macos")"
  current="$(sw_vers -productVersion)"
  if is_older "$current" "$minimum"; then fail "Toolscreen needs macOS $minimum or newer, and this is $current."; fi

  mkdir -p "$target"
  # What a power cut left. A newer one can belong to an installation that runs now.
  find "$target" -maxdepth 1 -name '.new.*' -mmin +60 -exec rm -rf {} + || true
  staging="$(mktemp -d "$target/.new.XXXXXX")"
  trap 'rm -rf "$staging"' EXIT
  cp "$source_dir/files/"{Toolscreen.dylib,liblogger.dylib,toolscreen-wrapper,min-macos,VERSION} "$staging/"
  # The app that this script is in. The wrapper runs the installed copy before each start of the game, to look for updates.
  app="$(cd "$source_dir/../.." && pwd -P)"
  if [[ "$app" == *.app && "$app" != "$target/Toolscreen.app" ]]; then ditto "$app" "$staging/Toolscreen.app"; fi

  # You chose to run this script, so the files need no second question from macOS. codesign refuses files with Finder's marks.
  xattr -cr "$staging" 2>/dev/null || true
  chmod 755 "$staging/toolscreen-wrapper"
  for file in Toolscreen.dylib liblogger.dylib Toolscreen.app; do
    [[ -e "$staging/$file" ]] || continue
    codesign --verify --strict "$staging/$file" || fail "$file is damaged. Download Toolscreen again."
  done

  for file in liblogger.dylib Toolscreen.dylib min-macos toolscreen-wrapper; do mv -f "$staging/$file" "$target/$file"; done
  if [[ -e "$staging/Toolscreen.app" ]]; then
    if [[ -e "$target/Toolscreen.app" ]]; then mv "$target/Toolscreen.app" "$staging/old.app"; fi
    mv "$staging/Toolscreen.app" "$target/Toolscreen.app"
  fi
  # The last one, so that a stop in between leaves the old version, and with it the offer to update.
  mv -f "$staging/VERSION" "$target/VERSION"
  rm -rf "$staging"
}

uninstall() {
  local instance config kind result failed=0
  while IFS= read -r instance; do
    config="$instance/instance.cfg"
    [[ -f "$config" ]] || config="$instance/instance.json"
    # An instance of Modrinth App has neither file.
    if [[ -f "$config" ]] && ! grep -q '/toolscreen-wrapper' "$config"; then continue; fi
    # The launcher has deleted it.
    if [[ ! -f "$config" && -x "$helper" ]] && kind="$(instance_kind "$instance")" && [[ -z "$kind" ]]; then continue; fi
    if [[ -d "$instance" ]]; then
      # A problem with one instance must not keep the others. No "|| true": bash ignores set -e in front of it, and a failed
      # step could then empty the file.
      set +e
      (set -e; change_instance "$instance" off)
      result=$?
      set -e
      if [[ "$result" != 0 ]]; then
        printf 'Toolscreen is still on for: %s\n' "$instance" >&2
        failed=1
      fi
    fi
  done < <({ list_instances; if [[ -f "$registry" ]]; then cat "$registry"; fi; } | sort -u)
  # All files stay then, so that you can try again.
  if [[ "$failed" != 0 ]]; then return 1; fi
  rm -f "$target/Toolscreen.dylib" "$target/liblogger.dylib" "$target/min-macos" "$target/VERSION" "$target/no-update-check" "$registry"
  rm -rf "$target/Toolscreen.app" "$target"/.new.*
  printf 'Toolscreen is removed. Your settings in %s are still there.\n' "$HOME/.config/toolscreen"
  if [[ -f "$wrapper" ]]; then
    printf 'The small script %s stays: a copy of an instance that still names it would not start without it.\n' "$wrapper"
  fi
}

choose_instances() {   # fills chosen
  local instances=() instance index choice choices
  while IFS= read -r instance; do instances+=("$instance"); done < <(list_instances)
  [[ ${#instances[@]} -gt 0 ]] ||
    fail "Found no instance of Prism Launcher or MultiMC. Name the folder: bash install.sh <instance folder>"
  for index in "${!instances[@]}"; do printf '%3d) %s\n' "$((index + 1))" "$(basename "${instances[$index]}")"; done
  printf 'For another launcher, run: bash install.sh <instance folder>\n'
  read -r -p "Numbers of the instances that should use Toolscreen, with spaces between them: " choices || true
  for choice in $(printf '%s' "$choices" | tr -c '0-9A-Za-z' ' '); do
    if ! [[ "$choice" =~ ^[0-9]{1,6}$ ]] || ((10#$choice < 1 || 10#$choice > ${#instances[@]})); then fail "Not in the list: $choice"; fi
    chosen+=("${instances[$((10#$choice - 1))]}")
  done
  [[ ${#chosen[@]} -gt 0 ]] || fail "No instance chosen."
}

action=on
case "${1:-}" in
  --remove)
    action=off
    shift
    [[ $# -gt 0 ]] || fail "Name an instance folder."
    ;;
  --uninstall) action=uninstall ;;
  --kind)   # The launcher and the folder of the instance, with a tab in between. Nothing when there is no instance.
    require_usable_home # Here, so that the app says it before it closes a launcher.
    instance="$(instance_root "${2:-}")" || exit 1
    kind="$(instance_kind "$instance")" || exit "$?"
    if [[ -n "$kind" ]]; then printf '%s\t%s\n' "$kind" "$instance"; fi
    exit 0
    ;;
  --installed)
    cat "$target/VERSION" 2>/dev/null || true
    exit 0
    ;;
  --update)
    # The launchers can stay open, because this changes none of their files.
    install_files
    exit 0
    ;;
  -h | --help)
    usage
    exit 0
    ;;
  -*)
    usage >&2
    exit 2
    ;;
esac

if [[ "$action" == uninstall ]]; then
  for kind in cfg atlauncher mcsr; do require_closed_launcher "$kind" ""; done
  uninstall
  exit 0
fi

chosen=()
if [[ $# -gt 0 ]]; then chosen=("$@"); else choose_instances; fi
if [[ "$action" == on ]]; then
  # Before anything changes
  for folder in "${chosen[@]}"; do
    instance="$(instance_root "$folder")" || exit 1
    kind="$(instance_kind "$instance")" || exit "$?"
    if [[ -z "$kind" || "$kind" == gdlauncher ]]; then fail "$instance is not an instance of a launcher that Toolscreen supports."; fi
    require_closed_launcher "$kind" "$instance"
  done
  if ! is_newer_installed; then install_files; fi
fi
for folder in "${chosen[@]}"; do change_instance "$folder" "$action"; done
if [[ "$action" == on ]]; then printf 'Toolscreen %s is installed. Start the game from the launcher.\n' "$(cat "$target/VERSION")"; fi
