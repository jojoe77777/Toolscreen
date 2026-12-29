"""Checks toolscreen-wrapper.exe with real Java versions, but without Minecraft.

Run it in a Visual Studio developer prompt (it needs cl):
    python scripts/check_windows_wrapper.py <folder with the wrapper and both DLLs> <JDK folder>...
"""
import concurrent.futures
import ctypes
import os
import pathlib
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import threading
import time

LIBRARIES = ("Toolscreen.dll", "liblogger_x64.dll")
PAYLOAD = (*LIBRARIES, "VK_LAYER_TOOLSCREEN_obs_redirect.json")
SECRET = "login-secret"
ARGUMENTS = ["two words", "", 'a "quote"', "back\\slash\\", "é&%PATH%^", "a=b", "--accessToken", SECRET]
WITHOUT = "The game starts without Toolscreen."
NO_SEARCH = "The search for updates did not work"
NO_INSTALL = "Could not install the update. The installed version stays."

GAME = r"""
import java.nio.charset.StandardCharsets;
public class Game {
    public static void main(String[] arguments) throws Exception {
        if (arguments[0].equals("wait")) {
            Process other = new ProcessBuilder("ping", "-n", "30", "127.0.0.1").redirectErrorStream(true).start();
            System.out.println("waiting"); System.out.flush(); Thread.sleep(60000);
        }
        if (arguments.length > 1 && arguments[0].equals("restart")) { // As mods do that start the game again in another Java
            java.util.List<String> command = new java.util.ArrayList<>(java.util.Arrays.asList(arguments[1], "-cp", System.getProperty("java.class.path"), "Game"));
            command.addAll(java.util.Arrays.asList(arguments).subList(2, arguments.length));
            System.exit(new ProcessBuilder(command).inheritIO().start().waitFor());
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

# Stands in for the installer beside the wrapper, and for an update. The helper writes down how it was started. Both do what a file
# "behavior" says: the helper's is beside the wrapper, and the one of an update beside the update. With 20, the helper "downloads" the
# folder "next".
HELPER = r"""
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int wmain(int count, wchar_t** arguments) {
    static wchar_t folder[32768], line[32768];
    static char text[65536];
    static wchar_t update[300], target[400];
    const wchar_t* files[] = { L"Toolscreen.exe", L"behavior" };
    char behavior[64] = "0", input[8];
    GetCurrentDirectoryW(32768, line);
    GetModuleFileNameW(NULL, folder, 32768);
    *wcsrchr(folder, L'\\') = 0;
    SetCurrentDirectoryW(folder);
    FILE* file = fopen("behavior", "r");
    if (file) { fgets(behavior, sizeof(behavior), file); fclose(file); }
    for (int i = 0; i < 3 && GetFileAttributesW(L"toolscreen-wrapper.exe") == INVALID_FILE_ATTRIBUTES; ++i) SetCurrentDirectoryW(L"..");
    if (count > 2) {
        swprintf(update, 300, L"run\\%ls", arguments[2]);
        FILE* record = fopen("record", "ab");
        WideCharToMultiByte(CP_UTF8, 0, line, -1, text, sizeof(text), NULL, NULL);
        fprintf(record, "folder: %s\n", text);
        WideCharToMultiByte(CP_UTF8, 0, GetCommandLineW(), -1, text, sizeof(text), NULL, NULL);
        fprintf(record, "command: %s\narguments: ", text);
        for (int i = 1; i < count; ++i) fprintf(record, "%ls ", arguments[i]);
        WideCharToMultiByte(CP_UTF8, 0, _wgetenv(L"INST_DIR") ? _wgetenv(L"INST_DIR") : L"", -1, text, sizeof(text), NULL, NULL);
        fprintf(record, "\ninput: %d\nvariable: %s\n", (int)fread(input, 1, sizeof(input), stdin), text);
        fprintf(record, "own folder: %s\n", GetFileAttributesW(update) != INVALID_FILE_ATTRIBUTES ? "true" : "false");
        fclose(record);
    }
    printf("output of the helper\n"); fflush(stdout);
    fprintf(stderr, "errors of the helper\n"); fflush(stderr);
    if (!strcmp(behavior, "crash")) *(volatile int*)8 = 1;
    if (!strcmp(behavior, "wait")) {
        STARTUPINFOW startup = { sizeof(startup) };
        PROCESS_INFORMATION process;
        wchar_t command[] = L"ping -n 30 127.0.0.1";
        CreateProcessW(NULL, command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &startup, &process);
        fclose(fopen("waiting", "w"));
        Sleep(100000);
    }
    if (!strcmp(behavior, "install")) { /* A running program can be renamed, but not a JAR that Java has open */
        return !MoveFileW(L"toolscreen-wrapper.exe", L"toolscreen-wrapper.exe.old-1") || !CopyFileW(L"toolscreen-wrapper.exe.old-1", L"toolscreen-wrapper.exe", TRUE) ||
               !MoveFileW(L"Toolscreen.exe", L"Toolscreen.exe.old-1") || !CopyFileW(L"Toolscreen.exe.old-1", L"Toolscreen.exe", TRUE) || !MoveFileW(L"new", L"x64");
    }
    if (!strcmp(behavior, "20")) {
        wcscat(update, L"\\update");
        CreateDirectoryW(update, NULL);
        for (int i = 0; i < 2; ++i) {
            swprintf(line, 400, L"next\\%ls", files[i]);
            swprintf(target, 400, L"%ls\\%ls", update, files[i]);
            CopyFileW(line, target, TRUE);
        }
    }
    return atoi(behavior);
}
"""
JAVA_HELPER = r"""
import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
public class Helper {
    public static void main(String[] arguments) throws Exception {
        File own = new File(System.getProperty("java.class.path")).getAbsoluteFile().getParentFile(), folder = own;
        while (!new File(folder, "toolscreen-wrapper.exe").exists()) folder = folder.getParentFile();
        if (arguments.length > 1) {
            StringBuilder line = new StringBuilder("folder: " + new File("").getAbsolutePath() + "\narguments: ");
            for (String argument : arguments) line.append(argument).append(' ');
            line.append("\ninput: " + Math.max(0, System.in.read(new byte[8])) + "\nvariable: " + System.getenv("INST_DIR"));
            line.append("\nown folder: " + new File(folder, "run/" + arguments[1]).isDirectory() + "\n");
            Files.write(new File(folder, "record").toPath(), line.toString().getBytes(StandardCharsets.UTF_8), StandardOpenOption.CREATE, StandardOpenOption.APPEND);
        }
        System.out.println("output of the helper");
        System.err.println("errors of the helper");
        File file = new File(arguments.length > 1 ? folder : own, "behavior");
        String behavior = file.exists() ? new String(Files.readAllBytes(file.toPath()), "UTF-8") : "0";
        if (behavior.equals("wait")) { new File(folder, "waiting").createNewFile(); Thread.sleep(100000); }
        Path root = folder.toPath();
        if (behavior.equals("install")) {
            for (String name : new String[] { "toolscreen-wrapper.exe", "Toolscreen.jar" }) {
                Files.move(root.resolve(name), root.resolve(name + ".old-1"));
                Files.copy(root.resolve(name + ".old-1"), root.resolve(name));
            }
            Files.move(root.resolve("new"), root.resolve("x64"));
            return;
        }
        if (behavior.equals("20") && Files.exists(root.resolve("next"))) {
            Path update = Files.createDirectories(root.resolve("run/" + arguments[1] + "/update"));
            for (String name : new String[] { "Toolscreen.jar", "behavior" }) Files.copy(root.resolve("next").resolve(name), update.resolve(name));
        }
        System.exit(Integer.parseInt(behavior));
    }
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
        (work / "version.rc").write_text("1 VERSIONINFO\nFILEVERSION 9,8,7,6\nBEGIN\nEND\n")
        subprocess.run(["rc", "/nologo", "version.rc"], cwd=work, check=True, stdout=subprocess.DEVNULL)
        self.versioned = compile_library(work, "versioned", extra=("version.res",))
        (work / "helper.c").write_text(HELPER)
        subprocess.run(["cl", "/nologo", "/MT", "/D_CRT_SECURE_NO_WARNINGS", "helper.c"], cwd=work, check=True, stdout=subprocess.DEVNULL)
        (work / "Helper.java").write_text(JAVA_HELPER, encoding="utf-8")
        subprocess.run([newest / "bin/javac", "--release", "8", "-nowarn", "Helper.java"], cwd=work, check=True, stderr=subprocess.DEVNULL)
        subprocess.run([newest / "bin/jar", "cfe", "helper.jar", "Helper", "Helper.class"], cwd=work, check=True)
        self.helpers = {"exe": work / "helper.exe", "jar": work / "helper.jar"}
        # Tests stay away from the files of the player.
        self.environment = dict(os.environ)
        for variable, name in (("USERPROFILE", "home"), ("APPDATA", "home/roaming"), ("LOCALAPPDATA", "home/local")):
            (work / name).mkdir(exist_ok=True)
            self.environment[variable] = str(work / name)

