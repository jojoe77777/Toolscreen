"""Checks toolscreen-wrapper.exe with real Java versions, but without Minecraft.

Run it in a Visual Studio developer prompt (it needs cl):
    python scripts/check_windows_wrapper.py <folder with the wrapper and both DLLs> <JDK folder>...
"""
import concurrent.futures
import ctypes
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import threading
import time

FILES = ("toolscreen-wrapper.exe", "Toolscreen.dll", "liblogger_x64.dll", "VK_LAYER_TOOLSCREEN_obs_redirect.json")
LIBRARIES = ("Toolscreen.dll", "liblogger_x64.dll")
ARGUMENTS = ["two words", "", 'a "quote"', "back\\slash\\", "é&%PATH%^", "a=b"]
WITHOUT = "The game starts without Toolscreen."

GAME = r"""
import java.nio.charset.StandardCharsets;
public class Game {
    public static void main(String[] arguments) throws Exception {
        if (arguments[0].equals("wait")) {
            Process other = new ProcessBuilder("ping", "-n", "30", "127.0.0.1").redirectErrorStream(true).start();
            System.out.println("waiting"); System.out.flush(); Thread.sleep(60000);
        }
        java.io.PrintStream out = new java.io.PrintStream(System.out, true, "UTF-8");
        out.println("input: " + new java.io.BufferedReader(new java.io.InputStreamReader(System.in)).readLine());
        out.println("check variable: " + System.getenv("TOOLSCREEN_CHECK_ONLY"));
        for (String argument : arguments) out.println("argument: <" + argument + ">");
        Runtime.getRuntime().halt(-1073740791);
    }
}
"""
LIBRARY = r"""
#include <windows.h>
#ifdef DEPENDS
__declspec(dllimport) int other(void);
#endif
__declspec(dllexport) int __stdcall Agent_OnLoad(void* vm, char* options, void* reserved) {
#ifdef DEPENDS
    return other();
#endif
    return RESULT;
}
BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void* reserved) {
    if (reason == DLL_PROCESS_ATTACH) { START; }
    return TRUE;
}
"""


def compile_library(folder, name, result="0", start="", extra=()):
    source = folder / f"{name}.c"
    source.write_text(LIBRARY)
    subprocess.run(["cl", "/nologo", "/LD", "/MT", f"/DRESULT={result}", f"/DSTART={start}", *extra, source.name], cwd=folder, check=True,
                   stdout=subprocess.DEVNULL)
    return folder / f"{name}.dll"


