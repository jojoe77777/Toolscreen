#!/usr/bin/env python3
"""Starts Minecraft 1.16.1 with a package of build-macos.sh, plays a little with real clicks and keys, and checks the screen.

check_game.py <x64|arm64> <unpacked package folder> <java home> <folder of the test programs> <output folder>

The game gets the LWJGL of a newer version, as launchers do for Apple Silicon. Its own does not start there. The files of the
game come from Mojang's servers and need no account. The output folder gets the pictures and the logs. The program that runs
this needs the Accessibility and Screen Recording permissions, and nobody may use the Mac meanwhile.
"""
import base64
import hashlib
import json
import shutil
import signal
import struct
import subprocess
import sys
import time
import urllib.request
import zipfile
import zlib
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

VERSION = "1.16.1"
LWJGL_VERSION = "1.21.1"  # The Minecraft version whose LWJGL the game gets
MANIFEST = "https://piston-meta.mojang.com/mc/game/version_manifest_v2.json"
WIDTH, HEIGHT = 960, 540  # Points, without the title bar
GUI_SCALE = 2
THIN_WIDTH = 300
KEY_I, KEY_J, KEY_Q, KEY_F3 = "34", "38", "12", "99"

MAGENTA, CYAN, GREEN = (255, 0, 255), (0, 255, 255), (0, 255, 0)
IMAGE_SIZE = 48

# The usual "screenWidth" is the width of the display in this mode, and then the places to click would depend on the display.
# The settings are light, because the title screen is almost as dark as the dark ones.
CONFIG = f"""
configVersion = 6
defaultMode = 'Fullscreen'
guiHotkey = [ 162, 73 ]
startupIndicatorMode = 0

[appearance]
theme = 'Light'

[debug]
logGui = true
logHotkey = true
logInit = true
logModeSwitch = true

[[mode]]
id = 'Fullscreen'
width = {WIDTH}
height = {HEIGHT}
useRelativeSize = true
relativeWidth = 1.0
relativeHeight = 1.0
sources = [ {{ type = 'Mirror', id = 'F3 text' }}, {{ type = 'Image', id = 'Square' }} ]

[[mode]]
id = 'Thin'
width = {THIN_WIDTH}
height = 'screenHeight'
sources = [ {{ type = 'Image', id = 'Square' }} ]
background = {{ selectedMode = 'color', color = {list(MAGENTA)} }}

[[hotkey]]
keys = [ 74 ]
mainMode = 'Fullscreen'
secondaryMode = 'Thin'

[[image]]
name = 'Square'
path = 'IMAGE_PATH'
relativeTo = 'topRightScreen'
x = -20
y = 20

[[mirror]]
name = 'F3 text'
captureWidth = 200
captureHeight = 60
input = [ {{ relativeTo = 'topLeftViewport', x = 0, y = 0 }} ]
output = {{ relativeTo = 'centerScreen', x = 0, y = 100, scale = 1.0 }}
colors = {{ output = {list(GREEN)}, border = [ 0, 0, 0 ], targetColors = [ [ 224, 224, 224 ] ] }}
colorSensitivity = 0.05
"""

OPTIONS = f"""version:2567
guiScale:{GUI_SCALE}
renderDistance:3
maxFps:60
pauseOnLostFocus:false
tutorialStep:none
narrator:0
soundCategory_master:0.0
"""


class Stop(Exception):
    """The rest cannot run."""


# --- The files of the game ---

def fetch(url, path, sha1):
    if path.is_file() and hashlib.sha1(path.read_bytes()).hexdigest() == sha1:
        return path
    for attempt in range(4):
        try:
            with urllib.request.urlopen(url, timeout=60) as response:
                data = response.read()
            if hashlib.sha1(data).hexdigest() == sha1:
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(data)
                return path
            problem = "wrong checksum"
        except OSError as error:
            problem = error
        time.sleep(2 ** attempt)
    raise Stop(f"Could not download {url}: {problem}")


def is_for_macos(library):
    allowed = "rules" not in library
    for rule in library.get("rules", []):
        if rule.get("os", {}).get("name", "osx") == "osx":
            allowed = rule["action"] == "allow"
    return allowed


def is_lwjgl(library):
    return library["name"].startswith("org.lwjgl:")


