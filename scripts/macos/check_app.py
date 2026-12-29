#!/usr/bin/env python3
"""Tests Toolscreen.app with real button presses: installing into instances of each launcher, updating and uninstalling.

check_app.py <unpacked package folder> <folder of the test programs> <output folder> [<Prism Launcher.app>]

It works in a home folder of its own, with made-up instances, and a server on this Mac stands in for GitHub. With Prism Launcher it
also checks that the installer closes and reopens it. It closes any Prism Launcher and MultiMC of this user. The program that runs
this needs the Accessibility and Screen Recording permissions.
"""
import hashlib
import json
import os
import plistlib
import shutil
import sqlite3
import subprocess
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

GENERAL = "[General]\nConfigVersion=1.2\nInstanceType=OneSix\n"
PRISM = {
    "Speedrun": GENERAL + 'name="Speedrun 1.16.1"\nOverrideCommands=false\n',
    "Practice": GENERAL + "name=Practice\nOverrideCommands=true\nWrapperCommand=/usr/bin/time\n",
}
AT_LAUNCHER = {"id": "1.16.1", "launcher": {"name": "Runs", "enableCommands": False, "preLaunchCommand": "own.sh", "maximumMemory": 4096}}
MCSR = {"displayName": "Ranked", "minecraftVersion": "1.16.1", "lwjglVersion": {"type": "lwjgl3"}, "options": {"maxMemory": 4096}}
MODRINTH = {"extra_launch_args": ["-Dtest=1"], "hooks": {"pre_launch": "echo hi"}}


# The settings of a player who had Toolscreen before
SETTINGS = "configVersion = 6\n"


class Stop(Exception):
    """The rest cannot run."""


class Server:
    """GitHub's answer about the latest release, and the package in it"""

    def __init__(self):
        self.answers = {}
        self.requests = []
        self.silent = False
        outer = self

        class Handler(BaseHTTPRequestHandler):
            def do_GET(self):
                outer.requests.append(self.path)
                while outer.silent:
                    time.sleep(0.2)
                data = outer.answers.get(self.path)
                self.send_response(200 if data is not None else 404)
                self.send_header("Content-Length", str(len(data or b"")))
                self.end_headers()
                self.wfile.write(data or b"")

            def log_message(self, *arguments):
                pass

        self.server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.address = f"http://127.0.0.1:{self.server.server_port}"
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def offer(self, version, package, digest=None):
        self.answers["/package.zip"] = package
        self.answers["/latest"] = json.dumps({"tag_name": f"v{version}", "assets": [
            {"name": f"Toolscreen-{version}-double-click-me.exe", "digest": "sha256:0", "browser_download_url": f"{self.address}/wrong"},
            {"name": f"Toolscreen-{version}-macos.zip", "digest": f"sha256:{digest or hashlib.sha256(package).hexdigest()}",
             "browser_download_url": f"{self.address}/package.zip"},
        ]}).encode()