class Checks:
    def __init__(self, package, homes, work):
        self.package, self.homes, self.work, self.failed, self.count = package, homes, work, 0, 0
        (work / "Game.java").write_text(GAME, encoding="utf-8")
        newest = homes[-1]
        subprocess.run([newest / "bin/javac", "--release", "8", "-nowarn", "Game.java"], cwd=work, check=True, stderr=subprocess.DEVNULL)
        (work / "other.c").write_text("__declspec(dllexport) int other(void) { return 0; }")
        subprocess.run(["cl", "/nologo", "/LD", "other.c"], cwd=work, check=True, stdout=subprocess.DEVNULL)
        crash = "*(volatile int*)8 = 1"
        self.broken = {
            "custom": compile_library(work, "custom"),
            "crash": compile_library(work, "crash", start=crash),
            "late-crash": compile_library(work, "late-crash", result="(*(volatile int*)8 = 1)"),
            "refuse": compile_library(work, "refuse", result="1"),
            "hang": compile_library(work, "hang", start="Sleep(INFINITE)"),
            "depends": compile_library(work, "depends", extra=("/DDEPENDS", "other.lib")),
        }
        (work / "other.dll").unlink()

    def report(self, name, problem, output=""):
        self.count += 1
        print(f"{'FAILED' if problem else 'ok'}: {name}" + (f": {problem}\n{output}" if problem else ""), flush=True)
        self.failed += bool(problem)

    def folder(self, name):
        """A copy of the package, and a game folder in which Toolscreen keeps its files."""
        root = self.work / name
        dlls = root / "dlls"
        dlls.mkdir(parents=True)
        for file in FILES:
            shutil.copy(self.package / file, dlls)
        (root / "game/toolscreen").mkdir(parents=True)
        return dlls, root / "game"

    def run(self, dlls, game, java, arguments=ARGUMENTS, environment=None, java_arguments=()):
        command = [dlls / "toolscreen-wrapper.exe", java, *java_arguments, "-cp", self.work, "Game", *arguments]
        started = time.time()
        result = subprocess.run(command, cwd=game, input="token\n".encode(), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=90,
                                env={**os.environ, **(environment or {})})
        return result.returncode, result.stdout.decode("utf-8", "replace"), time.time() - started

    def problem(self, game, code, output, loads, message=""):
        """The game has to behave the same with and without Toolscreen."""
        expected = ["input: token", "check variable: null", *(f"argument: <{argument}>" for argument in ARGUMENTS)]
        lines = output.splitlines()
        if code != 0xC0000409:
            return f"exit code {code:#x}"
        if [line for line in lines if line.startswith(("input", "check", "argument"))] != expected:
            return "the game did not get its input and arguments"
        if "token" in "".join(line for line in lines if line.startswith("[Toolscreen]")):
            return "the wrapper read the input"
        if loads != ("Loading Toolscreen" in output) or loads == (WITHOUT in output):
            return "wrong message about Toolscreen"
        if message not in output:
            return f"the reason is not: {message}"
        if loads != (game / "toolscreen/logs/latest.log").exists():
            return "Toolscreen " + ("did not start" if loads else "started")
        if list(game.glob("hs_err*")):
            return "a crash report is in the game folder"
        return ""

    def check(self, name, java, loads, message="", change=None, folder=None, **options):
        dlls, game = self.folder(folder or name)
        if change:
            change(dlls)
        code, output, seconds = self.run(dlls, game, java, **options)
        self.report(f"{name} [{seconds:.1f} s]", self.problem(game, code, output, loads, message), output)

    def check_stop(self, name, java):
        dlls, game = self.folder(name)
        process = subprocess.Popen([dlls / "toolscreen-wrapper.exe", java, "-cp", self.work, "Game", "wait"], cwd=game, stdin=subprocess.PIPE,
                                   stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        timer = threading.Timer(60, process.kill)
        timer.start()
        started = any(line.strip() == b"waiting" for line in process.stdout)
        timer.cancel()
        if not started:
            process.wait()
            self.report(name, "the game did not start")
            return
        java_process = children(process.pid, "java.exe")
        other = children(java_process[0], "PING.EXE") if java_process else []
        process.kill()
        process.wait()
        time.sleep(1)
        alive = running()
        problem = "no game found" if not java_process or not other else "the game still runs" if java_process[0] in alive else \
            "a program that the game started ended too" if other[0] not in alive else ""
        for pid in other + java_process:
            if pid in alive:
                subprocess.run(["taskkill", "/F", "/PID", str(pid)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.report(name, problem)


def processes():
    from ctypes import wintypes

    class Entry(ctypes.Structure):
        _fields_ = [("size", wintypes.DWORD), ("usage", wintypes.DWORD), ("pid", wintypes.DWORD), ("heap", ctypes.c_size_t),
                    ("module", wintypes.DWORD), ("threads", wintypes.DWORD), ("parent", wintypes.DWORD), ("priority", wintypes.LONG),
                    ("flags", wintypes.DWORD), ("name", wintypes.WCHAR * 260)]

    kernel = ctypes.windll.kernel32
    kernel.CreateToolhelp32Snapshot.restype = ctypes.c_void_p
    snapshot = ctypes.c_void_p(kernel.CreateToolhelp32Snapshot(2, 0))
    entry = Entry(size=ctypes.sizeof(Entry))
    found = kernel.Process32FirstW(snapshot, ctypes.byref(entry))
    while found:
        yield entry.pid, entry.parent, entry.name
        found = kernel.Process32NextW(snapshot, ctypes.byref(entry))
    kernel.CloseHandle(snapshot)


def children(parent, name):
    return [pid for pid, owner, program in processes() if owner == parent and program.lower() == name.lower()]


def running():
    return {pid for pid, _, _ in processes()}


def cut(path):
    path.write_bytes(path.read_bytes()[:100000])


def change_bytes(path):
    data = bytearray(path.read_bytes())
    data[len(data) // 2:len(data) // 2 + 8] = b"XXXXXXXX"
    path.write_bytes(data)


def main():
    package, homes = pathlib.Path(sys.argv[1]).resolve(), [pathlib.Path(home).resolve() for home in sys.argv[2:]]
    leftovers = set(pathlib.Path(tempfile.gettempdir()).glob("toolscreen-check-*"))
    with tempfile.TemporaryDirectory(prefix="wrapper-check-", ignore_cleanup_errors=True) if sys.version_info >= (3, 10) else \
            tempfile.TemporaryDirectory(prefix="wrapper-check-") as work:
        checks = Checks(package, homes, pathlib.Path(work).resolve())
        java = homes[-1] / "bin/java.exe"
        jobs = []

        def add(*arguments, **options):
            jobs.append(lambda: checks.check(*arguments, **options))

        for home in homes:
            for name in ("normal", "two words", "Кирилл", "日本", "a=b", "o'neil & co %PATH%"):
                add(f"{home.name}, folder {name}", home / "bin/java.exe", True, folder=f"{home.name}/{name}")
            add(f"{home.name}, javaw", home / "bin/javaw.exe", True)
            jobs.append(lambda home=home: checks.check_stop(f"{home.name}, stopping the wrapper", home / "bin/java.exe"))
            for library in LIBRARIES:
                def replace(source, library=library):
                    return lambda dlls: shutil.copy(source, dlls / library)

                title = f"{home.name}, {library}"
                for kind in ("crash", "late-crash", "refuse", "depends"):
                    add(f"{title}, {kind}", home / "bin/java.exe", False, "This Java cannot load Toolscreen", replace(checks.broken[kind]))
        for library in LIBRARIES:
            def change(action, library=library):
                return lambda dlls: action(dlls / library)

            def replace(source, library=library):
                return lambda dlls: shutil.copy(source, dlls / library)

            signed = java.parent / "java.dll"
            add(f"{library}, missing", java, False, f"{library} is missing", change(lambda path: path.unlink()))
            add(f"{library}, cut off", java, False, f"{library} is damaged", change(cut))
            add(f"{library}, empty", java, False, f"{library} is damaged", change(lambda path: path.write_bytes(b"")))
            add(f"{library}, text", java, False, f"{library} is damaged", change(lambda path: path.write_text("hello")))
            add(f"{library}, signed and changed", java, False, f"{library} is damaged",
                lambda dlls, library=library, signed=signed: (shutil.copy(signed, dlls / library), change_bytes(dlls / library)))
            add(f"{library}, no agent", java, False, f"{library} is a version that Java cannot load", replace(signed))
            add(f"{library}, 32-bit", java, False, "is for another processor", replace(pathlib.Path(os.environ["WINDIR"]) / "SysWOW64/version.dll"))
            add(f"{library}, never answers", java, False, "It did not answer.", replace(checks.broken["hang"]))
        add("own liblogger", java, True, change=lambda dlls: shutil.copy(checks.broken["custom"], dlls / "liblogger_x64.dll"))
        for home in homes:  # Java has to find the place for its report of the crash
            temporary = checks.work / "Временная папка" / home.name
            temporary.mkdir(parents=True)
            add(f"{home.name}, late crash, temporary folder in Cyrillic", home / "bin/java.exe", False, "This Java cannot load Toolscreen",
                lambda dlls: shutil.copy(checks.broken["late-crash"], dlls / "Toolscreen.dll"), environment={"TEMP": str(temporary), "TMP": str(temporary)})
        add("switched off", java, False, "TOOLSCREEN_DISABLE is set", environment={"TOOLSCREEN_DISABLE": "1"})
        add("java from PATH", "java", True, environment={"PATH": f"{java.parent};{os.environ['PATH']}"})
        add("long arguments", java, True, java_arguments=["-Dlong=" + "x" * 30000])

        def too_long():  # Fits without the agents only
            name = "too long arguments"
            dlls, game = checks.folder(name)
            length = len(subprocess.list2cmdline(map(str, [dlls / "toolscreen-wrapper.exe", java, "-Dlong=", "-cp", checks.work, "Game", *ARGUMENTS])))
            code, output, _ = checks.run(dlls, game, java, java_arguments=["-Dlong=" + "x" * (32760 - length)])
            checks.report(name, checks.problem(game, code, output, False, "too long"), output)

        def twice():
            dlls, game = checks.folder("agent in the arguments")
            code, output, _ = checks.run(dlls, game, java, java_arguments=[f"-agentpath:{dlls / 'Toolscreen.dll'}"])
            checks.report("agent in the arguments", "" if code == 0xC0000409 and "load Toolscreen already" in output else "wrong", output)

        def not_java():
            dlls, game = checks.folder("another program")
            result = subprocess.run([dlls / "toolscreen-wrapper.exe", "cmd.exe", "/c", "exit 5"], cwd=game, capture_output=True, timeout=60)
            checks.report("another program", "" if result.returncode == 5 and b"is not Java" in result.stderr else "wrong", str(result))

        jobs += [too_long, twice, not_java]
        with concurrent.futures.ThreadPoolExecutor(6) as pool:
            for future in [pool.submit(job) for job in jobs]:
                future.result()
        time.sleep(1)
        left = set(pathlib.Path(tempfile.gettempdir()).glob("toolscreen-check-*")) - leftovers
        checks.report("no files left in the temporary folder", ", ".join(path.name for path in left))
    print(f"{checks.count - checks.failed} of {checks.count} checks passed")
    return checks.failed != 0


if __name__ == "__main__":
    sys.exit(main())