def choose_downloads(version, newer_version, architecture):
    """The jars for the class path, and those with libraries to unpack."""
    kinds = ([], ["natives-macos-arm64" if architecture == "arm64" else "natives-macos"])
    libraries = [library for library in version["libraries"] if is_for_macos(library)]
    modules = {library["name"].split(":")[1] for library in libraries if is_lwjgl(library)}
    libraries = [library for library in libraries if not is_lwjgl(library)]
    for library in newer_version["libraries"]:
        if is_lwjgl(library) and library["name"].split(":")[1] in modules and library["name"].split(":")[3:] in kinds:
            libraries.append(library)
    # A library with natives lists its jar a second time.
    artifacts = [library["downloads"]["artifact"] for library in libraries if "artifact" in library["downloads"]]
    jars = {artifact["path"]: artifact for artifact in artifacts}
    natives = [library["downloads"]["classifiers"][library["natives"]["osx"]] for library in libraries if "osx" in library.get("natives", {})]
    return list(jars.values()), natives


def is_needed_asset(name):
    # The newer LWJGL reports an error when the game sets its icon, and 1.16.1 ends because of that.
    if name.startswith(("icons/", "minecraft/icons/")):
        return False
    return not name.startswith(("minecraft/sounds/", "minecraft/lang/", "realms/lang/")) or name.endswith("/en_us.json")


def download_game(folder, architecture, game_version=VERSION, lwjgl_version=LWJGL_VERSION):
    """Returns the class path, the folder with the native libraries and the name of the asset index."""
    manifest_path = folder / "manifest.json"
    folder.mkdir(parents=True, exist_ok=True)
    with urllib.request.urlopen(MANIFEST, timeout=60) as response:
        manifest_path.write_bytes(response.read())
    versions = {version["id"]: version for version in json.loads(manifest_path.read_text())["versions"]}

    def read_version(name):
        return json.loads(fetch(versions[name]["url"], folder / f"{name}.json", versions[name]["sha1"]).read_text())

    version = read_version(game_version)
    jars, natives = choose_downloads(version, read_version(lwjgl_version), architecture)

    index = version["assetIndex"]
    index_path = fetch(index["url"], folder / "assets/indexes" / f"{index['id']}.json", index["sha1"])
    objects = json.loads(index_path.read_text())["objects"]
    hashes = {entry["hash"] for name, entry in objects.items() if is_needed_asset(name)}

    client = version["downloads"]["client"]
    jobs = [(client["url"], folder / f"client-{game_version}.jar", client["sha1"])]
    jobs += [(jar["url"], folder / "libraries" / jar["path"], jar["sha1"]) for jar in jars + natives]
    jobs += [(f"https://resources.download.minecraft.net/{sha1[:2]}/{sha1}", folder / "assets/objects" / sha1[:2] / sha1, sha1)
             for sha1 in sorted(hashes)]
    with ThreadPoolExecutor(16) as pool:
        list(pool.map(lambda job: fetch(*job), jobs))

    natives_folder = folder / f"natives-{architecture}"
    shutil.rmtree(natives_folder, ignore_errors=True)
    natives_folder.mkdir()
    for native in natives:
        with zipfile.ZipFile(folder / "libraries" / native["path"]) as archive:
            for name in archive.namelist():
                if name.endswith((".dylib", ".jnilib")):
                    (natives_folder / Path(name).name).write_bytes(archive.read(name))
    return [folder / f"client-{game_version}.jar"] + [folder / "libraries" / jar["path"] for jar in jars], natives_folder, index["id"]


def write_square(path):
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    rows = (b"\0" + bytes(CYAN) * IMAGE_SIZE) * IMAGE_SIZE
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", IMAGE_SIZE, IMAGE_SIZE, 8, 2, 0, 0, 0)) +
                     chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


# --- Pictures of the window ---