    def report(self, name, problem, output=""):
        self.count += 1
        print(f"{'FAILED' if problem else 'ok'}: {name}" + (f": {problem}\n{output}" if problem else ""), flush=True)
        self.failed += bool(problem)

    def folder(self, name, helper="exe"):
        """What the installer puts beside the wrapper, and a game folder in which Toolscreen keeps its files."""
        root = self.work / name
        dlls = root / "dlls"
        (dlls / "x64").mkdir(parents=True)
        shutil.copy(self.package / "toolscreen-wrapper.exe", dlls)
        for file in PAYLOAD:
            shutil.copy(self.package / file, dlls / "x64")
        if helper:
            shutil.copy(self.helpers[helper], dlls / f"Toolscreen.{helper}")
        (root / "game/toolscreen").mkdir(parents=True)
        return dlls, root / "game"

    def run(self, dlls, game, java, arguments=ARGUMENTS, environment=None, java_arguments=()):
        command = [dlls / "toolscreen-wrapper.exe", java, *java_arguments, "-cp", self.work, "Game", *arguments]
        started = time.time()
        result = subprocess.run(command, cwd=game, input="token\n".encode(), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=90,
                                env={**self.environment, "INST_DIR": str(game), **(environment or {})})
        return result.returncode, result.stdout.decode("utf-8", "replace"), time.time() - started

