#!/usr/bin/env python3
"""Tests Toolscreen.app with real button presses: installing, turning off, updating and uninstalling.

check_app.py <unpacked package folder> <folder of the test programs> <output folder>

It works in a home folder of its own, with a made-up Prism Launcher, and a server on this Mac stands in for GitHub. The program
that runs this needs the Accessibility and Screen Recording permissions.
"""
import hashlib
import json
import os
import plistlib
import shutil
import subprocess
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

RETURN, KEY_Q = "36", "12"  # The numbers of the keys
INSTANCES = {
    "Speedrun": '[General]\nConfigVersion=1.2\nInstanceType=OneSix\nname="Speedrun 1.16.1"\nOverrideCommands=false\n',
    "Practice": "[General]\nConfigVersion=1.2\nInstanceType=OneSix\nname=Practice\nOverrideCommands=true\nWrapperCommand=/usr/bin/time\n",
}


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
    def __init__(self, package, tests, output):
        self.driver, self.output = tests / "toolscreen_game_driver", output
        # A copy, because the test marks files in it
        self.package = output / "package" / package.name
        shutil.rmtree(self.package.parent, ignore_errors=True)
        shutil.copytree(package, self.package, symlinks=True)
        self.app = self.package / "Toolscreen.app"
        self.home = output / "home"
        self.target = self.home / ".config/toolscreen/macos"
        self.instances = self.home / "Library/Application Support/PrismLauncher/instances"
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

    def start(self, *command):
        process = subprocess.Popen(list(map(str, command)), env=self.environment, stdin=subprocess.DEVNULL,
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
        for name, text in INSTANCES.items():
            (self.instances / name).mkdir(parents=True)
            (self.instances / name / "instance.cfg").write_text(text)
        (self.instances.parent / "prismlauncher.cfg").write_text("[General]\nInstanceDir=instances\n")
        java = self.home / "java"  # Writes down how it was called
        java.write_text(f'#!/bin/sh\nprintf "%s\\n" "$@" >"{self.home}/java-arguments"\n')
        java.chmod(0o755)
        # As after a download
        for library in (self.app / "Contents/Resources/files").glob("*.dylib"):
            subprocess.run(["/usr/bin/xattr", "-w", "com.apple.quarantine", "0083;00000000;Safari;", library], check=True)
        self.server.offer(self.version, b"")

    def install(self):
        window = self.start(self.app / "Contents/MacOS/Toolscreen")
        self.need_text(window, "Not installed. Choose the instances that should use it.")
        texts = self.drive("texts", window.pid)
        self.expect("[ ] Speedrun 1.16.1" in texts and "[ ] Practice" in texts, "both instances are in the list, and off")
        self.expect("<Install> -" in texts, "there is nothing to install yet")
        self.capture(window, "not-installed")
        self.press(window, "Speedrun 1.16.1")
        self.press(window, "Practice")
        (self.instances / "Speedrun").chmod(0o555)  # The change of this one fails
        self.press(window, "Install")
        self.need_text(window, "Toolscreen could not change everything", 60)
        self.capture(window, "install-failed")
        self.press(window, "OK")
        self.need_text(window, "Installed, and on for 1 instance.")
        self.expect("[x] Speedrun 1.16.1" in self.drive("texts", window.pid), "a failed instance keeps its check mark")
        (self.instances / "Speedrun").chmod(0o755)
        self.press(window, "Apply")
        self.need_text(window, "Installed, and on for 2 instances.", 60)
        self.capture(window, "installed")
        self.expect(self.installed_version() == self.version, "the files are in place")
        self.expect((self.target / "Toolscreen.app/Contents/MacOS/Toolscreen").is_file(), "with the app for updates")
        wrapper = f"{self.target}/toolscreen-wrapper"
        self.expect(f"\nWrapperCommand={wrapper}\n" in self.config("Speedrun") and "OverrideCommands=true" in self.config("Speedrun"),
                    "Speedrun has the wrapper command")
        self.expect(f"\nWrapperCommand=/usr/bin/time {wrapper}\n" in self.config("Practice"), "Practice keeps its own command as well")
        marked = subprocess.run(["/usr/bin/xattr", "-r", "-p", "com.apple.quarantine", self.target], capture_output=True, text=True).stdout
        self.expect(not marked, "nothing is in quarantine")

        self.press(window, "Practice")
        self.press(window, "Apply")
        self.need_text(window, "Installed, and on for 1 instance.", 60)
        self.expect(self.config("Practice") == INSTANCES["Practice"], "Practice is as before")
        self.press(window, "Look for updates before each start of the game")
        self.expect(self.wait_for((self.target / "no-update-check").exists, 5), "the search for updates can be turned off")
        self.press(window, "Look for updates before each start of the game")
        self.expect(self.wait_for(lambda: not (self.target / "no-update-check").exists(), 5), "and on")
        window.kill()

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
        self.expect(text == f"-agentpath:{self.target}/Toolscreen.dylib\n-version\n" and self.installed_version() == version, message)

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
        self.press(dialog, "Not Now")
        self.expect_game(launcher, arguments, self.version, "Not Now starts the game with the old version")

        self.server.offer("99.0.0", newer, "0" * 64)
        launcher, arguments = self.launch()
        self.press(self.find_dialog(launcher), "Update Now")
        dialog = self.find_dialog(launcher)
        self.need_text(dialog, "The update did not work")
        self.capture(dialog, "update-damaged")
        self.press(dialog, "OK")
        self.expect_game(launcher, arguments, self.version, "a damaged download changes nothing, and the game starts")

        self.server.offer("99.0.0", newer)
        launchers = [self.launch() for _ in range(2)]
        for dialog in [self.find_dialog(launcher) for launcher, _ in launchers]:
            self.press(dialog, "Update Now")
        for launcher, arguments in launchers:
            self.expect_game(launcher, arguments, "99.0.0", "Update Now installs the new version and starts the game, also twice at once", 90)
        self.expect(self.app_version() == "99.0.0", "the installed app is the new one")
        self.expect(not list(self.target.glob(".new.*")), "no temporary files are left")
        launcher, arguments = self.launch()
        self.expect_game(launcher, arguments, "99.0.0", "the next start has no question", 8)

        self.server.answers.clear()
        launcher, arguments = self.launch()
        self.expect_game(launcher, arguments, "99.0.0", "the game starts when GitHub has no release", 8)
        launcher, arguments = self.launch("http://127.0.0.1:9/latest")
        self.expect_game(launcher, arguments, "99.0.0", "the game starts without a connection", 8)
        self.server.silent = True
        launcher, arguments = self.launch()
        self.expect_game(launcher, arguments, "99.0.0", "the game starts when GitHub does not answer", 9)
        self.server.silent = False

    def open_old_app(self):
        """The downloaded app is older than the installed one now, and hands over to it."""
        self.server.offer("100.0.0", self.make_package("100.0.0"))
        old = self.start(self.app / "Contents/MacOS/Toolscreen")
        self.expect(self.wait_for(lambda: old.poll() is not None, 30), "the older app hands over")

        def find():
            found = subprocess.run(["/usr/bin/pgrep", "-f", f"^{self.target}/Toolscreen.app/Contents/MacOS/Toolscreen"], capture_output=True, text=True)
            return next(iter(found.stdout.split()), None)

        process = self.wait_for(find, 30)
        self.expect(process, "to the installed one")
        if process:
            subprocess.run(["/bin/kill", "-9", process], check=False)

        # Started by the system, that one does not know the test's home folder. Started here, it does.
        window = self.start(self.target / "Toolscreen.app/Contents/MacOS/Toolscreen")
        self.need_text(window, "Version 100.0.0 is available.")
        self.capture(window, "update-in-window")
        self.press(window, "Update to 100.0.0")
        self.expect(self.wait_for(lambda: self.installed_version() == "100.0.0", 90), "the window installs an update too")
        self.expect(self.wait_for(lambda: window.poll() is not None, 30), "the old window closes")
        self.expect(self.app_version() == "100.0.0", "the installed app is the new one")
        process = self.wait_for(find, 30)
        self.expect(process, "and the new app opens")
        if process:
            subprocess.run(["/bin/kill", "-9", process], check=False)

    def uninstall(self):
        self.server.answers.clear()
        # As after an update that stopped half way. The app must not open itself again and again.
        (self.target / "VERSION").write_text("200.0.0\n")
        window = self.start(self.target / "Toolscreen.app/Contents/MacOS/Toolscreen")
        self.need_text(window, "Installed, and on for 1 instance.")
        self.press(window, "Uninstall…")
        self.need_text(window, "Uninstall Toolscreen?")
        self.capture(window, "uninstall")
        self.press(window, "Uninstall")
        self.expect(self.wait_for(lambda: not (self.target / "Toolscreen.app").exists(), 60), "the installed app is gone")
        # macOS refuses to read or press anything in a program without files, so this uses the keyboard.
        time.sleep(2)
        self.expect(window.poll() is None, "the program still runs and shows a message")
        self.capture(window, "removed")
        self.drive("key", RETURN)
        self.expect(self.wait_for(lambda: window.poll() is not None), "Return closes it")
        left = sorted(path.name for path in self.target.iterdir())
        self.expect(left == ["toolscreen-wrapper"], f"only the wrapper is left: {left}")
        self.expect(all(self.config(name) == text for name, text in INSTANCES.items()), "the instances are as before")
        launcher, arguments = self.launch()
        self.wait_for(lambda: launcher.poll() is not None)
        self.expect(arguments.is_file() and arguments.read_text() == "-version\n", "a leftover wrapper command starts the game without Toolscreen")

        window = self.start(self.app / "Contents/MacOS/Toolscreen")
        self.need_text(window, "Not installed. Choose the instances that should use it.")
        texts = self.drive("texts", window.pid)
        self.expect("[ ] Speedrun 1.16.1" in texts and "[ ] Practice" in texts, "the downloaded app can install it again")
        self.drive("key", KEY_Q, "command")
        self.expect(self.wait_for(lambda: window.poll() is not None), "and Command-Q quits it")

    def run(self):
        try:
            self.prepare()
            self.install()
            self.update()
            self.open_old_app()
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
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    package, tests, output = (Path(argument).resolve() for argument in sys.argv[1:])
    output.mkdir(parents=True, exist_ok=True)
    if Check(package, tests, output).run():
        sys.exit(1)
    print("Toolscreen.app works.")


if __name__ == "__main__":
    main()