class Picture:
    """The window without its title bar. Every second pixel in both directions is enough."""

    def __init__(self, data, content_height_per_width):
        offset, = struct.unpack_from("<I", data, 10)
        self.width, height, _, bits = struct.unpack_from("<iiHH", data, 18)
        self.height = round(self.width * content_height_per_width)
        size = bits // 8
        stride = (self.width * size + 3) // 4 * 4
        self.rows = []
        for y in range(abs(height) - self.height, abs(height), 2):
            start = offset + stride * (abs(height) - 1 - y if height > 0 else y)
            row = data[start:start + self.width * size]
            self.rows.append(list(zip(row[2::size * 2], row[1::size * 2], row[0::size * 2])))

    def part(self, left, top, right, bottom):
        """The pixels between shares of the width and the height"""
        count = len(self.rows)
        for row in self.rows[int(count * top):int(count * bottom)]:
            yield from row[int(len(row) * left):int(len(row) * right)]

    def pixel(self, x, y):
        return self.rows[int(y) // 2][int(x) // 2]

    def count(self, color, area=(0, 0, 1, 1)):
        """The number of real pixels close to a color. A display profile shifts colors a little."""
        return 4 * sum(all(abs(a - b) <= 70 for a, b in zip(pixel, color)) for pixel in self.part(*area))

    def share(self, color, area=(0, 0, 1, 1)):
        return self.count(color, area) / (4 * sum(1 for _ in self.part(*area)))

    def is_plain(self):
        pixels = list(self.part(0, 0, 1, 1))
        return max(pixels.count(color) for color in set(pixels[::997])) > len(pixels) / 2


def difference(first, second, area=(0, 0, 1, 1)):
    """The share of pixels that changed clearly"""
    pairs = list(zip(first.part(*area), second.part(*area)))
    return sum(any(abs(a - b) > 40 for a, b in zip(*pair)) for pair in pairs) / len(pairs)


# --- The game ---

class Game:
    version, lwjgl_version = VERSION, LWJGL_VERSION
    options = OPTIONS
    java_arguments, game_arguments = ("-XstartOnFirstThread",), ()
    window_library = "libglfw.dylib"
    atlas = "textures/atlas/blocks.png-atlas"

    def __init__(self, architecture, package, java_home, tests, output):
        self.architecture, self.package, self.java_home, self.tests, self.output = architecture, package, java_home, tests, output
        self.folder = output / "game"
        self.toolscreen = self.folder / "toolscreen"
        self.failures = 0
        self.density = 1.0
        self.pictures = 0
        self.started = time.monotonic()

    def expect(self, condition, message):
        print(f"{'ok' if condition else 'FAILED'}: {message} [{time.monotonic() - self.started:.0f} s]", flush=True)
        self.failures += not condition

    def drive(self, *arguments):
        result = subprocess.run([self.tests / "toolscreen_game_driver", *map(str, arguments)], capture_output=True, text=True, timeout=30)
        return result.stdout.strip() if result.returncode == 0 else ""

    def wait_for(self, what, seconds, condition, pause=0.5):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            if self.process.poll() is not None:
                raise Stop(f"The game ended with {self.process.returncode} while waiting for: {what}.")
            result = condition()
            if result:
                return result
            time.sleep(pause)
        return None

    def need(self, what, seconds, condition, pause=0.5):
        result = self.wait_for(what, seconds, condition, pause)
        if not result:
            raise Stop(f"Not within {seconds} s: {what}.")
        self.expect(True, what)
        return result

    def read_log(self, path):
        return path.read_text(errors="replace") if path.is_file() else ""

    def game_log(self):
        return self.read_log(self.folder / "logs/latest.log")

    def toolscreen_log(self):
        return self.read_log(self.toolscreen / "logs/latest.log")

    def mode(self):
        return self.read_log(self.toolscreen / "mode.txt").strip()

    def settings(self):
        return CONFIG.replace("IMAGE_PATH", str(self.output / "square.png"))

    def start(self):
        class_path, natives, asset_index = download_game(self.output.parent / "minecraft", self.architecture, self.version, self.lwjgl_version)
        shutil.rmtree(self.folder, ignore_errors=True)
        self.toolscreen.mkdir(parents=True)  # Toolscreen then keeps its settings here
        write_square(self.output / "square.png")
        (self.toolscreen / "config.toml").write_text(self.settings())
        (self.folder / "options.txt").write_text(self.options)
        command = [
            next(self.package.rglob("toolscreen-wrapper")), self.java_home / "bin/java", f"-agentpath:{self.tests / 'software_opengl.dylib'}",
            "-Xmx2G", *self.java_arguments,
            f"-Djava.library.path={natives}", "-cp", ":".join(map(str, class_path)), "net.minecraft.client.main.Main",
            "--username", "Player", "--version", self.version, "--gameDir", self.folder, "--assetsDir", self.output.parent / "minecraft/assets",
            "--assetIndex", asset_index, "--uuid", "0" * 32, "--accessToken", "0", "--userType", "legacy", "--versionType", "release",
            "--width", WIDTH, "--height", HEIGHT, *self.game_arguments,
        ]
        self.console = open(self.output / "console.log", "wb")
        self.process = self.launch(list(map(str, command)))

    def launch(self, command):
        return subprocess.Popen(command, cwd=self.folder, stdin=subprocess.DEVNULL, stdout=self.console, stderr=subprocess.STDOUT)

    def window(self):
        values = self.drive("window", self.process.pid).split()
        return [int(value) for value in values] if len(values) == 5 else None

    def capture(self, name=None):
        """A picture of the window. With a name it is kept."""
        window = self.need_window()
        path = self.output / "window.bmp"
        path.unlink(missing_ok=True)
        subprocess.run(["/usr/sbin/screencapture", "-x", "-o", f"-l{window[0]}", "-t", "bmp", path], timeout=30, check=False)
        if not path.is_file():
            raise Stop("macOS made no picture of the window. Is Screen Recording allowed?")
        picture = Picture(path.read_bytes(), HEIGHT / WIDTH)
        self.density = picture.width / window[3]
        if name:
            self.pictures += 1
            self.keep(path, f"{self.pictures}-{name}")
        return picture

    def keep(self, path, name):
        subprocess.run(["/usr/bin/sips", "-s", "format", "png", path, "--out", self.output / f"{name}.png"], stdout=subprocess.DEVNULL,
                       timeout=30, check=False)

    def need_window(self):
        window = self.window()
        if not window:
            raise Stop("The game has no window.")
        return window

    def click(self, x, y):
        """Clicks a point of Minecraft's own units, which count from the center for x, and from the bottom for a negative y."""
        _, left, top, width, height = self.need_window()
        scale = GUI_SCALE / self.density
        self.drive("click", round(left + width / 2 + x * scale),
                   round(top + height + y * scale if y < 0 else top + height - HEIGHT + y * scale))

    def key(self, *arguments):
        self.drive("key", *arguments)

    def check_modes(self, where):
        self.key(KEY_J)
        self.expect(self.wait_for("the Thin mode", 5, lambda: self.mode() == "Thin"), f"{where}: the hotkey switches to Thin")
        time.sleep(1.5)
        picture = self.capture(f"{where}-thin")
        sides = 1 - THIN_WIDTH / picture.width
        shown = picture.share(MAGENTA)
        self.expect(abs(shown - sides) < 0.1, f"{where}: the background fills {shown:.0%} of the window (expected {sides:.0%})")
        self.expect(picture.share(MAGENTA, (0.45, 0.1, 0.55, 0.9)) < 0.05, f"{where}: the game is in the middle")
        self.expect_square(picture, f"{where}, Thin")
        self.key(KEY_J)
        self.expect(self.wait_for("the Fullscreen mode", 5, lambda: self.mode() == "Fullscreen"), f"{where}: the hotkey switches back")
        time.sleep(1.5)
        self.expect(self.capture().share(MAGENTA) < 0.02, f"{where}: the game fills the window again")

    def expect_square(self, picture, where):
        found = picture.count(CYAN, (0.85, 0, 1, 0.25))
        self.expect(abs(found - IMAGE_SIZE ** 2) < IMAGE_SIZE ** 2 * 0.15, f"{where}: the image overlay has {found} pixels")

    def check_settings(self, where, is_still):
        before = self.capture()
        self.key(KEY_I, "control")
        time.sleep(2)
        shown = self.capture(f"{where}-settings")
        changed = difference(before, shown, (0.2, 0.2, 0.8, 0.8))
        self.expect(changed > 0.5, f"{where}: Ctrl+I opens the settings ({changed:.0%} changed)")
        self.key(KEY_I, "control")
        time.sleep(1.5)
        after = self.capture()
        changed = difference(shown, after, (0.2, 0.2, 0.8, 0.8))
        self.expect(changed > 0.5, f"{where}: Ctrl+I closes them ({changed:.0%} changed)")
        if is_still:
            changed = difference(before, after)
            self.expect(changed < 0.2, f"{where}: the picture is as before ({changed:.0%} changed)")

    def look_around(self, when, x, y):
        self.drive("move", 20, 0)  # The game ignores the first event after it hides the cursor
        time.sleep(0.5)
        first = self.capture()
        time.sleep(1)
        before = self.capture()
        still = difference(first, before)
        self.drive("move", x, y)
        time.sleep(1)
        changed = difference(before, self.capture())
        self.expect(changed > 0.1 + 2 * still, f"{when}: the mouse turns the camera ({changed:.0%} changed, {still:.0%} without it)")

    def reach_title(self):
        self.need("the game shows its window", 120, self.window)
        self.need("Toolscreen is active", 60, lambda: "Toolscreen is active" in self.toolscreen_log())
        self.need("the title screen shows", 180, lambda: self.atlas in self.game_log() and not self.capture().is_plain(), 2)
        time.sleep(5)  # It fades in
        _, left, top, width, _ = self.need_window()
        self.drive("click", left + width // 2, top + 10)  # The title bar, so that the game has the focus
        time.sleep(1)
        print(self.drive("status"), flush=True)

    def play(self):
        self.reach_title()
        self.expect_square(self.capture("title"), "title")
        self.check_modes("title")
        self.check_settings("title", False)

        # Singleplayer, which opens the page for a new world when there is none, and "Create New World"
        content = HEIGHT * self.density / GUI_SCALE
        self.click(0, content // 4 + 58)
        time.sleep(3)
        self.capture("new-world")
        self.click(-80, -18)
        self.need("the world loads", 300, lambda: "joined the game" in self.game_log(), 1)
        time.sleep(15)
        self.capture("world")
        self.look_around("world", 400, 300)  # Down as well, because the sky looks the same everywhere
        self.key(KEY_F3)
        time.sleep(2)
        found = self.capture("world-f3").count(GREEN, (0.2, 0.5, 0.8, 1))
        self.expect(found > 300, f"world: the mirror shows the F3 text ({found} pixels)")
        self.key(KEY_F3)
        self.check_modes("world")
        self.check_settings("world", True)
        self.look_around("after the settings", -400, -300)

        self.key(KEY_Q, "command")
        try:
            code = self.process.wait(60)
            self.expect(code == 0, f"the game ends normally ({code})")
        except subprocess.TimeoutExpired:
            self.expect(False, "the game ends within 60 s")
        self.expect("Saving chunks" in self.game_log(), "it saved the world")

    def java_output(self):
        return self.game_log()

    def check_logs(self):
        log = self.toolscreen_log()
        errors = [line for line in log.splitlines() if "ERROR" in line or "FATAL" in line]
        self.expect(not errors, "Toolscreen logs no error" + "".join(f"\n  {line}" for line in errors[:10]))
        # liblogger waits for the window, because output from before is not in this file.
        modules = [line.split("moduleLoaded ")[1].split()[0] for line in self.java_output().splitlines() if "moduleLoaded " in line]
        paths = [base64.b64decode(module).decode() for module in modules]
        self.expect("Running LibLogger" in self.java_output(), "latest.log has the start of liblogger")
        missing = [name for name in ("java", "libjvm.dylib", "liblogger.dylib", "Toolscreen.dylib", self.window_library)
                   if not any(path.endswith(f"/{name}") for path in paths)]
        self.expect(not missing and len(paths) == self.read_log(self.output / "console.log").count("moduleLoaded "),
                    f"and all {len(paths)} modules, without: {missing}")
        reports = [*self.folder.glob("hs_err*"), *self.folder.glob("crash-reports/*")]
        self.expect(not reports, "no crash report" + "".join(f"\n{path.read_text(errors='replace')[:3000]}" for path in reports[:1]))

    def run(self):
        print(self.drive("status"), flush=True)
        self.start()
        try:
            self.play()
        except Stop as problem:
            self.expect(False, str(problem))
            subprocess.run(["/usr/sbin/screencapture", "-x", self.output / "screen.png"], timeout=30, check=False)
            if self.process.poll() is None:
                self.process.send_signal(signal.SIGQUIT)  # Java writes what its threads do
                time.sleep(2)
        finally:
            if self.process.poll() is None:
                self.process.kill()
                self.process.wait()
            self.console.close()
            for source, name in ((self.toolscreen / "logs/latest.log", "toolscreen.log"), (self.folder / "logs/latest.log", "minecraft.log")):
                if source.is_file():
                    shutil.copy(source, self.output / name)
        self.check_logs()
        return self.failures


def main(kind=Game, usage=__doc__):
    if len(sys.argv) != 6 or sys.argv[1] not in ("x64", "arm64"):
        sys.exit(usage)
    paths = [Path(argument).resolve() for argument in sys.argv[2:]]
    paths[-1].mkdir(parents=True, exist_ok=True)
    try:
        failures = kind(sys.argv[1], *paths).run()
    except Stop as problem:
        print(f"FAILED: {problem}")
        failures = 1
    if failures:
        sys.exit(1)
    print("Minecraft works with Toolscreen.")


if __name__ == "__main__":
    main()