    def helper_problem(self, dlls, game):
        """The helper has to run one time, in the folder of the game and without its arguments and input."""
        record = dlls / "record"
        lines = record.read_text("utf-8").splitlines() if record.exists() else []
        command = next((line for line in lines if line.startswith("command: ")), None)
        if [re.sub(r" \d+$", " <id>", line.rstrip()) if line.startswith("arguments") else line for line in lines if line != command] != [
                f"folder: {game}", "arguments: --before-launch <id>", "input: 0", f"variable: {game}", "own folder: true"]:
            return f"the helper did not run as expected: {lines}"
        if any((dlls / "run").iterdir()):
            return f"left over: {[path.name for path in (dlls / 'run').iterdir()]}"
        return "the helper got the arguments of the game" if any(SECRET in line for line in lines) else ""

    def problem(self, game, code, output, loads, message=""):
        """The game has to behave the same with and without Toolscreen."""
        expected = ["input: token", "check variable: null", *(f"argument: <{argument}>" for argument in ARGUMENTS)]
        lines = output.splitlines()
        if code != 0xC0000409:
            return f"exit code {code:#x}"
        if [line for line in lines if line.startswith(("input", "check", "argument"))] != expected:
            return "the game did not get its input and arguments"
        if SECRET in "".join(line for line in lines if line.startswith("[Toolscreen]")):
            return "the wrapper printed the arguments"
        if "input: token" in "".join(line for line in lines if line.startswith("[Toolscreen]")):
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

    def check(self, name, java, loads, message="", change=None, folder=None, helper="exe", **options):
        dlls, game = self.folder(folder or name, helper)
        if change:
            change(dlls)
        code, output, seconds = self.run(dlls, game, java, **options)
        problem = self.problem(game, code, output, loads, message) or self.helper_problem(dlls, game)
        if not problem and (NO_SEARCH in output or "output of the helper" not in output or "errors of the helper" not in output):
            problem = "the output of the helper is missing, or the wrapper complains about it"
        self.report(f"{name} [{seconds:.1f} s]", problem, output)