class Check:
    def __init__(self, package, tests, output, prism):
        self.driver, self.output, self.prism = tests / "toolscreen_game_driver", output, prism
        # A copy, because the test marks files in it
        self.package = output / "package" / package.name
        shutil.rmtree(self.package.parent, ignore_errors=True)
        shutil.copytree(package, self.package, symlinks=True)
        self.app = self.package / "Toolscreen.app"
        self.home = output / "home"
        self.target = self.home / ".config/toolscreen/dylibs"
        self.wrapper = f"{self.target}/toolscreen-wrapper"
        self.prism_data = self.home / "Library/Application Support/PrismLauncher"
        self.instances = self.prism_data / "instances"
        self.at_launcher = self.home / "ATLauncher/instances/Runs"
        self.mcsr = self.home / "mcsr/launcher/instances/Ranked"
        self.modrinth = self.home / "Library/Application Support/ModrinthApp/profiles/Caf\u00e9"
        self.version = (self.app / "Contents/Resources/files/VERSION").read_text().strip()
        self.server = Server()
        self.environment = {**os.environ, "HOME": str(self.home), "TOOLSCREEN_UPDATE_URL": f"{self.server.address}/latest"}
        self.failures = self.pictures = 0
        self.processes = []

    def expect(self, condition, message):
        print(f"{'ok' if condition else 'FAILED'}: {message}", flush=True)
        self.failures += not condition

    def wait_for(self, condition, seconds=20):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            if result := condition():
                return result
            time.sleep(0.3)
        return None

    def drive(self, *arguments):
        result = subprocess.run([self.driver, *map(str, arguments)], capture_output=True, text=True, timeout=40)
        return result.stdout if result.returncode == 0 else None

    def describe(self, process):
        """In one line, which the summary of the run shows"""
        report = self.output / "sample.txt"  # Where each thread is
        subprocess.run(["/usr/bin/sample", str(process.pid), "1", "-mayDie", "-file", report], capture_output=True, timeout=60, check=False)
        if report.is_file():
            stack = [line.strip(" +!:|") for line in report.read_text(errors="replace").splitlines() if line.startswith("    ")]
            print("FAILED: main thread: " + " / ".join(stack[:45])[:3300], flush=True)
        ended = process.poll() if process in self.processes else None
        logs = " | ".join(log.read_text(errors="replace")[-600:] for log in sorted(self.output.glob("program-*.log"))[-1:])
        reports = Path.home().glob("Library/Logs/DiagnosticReports/Toolscreen*")
        text = f"It shows: {self.drive('texts', process.pid)}; exit code: {ended}; window: {self.drive('window', process.pid)}; output: {logs}; crash reports: {[report.name for report in reports]}"
        return " / ".join(text.splitlines())

    def need_text(self, process, text, seconds=20):
        if not self.wait_for(lambda: text in (self.drive("texts", process.pid) or ""), seconds):
            raise Stop(f"The window does not show: {text}. {self.describe(process)}")
        self.expect(True, f"the window shows: {text}")

    def press(self, process, title):
        if not self.wait_for(lambda: self.drive("press", process.pid, title) is not None, 10):
            raise Stop(f"There is no button {title}. {self.describe(process)}")

    def capture(self, process, name):
        window = (self.drive("window", process.pid) or "").split()
        if window:
            self.pictures += 1
            subprocess.run(["/usr/sbin/screencapture", "-x", f"-l{window[0]}", self.output / f"{self.pictures}-{name}.png"], timeout=30, check=False)

    def start(self, *command, environment=None):
        process = subprocess.Popen(list(map(str, command)), env=environment or self.environment, stdin=subprocess.DEVNULL,
                                   stdout=open(self.output / f"program-{len(self.processes) + 1}.log", "wb"), stderr=subprocess.STDOUT)
        self.processes.append(process)
        return process

    def config(self, name):
        return (self.instances / name / "instance.cfg").read_text()

    def installed_version(self):
        path = self.target / "VERSION"
        return path.read_text().strip() if path.is_file() else None

    def app_version(self):
        return plistlib.loads((self.target / "Toolscreen.app/Contents/Info.plist").read_bytes())["CFBundleShortVersionString"]

    def make_package(self, version):
        """The same package, with another version"""
        folder = self.output / f"package-{version}"
        shutil.rmtree(folder, ignore_errors=True)
        shutil.copytree(self.package, folder / self.package.name, symlinks=True)
        app = folder / self.package.name / "Toolscreen.app"
        (app / "Contents/Resources/files/VERSION").write_text(f"{version}\n")
        info = app / "Contents/Info.plist"
        info.write_bytes(plistlib.dumps({**plistlib.loads(info.read_bytes()), "CFBundleShortVersionString": version}))
        subprocess.run(["/usr/bin/codesign", "--force", "--sign", "-", app], check=True, capture_output=True)
        archive = folder / "package.zip"
        subprocess.run(["/usr/bin/ditto", "-c", "-k", "--keepParent", folder / self.package.name, archive], check=True)
        data = archive.read_bytes()
        shutil.rmtree(folder)
        return data

    # --- The parts of the test ---

    def prepare(self):
        shutil.rmtree(self.home, ignore_errors=True)
        for name, text in PRISM.items():
            (self.instances / name / "minecraft").mkdir(parents=True)
            (self.instances / name / "instance.cfg").write_text(text)
        (self.prism_data / "prismlauncher.cfg").write_text("[General]\nConfigVersion=1.3\nInstanceDir=instances\nLanguage=en_US\n")
        for folder, content in ((self.at_launcher, AT_LAUNCHER), (self.mcsr, MCSR)):
            folder.mkdir(parents=True)
            (folder / "instance.json").write_text(json.dumps(content))
        self.modrinth.mkdir(parents=True)
        with sqlite3.connect(self.modrinth.parent.parent / "app.db") as database:
            database.executescript("CREATE TABLE instances (id TEXT PRIMARY KEY, path TEXT); CREATE TABLE settings (hook_wrapper TEXT);"
                                   "CREATE TABLE instance_launch_overrides (instance_id TEXT PRIMARY KEY, overrides BLOB);"
                                   "INSERT INTO instances VALUES ('one', 'Caf\u00e9'); INSERT INTO settings VALUES (NULL)")
            database.execute("INSERT INTO instance_launch_overrides VALUES ('one', ?)", (json.dumps(MODRINTH),))
        database.close()
        self.target.parent.mkdir(parents=True)
        (self.target.parent / "config.toml").write_text(SETTINGS)
        java = self.home / "java"  # Writes down how it was called
        java.write_text(f'#!/bin/sh\nif [ -n "$TOOLSCREEN_CHECK_ONLY" ]; then echo \'openjdk version "17"\'; exit; fi\n'
                        f'printf "%s\\n" "$@" >"{self.home}/java-arguments"\n')
        java.chmod(0o755)
        # As after a download
        for library in (self.app / "Contents/Resources/files").glob("*.dylib"):
            subprocess.run(["/usr/bin/xattr", "-w", "com.apple.quarantine", "0083;00000000;Safari;", library], check=True)
        self.server.offer(self.version, b"")

    def open_in(self, folder):
        """The player puts the app into a folder and double-clicks it"""
        shutil.rmtree(folder / "Toolscreen.app", ignore_errors=True)
        shutil.copytree(self.app, folder / "Toolscreen.app", symlinks=True)
        return self.start(folder / "Toolscreen.app/Contents/MacOS/Toolscreen")

    def expect_end(self, window, code):
        self.expect(self.wait_for(lambda: window.poll() is not None) and window.returncode == code, f"the installer ends with {code}")

    def uninstall_from(self, window):
        self.press(window, "Uninstall")
        self.need_text(window, "Uninstall Toolscreen from this instance?")
        self.press(window, "Cancel")
        self.need_text(window, "Installation completed")
        self.press(window, "Uninstall")
        self.need_text(window, "Toolscreen will be removed from ")
        self.press(window, "Uninstall")
        self.need_text(window, "Toolscreen is uninstalled")

    def close(self, window):
        self.press(window, "Done")
        self.expect_end(window, 0)

    def install(self):
        window = self.open_in(self.home)
        self.need_text(window, "Move this file into your instance folder")
        self.need_text(window, "Modrinth App:")
        self.capture(window, "setup-required")
        self.press(window, "Close")
        self.expect_end(window, 1)
        self.expect(not self.target.exists(), "outside an instance nothing is installed")

        window = self.open_in(self.instances / "Speedrun")
        self.need_text(window, "Installation completed", 60)
        self.need_text(window, f"Speedrun now has Toolscreen {self.version}")
        self.capture(window, "installed")
        self.expect(self.installed_version() == self.version, "the files are in place")
        self.expect((self.target / "Toolscreen.app/Contents/MacOS/Toolscreen").is_file(), "with the app for updates")
        self.expect(f"\nWrapperCommand={self.wrapper}\n" in self.config("Speedrun") and "OverrideCommands=true" in self.config("Speedrun"),
                    "the instance has the wrapper command")
        self.expect(self.config("Practice") == PRISM["Practice"], "the other instance is as before")
        marked = subprocess.run(["/usr/bin/xattr", "-r", "-p", "com.apple.quarantine", self.target], capture_output=True, text=True).stdout
        self.expect(not marked, "nothing is in quarantine")
        self.press(window, "Done")
        self.expect_end(window, 0)

        window = self.open_in(self.instances / "Practice/minecraft")
        self.need_text(window, f"Practice now has Toolscreen {self.version}", 60)
        self.expect(f"\nWrapperCommand=/usr/bin/time {self.wrapper}\n" in self.config("Practice"), "its own command stays, also from the game folder")
        self.uninstall_from(window)
        self.close(window)
        self.expect(self.config("Practice") == PRISM["Practice"], "Uninstall brings the old settings back")
        self.expect(self.wrapper in self.config("Speedrun"), "and leaves the other instance alone")

        (self.instances / "Practice").chmod(0o555)
        window = self.start(self.instances / "Practice/minecraft/Toolscreen.app/Contents/MacOS/Toolscreen")
        self.need_text(window, "Toolscreen could not be installed", 60)
        self.capture(window, "failed")
        self.press(window, "Close")
        self.expect_end(window, 1)
        (self.instances / "Practice").chmod(0o755)

        config = self.instances / "Practice/instance.cfg"
        config.chmod(0o444)
        window = self.start(self.instances / "Practice/minecraft/Toolscreen.app/Contents/MacOS/Toolscreen")
        self.need_text(window, "Access to instance.cfg was denied.", 60)
        self.press(window, "Close")
        self.expect_end(window, 1)
        config.chmod(0o644)
        window = self.start(self.instances / "Practice/minecraft/Toolscreen.app/Contents/MacOS/Toolscreen")
        self.need_text(window, "Installation completed", 60)
        self.uninstall_from(window)
        self.close(window)

        # An instance somewhere else, whose launcher settings are not known
        other = self.home / "Other disk/Linked"
        other.mkdir(parents=True)
        (other / "instance.cfg").write_text(PRISM["Speedrun"])
        window = self.open_in(other)
        self.need_text(window, "Installation completed", 60)
        self.uninstall_from(window)
        self.close(window)
        self.expect((other / "instance.cfg").read_text() == PRISM["Speedrun"], "Uninstall works without the settings of the launcher")

    def install_json(self, folder, original, launcher, program, read, name):
        """ATLauncher and MCSR Launcher: the player closes the launcher"""
        config = folder / "instance.json"
        running = subprocess.Popen(["/bin/sh", "-c", "sleep 300; :", program])
        window = self.open_in(folder)
        self.need_text(window, f"Close {launcher} first")
        self.capture(window, f"{name}-running")
        self.press(window, "Install")
        time.sleep(1)
        self.need_text(window, f"Close {launcher} first")
        self.expect(json.loads(config.read_text()) == original, "nothing changes while it runs")
        subprocess.run(["/usr/bin/pkill", "-P", str(running.pid)], check=False)
        running.kill()
        running.wait()
        self.press(window, "Install")
        self.need_text(window, "Installation completed", 60)
        self.expect(read(json.loads(config.read_text())) == self.wrapper, f"{launcher}: the instance has the wrapper command")
        self.uninstall_from(window)
        self.close(window)
        self.expect(json.loads(config.read_text()) == original, f"{launcher}: Uninstall brings the old settings back")

    def refuse_home(self):
        """MCSR Launcher cannot run a wrapper from a path with a space, and Java cannot load an agent from one with a ="""
        app = self.instances / "Speedrun/Toolscreen.app/Contents/MacOS/Toolscreen"
        before = self.config("Speedrun")
        for name in ("my home", "home=1"):
            home = self.output / name
            home.mkdir(exist_ok=True)
            window = self.start(app, environment={**self.environment, "HOME": str(home)})
            self.need_text(window, "Something went wrong: The path of your home folder has a space or a special character")
            self.capture(window, "home-folder")
            self.press(window, "Close")
            self.expect_end(window, 1)
            self.expect(not (home / ".config").exists() and self.config("Speedrun") == before, f"nothing changes with the home folder {name}")

    def refuse_json(self):
        config = self.at_launcher / "instance.json"
        config.write_text(json.dumps({"game_configuration": {}}))
        window = self.open_in(self.at_launcher)
        self.need_text(window, "GDLauncher is not supported")
        self.press(window, "Close")
        self.expect_end(window, 1)
        config.write_text(json.dumps(AT_LAUNCHER))

        shared = self.at_launcher.parent.parent / "configs/ATLauncher.json"
        before = shared.read_text() if shared.exists() else None
        shared.parent.mkdir(exist_ok=True)
        shared.write_text("{ damaged")
        window = self.start(self.at_launcher / "Toolscreen.app/Contents/MacOS/Toolscreen")
        self.need_text(window, "Something went wrong: Could not change ")
        self.press(window, "Close")
        self.expect_end(window, 1)
        self.expect(json.loads(config.read_text()) == AT_LAUNCHER, "damaged settings of the launcher: the instance stays as it was")
        if before is None:
            shared.unlink()
        else:
            shared.write_text(before)

    def read_modrinth(self):
        database = sqlite3.connect(self.modrinth.parent.parent / "app.db")
        kind, data = database.execute("SELECT typeof(overrides), CAST(overrides AS BLOB) FROM instance_launch_overrides").fetchone()
        database.close()
        return kind, data

    def install_modrinth(self):
        window = self.open_in(self.modrinth)
        self.need_text(window, "Installation completed", 60)
        kind, data = self.read_modrinth()
        # Its binary JSON has the texts as they are.
        self.expect(kind == "blob" and self.wrapper.encode() in data, "Modrinth App: the instance has the wrapper command")
        self.expect(b"-Dtest=1" in data and b"echo hi" in data, "and keeps its other settings")
        self.uninstall_from(window)
        self.close(window)
        data = self.read_modrinth()[1]
        self.expect(b"wrapper" not in data and b"-Dtest=1" in data and b"echo hi" in data, "Modrinth App: Uninstall removes only that")

    def use_prism(self):
        """The real launcher: closed for the change, and opened again with the same data folder"""
        def find():
            found = subprocess.run(["/usr/bin/pgrep", "-fl", "/prismlauncher --dir"], capture_output=True, text=True).stdout.split(maxsplit=1)
            return found if len(found) == 2 else None

        subprocess.run(["/usr/bin/open", "-n", self.prism, "--args", "--dir", self.prism_data], check=True)
        first = self.wait_for(find)
        time.sleep(4)
        window = self.open_in(self.instances / "Practice")
        self.need_text(window, "Installation completed", 60)
        self.expect(first and not find(), "Prism Launcher is closed")
        self.expect(self.wrapper in self.config("Practice"), "and did not overwrite the change")
        self.press(window, "Done")
        self.expect_end(window, 0)
        second = self.wait_for(find)
        self.expect(second and second[0] != first[0] and second[1].strip().endswith(f"--dir {self.prism_data}"), f"it opens again: {second}")
        time.sleep(4)
        self.expect(self.wrapper in self.config("Practice"), "and keeps the wrapper command")
        window = self.open_in(self.instances / "Practice")
        self.need_text(window, "Installation completed", 60)
        self.uninstall_from(window)
        self.press(window, "Done")
        self.expect_end(window, 0)
        last = self.wait_for(find)
        self.expect(last and self.wrapper not in self.config("Practice"), "Uninstall opens it again as well")
        if last:
            subprocess.run(["/bin/kill", "-9", last[0]], check=False)

    def launch(self, update_url=None):
        """Starts the game as a launcher does"""
        arguments = self.home / "java-arguments"
        arguments.unlink(missing_ok=True)
        environment = ["/usr/bin/env", f"TOOLSCREEN_UPDATE_URL={update_url}"] if update_url else []
        return self.start(*environment, self.target / "toolscreen-wrapper", self.home / "java", "-version"), arguments

    def find_dialog(self, launcher):
        """The app that the wrapper runs"""
        def find():
            children = subprocess.run(["/usr/bin/pgrep", "-P", str(launcher.pid)], capture_output=True, text=True).stdout.split()
            return next((child for child in children if self.drive("window", child)), None)

        child = self.wait_for(find)
        if not child:
            raise Stop("No dialog came up before the game.")
        return type("Dialog", (), {"pid": int(child)})

    def expect_game(self, launcher, arguments, version, message, seconds=30):
        started = self.wait_for(lambda: launcher.poll() is not None, seconds) and arguments.is_file()
        text = arguments.read_text() if started else ""
        self.expect(text == f"-agentpath:{self.target}/liblogger.dylib\n-agentpath:{self.target}/Toolscreen.dylib\n-version\n" and self.installed_version() == version, message)

    def update(self):
        launcher, arguments = self.launch()
        self.expect_game(launcher, arguments, self.version, "without an update the game starts at once", 8)
        self.expect("/latest" in self.server.requests, "after the wrapper looked for one")

        newer = self.make_package("99.0.0")
        self.server.offer("99.0.0", newer)
        launcher, arguments = self.launch()
        dialog = self.find_dialog(launcher)
        self.need_text(dialog, "Toolscreen 99.0.0 is available")
        self.capture(dialog, "update-dialog")
        self.expect(not arguments.exists(), "the game waits for the answer")
        self.press(dialog, "Not now")
        self.expect_game(launcher, arguments, self.version, "Not now starts the game with the old version")

        self.server.offer("99.0.0", newer, "0" * 64)
        launcher, arguments = self.launch()
        self.press(self.find_dialog(launcher), "Update")
        dialog = self.find_dialog(launcher)
        self.need_text(dialog, "The update did not work")
        self.capture(dialog, "update-damaged")
        self.press(dialog, "OK")
        self.expect_game(launcher, arguments, self.version, "a damaged download changes nothing, and the game starts")

        self.server.offer("99.0.0", newer)
        launchers = [self.launch() for _ in range(2)]
        for dialog in [self.find_dialog(launcher) for launcher, _ in launchers]:
            self.press(dialog, "Update")
        for launcher, arguments in launchers:
            self.expect_game(launcher, arguments, "99.0.0", "Update installs the new version and starts the game, also twice at once", 90)
        self.expect(self.app_version() == "99.0.0", "the installed app is the new one")
        self.expect(not list(self.target.glob(".new.*")), "no temporary files are left")
        launcher, arguments = self.launch()
        self.expect_game(launcher, arguments, "99.0.0", "the next start has no question", 8)

        self.server.answers.clear()
        window = self.open_in(self.instances / "Practice")
        self.need_text(window, "Installation completed", 60)
        self.expect(self.installed_version() == "99.0.0" and self.app_version() == "99.0.0", "an older app leaves the newer files alone")
        self.expect(self.wrapper in self.config("Practice"), "and turns the instance on")
        self.uninstall_from(window)
        self.close(window)
        launcher, arguments = self.launch()
        self.expect_game(launcher, arguments, "99.0.0", "the game starts when GitHub has no release", 8)
        launcher, arguments = self.launch("http://127.0.0.1:9/latest")
        self.expect_game(launcher, arguments, "99.0.0", "the game starts without a connection", 8)
        self.server.silent = True
        launcher, arguments = self.launch()
        self.expect_game(launcher, arguments, "99.0.0", "the game starts when GitHub does not answer", 9)
        self.server.silent = False

    def uninstall(self):
        """Everything, with the script"""
        script = self.target / "Toolscreen.app/Contents/Resources/install.sh"
        with (self.target / "instances.txt").open("a") as registry:
            registry.write(f"{self.home / 'ATLauncher'}\n")  # No instance any more
        result = subprocess.run(["/bin/bash", script, "--uninstall"], env=self.environment, capture_output=True, text=True)
        self.expect(result.returncode == 0, f"install.sh --uninstall works: {result.stderr.strip()}")
        left = sorted(path.name for path in self.target.iterdir())
        self.expect(left == ["toolscreen-wrapper"], f"only the wrapper is left: {left}")
        self.expect((self.target.parent / "config.toml").read_text() == SETTINGS, "and the settings")
        # Prism Launcher sorts the file and adds to it.
        text = self.config("Speedrun")
        self.expect("WrapperCommand" not in text and "OverrideCommands=false" in text, "the instance is as before")
        launcher, arguments = self.launch()
        self.wait_for(lambda: launcher.poll() is not None)
        self.expect(arguments.is_file() and arguments.read_text() == "-version\n", "a leftover wrapper command starts the game without Toolscreen")

    def run(self):
        try:
            self.prepare()
            self.install()
            self.refuse_home()
            self.refuse_json()
            self.install_json(self.at_launcher, AT_LAUNCHER, "ATLauncher", "ATLauncher.jar", lambda config: config["launcher"]["wrapperCommand"], "atlauncher")
            self.install_json(self.mcsr, MCSR, "MCSR Launcher", "MCSRLauncher.jar", lambda config: config["options"]["wrapperCommand"], "mcsr")
            self.install_modrinth()
            if self.prism:
                self.use_prism()
            self.update()
            self.uninstall()
        except Stop as problem:
            self.expect(False, str(problem))
            subprocess.run(["/usr/sbin/screencapture", "-x", self.output / "screen.png"], timeout=30, check=False)
        finally:
            for process in self.processes:
                if process.poll() is None:
                    process.kill()
        return self.failures


def main():
    if len(sys.argv) not in (4, 5):
        sys.exit(__doc__)
    package, tests, output, prism = [Path(argument).resolve() for argument in sys.argv[1:]] + [None] * (5 - len(sys.argv))
    output.mkdir(parents=True, exist_ok=True)
    if Check(package, tests, output, prism).run():
        sys.exit(1)
    print("Toolscreen.app works.")


if __name__ == "__main__":
    main()
