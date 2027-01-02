#!/usr/bin/env python3
"""Tests Toolscreen.app with real button presses: installing into instances of each launcher, updating and uninstalling.

check_app.py <unpacked package folder> <folder of the test programs> <output folder> [<Prism Launcher.app>] [--jar <Toolscreen.jar> <java home>...]

With --jar, the player double-clicks the .jar instead of the app, with a different Java each time. It has to contain the same package.
check_instances.py tests the many states that an instance can be in, without windows. It works in a home folder of its own, with made-up instances, and a server on this Mac stands in for GitHub. With Prism Launcher it
also checks that the installer closes and reopens it. Pass a copy opened from Downloads without moving it in Finder to test App Translocation.
It closes any Prism Launcher and MultiMC of this user. The program that runs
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
import unicodedata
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


class JarWindow:
    """The app that a .jar has started. The .jar ends with its exit code."""

    def __init__(self, process, pid):
        self.process, self.pid = process, pid

    def poll(self):
        return self.process.poll()

    @property
    def returncode(self):
        return self.process.returncode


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
    def __init__(self, package, tests, output, prism, jar=None, javas=()):
        self.jar, self.javas, self.jar_starts = jar, javas, 0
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
        # macOS writes an accent in a file name in two characters.
        if not self.wait_for(lambda: text in unicodedata.normalize("NFC", self.drive("texts", process.pid) or ""), seconds):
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

    def start(self, *command, environment=None, folder=None):
        process = subprocess.Popen(list(map(str, command)), env=environment or self.environment, stdin=subprocess.DEVNULL, cwd=folder,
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

    def open_in(self, folder, keep=False, environment=None):
        """The player puts the app or the .jar into a folder and double-clicks it. keep: it is there already."""
        if self.jar:
            jar = folder / "Toolscreen-double-click-me.jar"
            if not keep:
                shutil.copyfile(self.jar, jar)
            return self.open_jar(jar, environment)
        if not keep:
            shutil.rmtree(folder / "Toolscreen.app", ignore_errors=True)
            shutil.copytree(self.app, folder / "Toolscreen.app", symlinks=True)
        return self.start(folder / "Toolscreen.app/Contents/MacOS/Toolscreen", environment=environment)

    def open_jar(self, jar, environment=None):
        java = self.javas[self.jar_starts % len(self.javas)]
        self.jar_starts += 1
        # The Finder passes no language and starts it in the root folder.
        variables = {"PATH": "/usr/bin:/bin:/usr/sbin:/sbin", **{name: value for name, value in (environment or self.environment).items() if name in ("HOME", "TMPDIR", "USER", "TOOLSCREEN_UPDATE_URL")}}
        process = self.start(java / "bin/java", "-jar", jar, environment=variables, folder="/")
        child = self.wait_for(lambda: self.find_window(process) or process.poll() is not None)
        if not child or child is True:
            raise Stop(f"The .jar shows no window with {java}. {self.describe(process)}")
        return JarWindow(process, int(child))

    def find_window(self, process):
        """The child of this process that has a window"""
        children = subprocess.run(["/usr/bin/pgrep", "-P", str(process.pid)], capture_output=True, text=True).stdout.split()
        return next((child for child in children if self.drive("window", child)), None)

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
        self.expect(f"\nWrapperCommand={self.wrapper}\n" in self.config("Practice"), "ours replaces its wrapper command, also from the game folder")
        self.uninstall_from(window)
        self.close(window)
        self.expect(self.config("Practice") == PRISM["Practice"], "Uninstall brings the old settings back")
        self.expect(self.wrapper in self.config("Speedrun"), "and leaves the other instance alone")

        (self.instances / "Practice").chmod(0o555)
        window = self.open_in(self.instances / "Practice/minecraft", keep=True)
        self.need_text(window, "Toolscreen could not be installed", 60)
        self.capture(window, "failed")
        self.press(window, "Close")
        self.expect_end(window, 1)
        (self.instances / "Practice").chmod(0o755)

        config = self.instances / "Practice/instance.cfg"
        config.chmod(0o444)
        window = self.open_in(self.instances / "Practice/minecraft", keep=True)
        self.need_text(window, "Access to instance.cfg was denied.", 60)
        self.press(window, "Close")
        self.expect_end(window, 1)
        config.chmod(0o644)
        window = self.open_in(self.instances / "Practice/minecraft", keep=True)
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

    def refuse(self, folder, *texts, picture=None, keep=False):
        """The installer says why it cannot do it, and changes nothing in the folder."""
        def read():
            return {path: path.read_bytes() for path in [*folder.glob("instance.*"), *folder.parent.parent.glob("app.db")] if path.is_file()}

        before = read()
        window = self.open_in(folder, keep)
        for text in texts:
            self.need_text(window, text, 60)
        if picture:
            self.capture(window, picture)
        self.press(window, "Close")
        self.expect_end(window, 1)
        self.expect(read() == before, "and the instance is as before")

    def install_again(self):
        before = self.config("Speedrun")
        window = self.open_in(self.instances / "Speedrun")
        self.need_text(window, "Installation completed", 60)
        self.close(window)
        self.expect(self.config("Speedrun") == before, "a second installation changes nothing in the instance")

        # Two at once, for different instances
        folders = [self.instances / name for name in ("First", "Second")]
        for folder in folders:
            folder.mkdir()
            (folder / "instance.cfg").write_text(PRISM["Speedrun"])
        windows = [self.open_in(folder) for folder in folders]
        for window, folder in zip(windows, folders):
            self.need_text(window, f"{folder.name} now has Toolscreen", 60)
            self.close(window)
        self.expect(all(self.wrapper in self.config(folder.name) for folder in folders) and self.installed_version() == self.version, "two installers at once both work")

        # Ours replaces the wrapper that the player had, and what a PC left does not stop the game.
        name = "Caf\u00e9 \u914d [1] $HOME 'x' 100%"
        folder = self.instances / name
        folder.mkdir()
        (folder / "instance.cfg").write_text(GENERAL + 'OverrideCommands=true\nWrapperCommand="\\"/My Tools/w.sh\\" -x"\nPreLaunchCommand="\\"$INST_DIR/Toolscreen.exe\\" --prelaunch"\n')
        window = self.open_in(folder)
        self.need_text(window, f"{name} now has Toolscreen", 60)
        self.capture(window, "odd-name")
        text = self.config(name)
        self.expect(f"\nWrapperCommand={self.wrapper}\n" in text and "PreLaunchCommand" not in text, f"own wrapper, command from a PC and an odd name: {text!r}")
        self.uninstall_from(window)
        self.close(window)
        self.expect('\nWrapperCommand="\\"/My Tools/w.sh\\" -x"\n' in self.config(name), "Uninstall brings the own wrapper back")
        for folder in (*folders, folder):
            shutil.rmtree(folder)

    def refuse_troubles(self):
        folder = self.instances / "Practice"
        subprocess.run(["/usr/bin/chflags", "uchg", folder / "instance.cfg"], check=True)
        self.refuse(folder, "Access to instance.cfg was denied.")
        subprocess.run(["/usr/bin/chflags", "nouchg", folder / "instance.cfg"], check=True)

        config = self.at_launcher / "instance.json"
        config.write_text('{"launcher": ')
        self.refuse(self.at_launcher, "Something went wrong: The settings of this instance are damaged:")
        config.write_text(json.dumps(AT_LAUNCHER))

        path = self.modrinth.parent.parent / "app.db"
        good = path.read_bytes()
        database = sqlite3.connect(path)
        database.execute("ALTER TABLE settings ADD COLUMN sandbox TEXT")
        database.execute("""UPDATE settings SET sandbox = '{"mode": "always"}'""")
        database.commit()
        database.close()
        self.refuse(self.modrinth, "Modrinth App runs this instance in a sandbox", "Turn off sandboxing for this instance", picture="sandbox")
        path.write_bytes(b"not a database" * 100)
        self.refuse(self.modrinth, "Toolscreen could not read this instance from Modrinth App.", picture="database")
        path.write_bytes(good)

        if not self.jar:
            library = folder / "Toolscreen.app/Contents/Resources/files/Toolscreen.dylib"
            shutil.rmtree(folder / "Toolscreen.app", ignore_errors=True)
            shutil.copytree(self.app, folder / "Toolscreen.app", symlinks=True)
            library.write_bytes(library.read_bytes()[:200000])
            self.refuse(folder, "Toolscreen.dylib is damaged. Download Toolscreen again.", keep=True, picture="damaged")
        shutil.rmtree(folder / "Toolscreen.app", ignore_errors=True)
        self.expect(self.installed_version() == self.version and (self.target / "Toolscreen.dylib").stat().st_size > 200000, "after all of that, the installed files are whole")

        before = json.loads(config.read_text())
        running = subprocess.Popen(["/bin/sh", "-c", "sleep 60; :", "ATLauncher.jar"])
        window = self.open_in(self.at_launcher)
        self.need_text(window, "Close ATLauncher first")
        self.press(window, "Cancel")
        self.expect_end(window, 1)
        self.expect(json.loads(config.read_text()) == before, "Cancel changes nothing")
        subprocess.run(["/usr/bin/pkill", "-P", str(running.pid)], check=False)
        running.kill()
        running.wait()

    def use_jar(self):
        """What only a .jar can get wrong"""
        for name in ("a+b %20 #1 \u00e9;x", "100%"):
            folder = self.instances / name
            (folder / ".minecraft").mkdir(parents=True)
            (folder / "instance.cfg").write_text(PRISM["Speedrun"])
            jar = folder / ".minecraft" / f"Toolscreen {name}.jar"
            shutil.copyfile(self.jar, jar)
            for _ in self.javas:
                window = self.open_jar(jar)
                self.need_text(window, f"{name} now has Toolscreen", 60)
                self.close(window)
            self.expect(self.wrapper in self.config(name), f"a .jar with an odd path works with each Java: {name}")
            shutil.rmtree(folder)
        def find_unpacked():
            return set(Path(os.environ.get("TMPDIR", "/tmp")).glob("toolscreen-installer*"))

        before = find_unpacked()
        window = self.open_in(self.instances / "Speedrun")
        self.need_text(window, "Installation completed", 60)
        self.expect(find_unpacked() > before, "it unpacks the app into the temporary folder")
        self.close(window)
        self.expect(find_unpacked() == before, "and leaves nothing there")
        for java in self.javas:  # An instance from a PC can still have it as the pre-launch command.
            result = subprocess.run([java / "bin/java", "-jar", self.jar], env={**self.environment, "INST_ID": "x"}, capture_output=True, text=True, timeout=30, check=False)
            self.expect(result.returncode == 0 and "does nothing on macOS" in result.stdout, "as a pre-launch command it lets the game start")

    def refuse_home(self):
        """MCSR Launcher cannot run a wrapper from a path with a space, and Java cannot load an agent from one with a ="""
        before = self.config("Speedrun")
        for name in ("my home", "home=1"):
            home = self.output / name
            home.mkdir(exist_ok=True)
            window = self.open_in(self.instances / "Speedrun", keep=True, environment={**self.environment, "HOME": str(home)})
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
        window = self.open_in(self.at_launcher, keep=True)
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

        def finish(window, previous):
            # Reopening immediately can work even with the wrong path, before macOS unmounts the temporary app.
            if previous and "/AppTranslocation/" in previous[1]:
                program = Path(previous[1].split(" --dir ", 1)[0])
                self.expect(self.wait_for(lambda: not program.exists()), "macOS unmounted the temporary copy of Prism Launcher")
            self.press(window, "Done")
            self.expect_end(window, 0)
            current = self.wait_for(find)
            self.expect(current and previous and current[0] != previous[0] and current[1].strip().endswith(f"--dir {self.prism_data}")
                        and self.wait_for(lambda: self.drive("window", current[0])), f"Prism Launcher opens again with the same data folder: {current}")
            return current

        subprocess.run(["/usr/bin/open", "-n", self.prism, "--args", "--dir", self.prism_data], check=True)
        first = self.wait_for(find)
        time.sleep(4)
        window = self.open_in(self.instances / "Practice")
        self.need_text(window, "Installation completed", 60)
        self.expect(first and not find(), "Prism Launcher is closed")
        self.expect(self.wrapper in self.config("Practice"), "and did not overwrite the change")
        second = finish(window, first)
        time.sleep(4)
        self.expect(self.wrapper in self.config("Practice"), "and keeps the wrapper command")
        window = self.open_in(self.instances / "Practice")
        self.need_text(window, "Installation completed", 60)
        self.uninstall_from(window)
        last = finish(window, second)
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
        child = self.wait_for(lambda: self.find_window(launcher))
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
            self.install_again()
            self.refuse_troubles()
            if self.jar:
                self.use_jar()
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
                    subprocess.run(["/usr/bin/pkill", "-9", "-P", str(process.pid)], check=False)
                    process.kill()
        return self.failures


def main():
    paths = [argument if argument == "--jar" else Path(argument).resolve() for argument in sys.argv[1:]]
    place = paths.index("--jar") if "--jar" in paths else len(paths)
    jar, *javas = paths[place + 1:] or [None]
    if place not in (3, 4) or (jar and not javas):
        sys.exit(__doc__)
    package, tests, output, prism = paths[:place] + [None] * (4 - place)
    output.mkdir(parents=True, exist_ok=True)
    if Path("/Applications/MultiMC.app/Data").exists():
        sys.exit("MultiMC in /Applications has its instances there, and the last step would uninstall Toolscreen from them.")
    if Check(package, tests, output, prism, jar, javas).run():
        sys.exit(1)
    print("The .jar works." if jar else "Toolscreen.app works.")


if __name__ == "__main__":
    main()