    def offer_update(self, dlls, helper, behavior, installs):
        (dlls / "next").mkdir()
        shutil.copy(self.helpers[helper], dlls / f"next/Toolscreen.{helper}")
        (dlls / "next/behavior").write_text(behavior)
        if installs:  # The game can only load what the update brings
            (dlls / "x64").rename(dlls / "new")

    def check_helper(self, name, java, helper, behavior, message="", update=None, starts=True, installs=False):
        dlls, game = self.folder(name, helper)
        (dlls / "behavior").write_text(behavior)
        if update:
            self.offer_update(dlls, helper, update, installs)
        for name in (os.getpid(), 4294967292, "other"):  # Left by launches that were stopped. The first one's number now belongs to this test.
            (dlls / f"run/{name}/update").mkdir(parents=True)
            for file in (dlls / f"run/{name}/Toolscreen.jar", dlls / f"run/{name}/update/Toolscreen.jar"):
                file.write_text("old")
                file.chmod(stat.S_IREAD)
        code, output, seconds = self.run(dlls, game, java)
        if starts:
            problem = self.problem(game, code, output, True, message)
        else:
            problem = "" if code == 1 and message in output and "input:" not in output else f"the game started, or the code is not 1: {code}"
        problem = problem or self.helper_problem(dlls, game)
        if not problem and starts and not message and any(text in output for text in (NO_SEARCH, NO_INSTALL, "did not finish")):
            problem = "the wrapper complains"
        if not problem and installs and not (dlls / "toolscreen-wrapper.exe.old-1").exists():
            problem = "the update did not run"
        self.report(f"{name} [{seconds:.1f} s]", problem, output)

    def check_helper_stop(self, name, java, helper):
        dlls, game = self.folder(name, helper)
        (dlls / "behavior").write_text("wait")
        process = subprocess.Popen([dlls / "toolscreen-wrapper.exe", java, "-cp", self.work, "Game", *ARGUMENTS], cwd=game, env=self.environment,
                                   stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        deadline = time.time() + 60
        while not (dlls / "waiting").exists() and time.time() < deadline:
            time.sleep(0.1)
        # Other launches meanwhile: the first one installs an update, and the second one starts after the wrapper got another file name.
        self.offer_update(dlls, helper, "install", True)
        problem = ""
        for behavior in ("20", "0"):
            (dlls / "behavior").write_text(behavior)
            code, output, _ = self.run(dlls, game, java)
            shutil.rmtree(game / "toolscreen/logs", ignore_errors=True)
            if code != 0xC0000409 or "Loading Toolscreen" not in output or NO_INSTALL in output:
                problem = problem or f"another launch did not work: {output}"
            if [path.name for path in (dlls / "run").iterdir()] != [str(process.pid)]:
                problem = problem or "the folder of a launch is wrong"
        found = children(process.pid, "java.exe" if helper == "jar" else "Toolscreen.exe")
        others = [pid for pid in found for pid in children(pid, "PING.EXE")]
        process.kill()
        process.wait()
        time.sleep(1)
        alive = running()
        if len(found) != 1 or (helper == "exe" and not others):
            problem = problem or "no helper found"
        elif found[0] in alive or any(pid not in alive for pid in others):
            problem = problem or "the helper still runs, or a program that prelaunch.txt started ended too"
        for pid in found + others:
            if pid in alive:
                subprocess.run(["taskkill", "/F", "/PID", str(pid)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.run(dlls, game, java)
        self.report(name, problem or ("its folder is still there" if any((dlls / "run").iterdir()) else ""))

    def check_stop(self, name, java):
        dlls, game = self.folder(name)
        process = subprocess.Popen([dlls / "toolscreen-wrapper.exe", java, "-cp", self.work, "Game", "wait"], cwd=game, env=self.environment, stdin=subprocess.PIPE,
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
                add(f"{home.name}, jar in folder {name}", home / "bin/java.exe", True, folder=f"{home.name}-jar/{name}", helper="jar")
            for helper in ("exe", "jar"):
                def add_helper(name, *arguments, home=home, helper=helper, **options):
                    jobs.append(lambda: checks.check_helper(f"{home.name}, {helper} helper, {name}", home / "bin/java.exe", helper, *arguments, **options))

                add_helper("update", "20", update="install", installs=True)
                add_helper("update fails", "20", NO_INSTALL, update="1")
                add_helper("update is missing", "20", NO_INSTALL)
                add_helper("prelaunch.txt fails", "21", "A command in prelaunch.txt failed. The game does not start.", starts=False)
                add_helper("another code", "5", NO_SEARCH + ", code 5.")
                jobs.append(lambda home=home, helper=helper: checks.check_helper_stop(f"{home.name}, {helper} helper, stopping the wrapper",
                                                                                     home / "bin/java.exe", helper))
            add(f"{home.name}, javaw", home / "bin/javaw.exe", True)
            jobs.append(lambda home=home: checks.check_stop(f"{home.name}, stopping the wrapper", home / "bin/java.exe"))
            for library in LIBRARIES:
                def replace(source, library=library):
                    return lambda dlls: shutil.copy(source, dlls / "x64" / library)

                title = f"{home.name}, {library}"
                for kind in ("crash", "late-crash", "refuse", "depends"):
                    add(f"{title}, {kind}", home / "bin/java.exe", False, "This Java cannot load Toolscreen", replace(checks.broken[kind]))
        for library in LIBRARIES:
            def change(action, library=library):
                return lambda dlls: action(dlls / "x64" / library)

            def replace(source, library=library):
                return lambda dlls: shutil.copy(source, dlls / "x64" / library)

            signed = java.parent / "java.dll"
            add(f"{library}, missing", java, False, f"{library} is missing", change(lambda path: path.unlink()))
            add(f"{library}, cut off", java, False, f"{library} is damaged", change(cut))
            add(f"{library}, empty", java, False, f"{library} is damaged", change(lambda path: path.write_bytes(b"")))
            add(f"{library}, text", java, False, f"{library} is damaged", change(lambda path: path.write_text("hello")))
            add(f"{library}, signed and changed", java, False, f"{library} is damaged",
                lambda dlls, library=library, signed=signed: (shutil.copy(signed, dlls / "x64" / library), change_bytes(dlls / "x64" / library)))
            add(f"{library}, no agent", java, False, f"{library} is a version that Java cannot load", replace(signed))
            add(f"{library}, 32-bit", java, False, "is for another processor", replace(pathlib.Path(os.environ["WINDIR"]) / "SysWOW64/version.dll"))
            add(f"{library}, never answers", java, False, "It did not answer.", replace(checks.broken["hang"]))
        add("own liblogger", java, True, change=lambda dlls: shutil.copy(checks.broken["custom"], dlls / "x64/liblogger_x64.dll"))
        for home in homes:  # Java has to find the place for its report of the crash
            temporary = checks.work / "Временная папка" / home.name
            temporary.mkdir(parents=True)
            add(f"{home.name}, late crash, temporary folder in Cyrillic", home / "bin/java.exe", False, "This Java cannot load Toolscreen",
                lambda dlls: shutil.copy(checks.broken["late-crash"], dlls / "x64/Toolscreen.dll"), environment={"TEMP": str(temporary), "TMP": str(temporary)})
        jobs.append(lambda: checks.check_helper("helper crashes", java, "exe", "crash", NO_SEARCH))
        jobs.append(lambda: checks.check_helper("update takes too long", java, "exe", "20", NO_INSTALL, update="wait"))
        add("java from PATH", "java", True, environment={"PATH": f"{java.parent};{os.environ['PATH']}"})
        add("long arguments", java, True, java_arguments=["-Dlong=" + "x" * 30000])

        def switched_off():
            dlls, game = checks.folder("switched off")
            code, output, _ = checks.run(dlls, game, java, environment={"TOOLSCREEN_DISABLE": "1"})
            problem = checks.problem(game, code, output, False, "TOOLSCREEN_DISABLE is set")
            checks.report("switched off", problem or ("the helper ran" if (dlls / "record").exists() or (dlls / "run").exists() else ""), output)

        def no_helper(name, message, change):
            dlls, game = checks.folder(name, None)
            change(dlls)
            code, output, _ = checks.run(dlls, game, java)
            checks.report(name, checks.problem(game, code, output, True, message), output)

        def streams():  # Launchers can read the output of the game
            name = "helper writes to the errors only"
            dlls, game = checks.folder(name)
            result = subprocess.run([dlls / "toolscreen-wrapper.exe", java, "-cp", checks.work, "Game", *ARGUMENTS], cwd=game, input=b"token\n",
                                    capture_output=True, env=checks.environment, timeout=90)
            wrong = b"of the helper" in result.stdout or b"output of the helper" not in result.stderr or b"input: token" not in result.stdout
            checks.report(name, "wrong" if wrong else "", str(result))

        def version():
            dlls, game = checks.folder("version of the library")
            shutil.copy(checks.versioned, dlls / "x64/Toolscreen.dll")
            _, output, _ = checks.run(dlls, game, java)
            checks.report("version of the library", "" if "Loading Toolscreen 9.8.7\r\n" in output else "wrong", output)

        def arm64():  # Only the choice of the folder: this file does not run
            dlls, game = checks.folder("arm64 java")
            data = bytearray(java.read_bytes())
            header = int.from_bytes(data[0x3c:0x40], "little")
            data[header + 4:header + 6] = b"\x64\xaa"
            (game / "java.exe").write_bytes(data)
            code, output, _ = checks.run(dlls, game, game / "java.exe")
            checks.report("arm64 java", "" if code == 1 and "\\arm64\\liblogger_arm64.dll is missing" in output else "wrong", output)

        def too_long():  # Fits without the agents only
            name = "too long arguments"
            dlls, game = checks.folder(name)
            length = len(subprocess.list2cmdline(map(str, [dlls / "toolscreen-wrapper.exe", java, "-Dlong=", "-cp", checks.work, "Game", *ARGUMENTS])))
            code, output, _ = checks.run(dlls, game, java, java_arguments=["-Dlong=" + "x" * (32760 - length)])
            checks.report(name, checks.problem(game, code, output, False, "too long"), output)

        def twice():
            dlls, game = checks.folder("agent in the arguments")
            code, output, _ = checks.run(dlls, game, java, java_arguments=[f"-agentpath:{dlls / 'x64/Toolscreen.dll'}"])
            checks.report("agent in the arguments", "" if code == 0xC0000409 and "load Toolscreen already" in output else "wrong", output)

        def restart():
            old, new = (pathlib.Path(home) / "bin/java.exe" for home in (homes[0], homes[-1]))
            for name, first, second, arguments, count in (("game", old, new, ["--accessToken", SECRET], 2), ("helper", old, new, ["x"], 1),
                                                          ("game in Java 8", old, old, ["--accessToken", SECRET], 1), ("game from a new Java", new, new, ["--accessToken", SECRET], 1)):
                dlls, game = checks.folder(f"restart {name}")
                code, output, _ = checks.run(dlls, game, first, ["restart", str(second), *arguments], {"JDK_JAVA_OPTIONS": "-Dplayer=1"})
                logs = len(list((game / "toolscreen/logs").glob("*.log")))
                right = code == 0xC0000409 and "input: token" in output and logs == count and ("-Dplayer=1" in output) == (new in (first, second))
                checks.report(f"started again: {name}", "" if right else f"code {code:#x}, {logs} logs instead of {count}", output)

        def not_java():
            for name, helper in (("another program", "exe"), ("another program and a jar", "jar")):
                dlls, game = checks.folder(name, helper)
                result = subprocess.run([dlls / "toolscreen-wrapper.exe", "cmd.exe", "/c", "exit 5"], cwd=game, capture_output=True, timeout=60)
                right = result.returncode == 5 and b"is not Java" in result.stderr and (helper == "exe") != (b"This Java cannot open" in result.stderr)
                checks.report(name, "" if right else "wrong", str(result))

        jobs += [switched_off, streams, version, arm64, too_long, twice, not_java, restart]
        jobs += [lambda: no_helper("no helper", "There is no Toolscreen.exe or Toolscreen.jar", lambda dlls: None),
                 lambda: no_helper("damaged helper", "Could not start", lambda dlls: (dlls / "Toolscreen.exe").write_text("hello")),
                 lambda: no_helper("damaged jar", NO_SEARCH, lambda dlls: (dlls / "Toolscreen.jar").write_text("hello"))]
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
