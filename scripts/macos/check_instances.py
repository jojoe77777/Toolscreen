#!/usr/bin/env python3
"""Tests install.sh with instances in every state: no command, own commands, commands from the launcher, old and foreign ones.

check_instances.py <unpacked package folder> <output folder> [--all] [--from <package folder>] [<text in the name of a case>]

For each case it works out what the launcher would run, as the source code of the launcher does it: before the installation, after it, after
a second one, and after uninstalling. Nothing here opens a window or a launcher. Without --all it takes a part of the combinations. With --from, that older
version of the package does the first installation.
"""
import concurrent.futures
import copy
import itertools
import json
import os
import random
import re
import shlex
import shutil
import signal
import sqlite3
import subprocess
import sys
import threading
import time
import unicodedata
from pathlib import Path

WINDOWS = "C:/Users/John Doe/.config/Toolscreen/dlls/wrapper/toolscreen-wrapper.exe"
OLD_EXE = '"$INST_DIR/Toolscreen.exe" --prelaunch'
OLD_JAR = '"$INST_JAVA" -jar "$INST_DIR/Toolscreen.jar"'
KEYS = {"pre": "PreLaunchCommand", "wrapper": "WrapperCommand", "post": "PostExitCommand"}
NOTHING = ("", "true", ":")  # "true" stands in for an empty command, which ATLauncher does not have.


def is_ours(word):
    return re.split(r"[/\\]", word)[-1].lower() in ("toolscreen-wrapper", "toolscreen-wrapper.exe")


def is_old_command(command):
    return bool(re.search(r"Toolscreen\.(exe|jar)", command))


def split_qt(command):
    """QProcess::splitCommand: only double quotes, and no escapes"""
    words, word, quoted, started = [], "", False, False
    for character in command + " ":
        if character == '"':
            quoted, started = not quoted, True
        elif character.isspace() and not quoted:
            if started:
                words.append(word)
            word, started = "", False
        else:
            word, started = word + character, True
    return words


# ---- instance.cfg ----


def write_qt(value):
    """Newer versions write other letters as they are, and older ones as \\x. A digit after such a number has to be written as one too."""
    out, after_number = "", False
    for character in value:
        if ord(character) < 127 and not (after_number and character in "0123456789abcdefABCDEF"):
            out, after_number = out + {'"': '\\"', "\\": "\\\\"}.get(character, character), False
            continue
        units = character.encode("utf-16-be")
        out, after_number = out + "".join(f"\\x{int.from_bytes(units[i:i + 2], 'big'):x}" for i in range(0, len(units), 2)), True
    return f'"{out}"' if any(c in value for c in ";,=") or value != value.strip() or after_number else out


def read_qt(raw):
    out, i, quoted = "", 0, False
    while i < len(raw):
        c = raw[i]
        i += 1
        if c == '"':
            quoted = not quoted
        elif c == ";" and not quoted:
            break
        elif c != "\\":
            out += c
        elif match := re.match(r"x([0-9a-fA-F]+)", raw[i:]):
            out, i = out + chr(int(match[1], 16) & 0xffff), i + match.end()
        elif i < len(raw):
            out, i = out + {"n": "\n", "t": "\t"}.get(raw[i], raw[i]), i + 1
    return out.encode("utf-16", "surrogatepass").decode("utf-16")


def write_plain(value):
    return value.replace("\\", "\\\\").replace('"', '\\"').replace("#", "\\#")


def read_plain(raw):
    out, i = "", 0
    while i < len(raw) and raw[i] != "#":
        if raw[i] == "\\" and i + 1 < len(raw):
            i += 1
        out, i = out + raw[i], i + 1
    return out.strip()


def read_cfg(path, plain=None):
    """The general settings as the launcher sees them, and all other lines"""
    values, others, general = {}, [], True
    lines = path.read_bytes().decode("utf-8-sig").replace("\r\n", "\n").split("\n") if path.exists() else []
    if plain is None:
        plain = not any(line.replace(" ", "").startswith("ConfigVersion=") for line in lines)
    for line in lines:
        text = line.strip()
        if text.startswith("["):
            general = text == "[General]"
        name, equals, raw = (part.strip() for part in text.partition("="))
        name = "OverrideCommands" if name == "OverrideLaunchCmd" else name
        if general and equals and (name in KEYS.values() or name in ("OverrideCommands", "PreLoadCommand")):
            values[name] = (read_plain if plain else read_qt)(raw)
        elif text and text != "[General]":
            others.append(text)
    return values, others


class Cfg:
    """Prism Launcher and MultiMC. A command that is missing in the instance comes from the launcher, also when it has own commands."""

    def __init__(self, data, plain):
        self.general_plain = plain
        self.instance, self.config, self.shared = data / "instances/One", data / "instances/One/instance.cfg", data / ("multimc.cfg" if plain else "prismlauncher.cfg")
        self.plain = plain

    def write(self, path, values, layout="normal"):
        plain = self.general_plain if path == self.shared else self.plain
        encode = write_plain if plain else write_qt
        general = ([] if plain and layout != "from Prism" else ["ConfigVersion=1.2"]) + ["InstanceType=OneSix", "name=One"]
        general += [f"{key}={encode(value)}" for key, value in values.items()]
        text = {
            "normal": lambda: ([] if plain else ["[General]"]) + general,
            "section": lambda: ["[General]"] + general + ["", "[UI]", "WrapperCommand=not this one", "size=5"],
            "section first": lambda: ["[UI]", "size=5", "", "[General]"] + general,
            "no header": lambda: general,
            "spaces": lambda: ["[General]"] + [line.replace("=", " = ", 1) for line in general],
            "twice": lambda: ["[General]"] + ["WrapperCommand=not this one", "PreLaunchCommand=not this one"] * ("WrapperCommand" in values and "PreLaunchCommand" in values) + general,
        }.get(layout, lambda: ["[General]"] + general)()
        ending = "\r\n" if layout == "windows lines" else "\n"
        data = ending.join(text) + ("" if layout == "no last line end" else ending)
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes((b"\xef\xbb\xbf" if layout == "byte order mark" else b"") + data.encode())

    def prepare(self, case):
        self.plain = case.get("layout") == "old format" or self.general_plain
        self.write(self.config, case["own"], case.get("layout", "normal"))
        if case["general"] is not None:
            self.write(self.shared, case["general"])

    def change_general(self, values):
        self.write(self.shared, values)

    def rewrite(self):
        """As the launcher does when it saves a setting"""
        values, others = read_cfg(self.config, self.plain)
        encode = write_plain if self.plain else write_qt
        section = [line for line in others if line.startswith(("[UI]", "size", "WrapperCommand"))]
        others = [line for line in others if line not in section]
        lines = sorted(others + [f"{key}={encode(value)}" for key, value in values.items()])
        self.config.write_text("\n".join(([] if self.plain else ["[General]"]) + lines + section) + "\n")

    def edit(self, change):
        values, _ = read_cfg(self.config, self.plain)
        values["WrapperCommand"] = change(values["WrapperCommand"])
        self.write(self.config, values)

    def switch(self, on):
        values, _ = read_cfg(self.config, self.plain)
        self.write(self.config, {**values, "OverrideCommands": str(on).lower()})

    def commands(self):
        own, _ = read_cfg(self.config, self.plain)
        general, _ = read_cfg(self.shared)
        overrides = own.get("OverrideCommands", "false").lower() not in ("", "0", "false")
        return {kind: own[key] if overrides and key in own else general.get(key, "") for kind, key in KEYS.items()}

    def others(self):
        return sorted(read_cfg(self.config, self.plain)[1])

    split = staticmethod(split_qt)


# ---- instance.json ----


class Json:
    def read(self, path):
        return json.loads(path.read_text()) if path.exists() else {}

    def prepare(self, case):
        self.config.parent.mkdir(parents=True, exist_ok=True)
        self.shared.parent.mkdir(parents=True, exist_ok=True)
        self.config.write_text(json.dumps(case["own"]))
        if case["general"] is not None:
            self.change_general(case["general"])

    def change_general(self, values):
        self.shared.write_text(json.dumps(values))

    def rewrite(self):
        self.config.write_text(json.dumps(self.read(self.config), sort_keys=True))

    def edit(self, change):
        root = self.read(self.config)
        root[self.section]["wrapperCommand"] = change(root[self.section]["wrapperCommand"])
        self.config.write_text(json.dumps(root))

    def others(self):
        root = self.read(self.config)
        root.setdefault(self.section, {})
        for key in self.changed:
            root[self.section].pop(key, None)
        return root

    split = staticmethod(str.split)


JSON_KEYS = {"pre": "preLaunchCommand", "wrapper": "wrapperCommand", "post": "postExitCommand"}


class AtLauncher(Json):
    """Instance.java: each of the four settings comes from the launcher when the instance has none"""
    section, changed = "launcher", (*JSON_KEYS.values(), "enableCommands")

    def __init__(self, data, _):
        self.instance, self.config, self.shared = data / "instances/One", data / "instances/One/instance.json", data / "configs/ATLauncher.json"

    def switch(self, on):
        root = self.read(self.config)
        root["launcher"]["enableCommands"] = on
        self.config.write_text(json.dumps(root))

    def commands(self):
        own, general = self.read(self.config).get("launcher") or {}, self.read(self.shared)

        def get(key):
            return own[key] if own.get(key) is not None else general.get(key)

        return {kind: (get(key) or "") if get("enableCommands") else "" for kind, key in JSON_KEYS.items()}


class Mcsr(Json):
    """InstanceOptions.kt: all of them come from the launcher or from the instance"""
    section, changed = "options", (*JSON_KEYS.values(), "useLauncherWorkarounds", "useZink", "environmentVariables", "enableEnvironmentVariables")

    def __init__(self, data, _):
        self.instance, self.config, self.shared = data / "launcher/instances/One", data / "launcher/instances/One/instance.json", data / "launcher/options.json"

    def switch(self, on):
        root = self.read(self.config)
        root["options"]["useLauncherWorkarounds"] = not on
        self.config.write_text(json.dumps(root))

    def source(self):
        options = self.read(self.config).get("options") or {}
        return self.read(self.shared) if options.get("useLauncherWorkarounds", True) else options

    def commands(self):
        source = self.source()
        return {**{kind: source.get(key, "") for kind, key in JSON_KEYS.items()}, "zink": source.get("useZink", False), "variables": source.get("environmentVariables", {})}


# ---- Modrinth App ----


class Modrinth:
    """run.rs: a hook of the instance, also an empty one, goes before that of the app"""

    def __init__(self, data, old):
        self.instance, self.path, self.old = data / "profiles/One", data / "app.db", old

    def execute(self, sql, *values):
        database = sqlite3.connect(self.path)
        try:
            with database:
                return database.execute(sql, values).fetchall()
        finally:
            database.close()

    def prepare(self, case):
        self.instance.mkdir(parents=True)
        self.execute("CREATE TABLE settings (hook_wrapper TEXT, hook_pre_launch TEXT)")
        self.execute("INSERT INTO settings VALUES (?, ?)", case["general"].get("wrapper"), case["general"].get("pre"))
        if "sandbox" in case:
            self.execute("ALTER TABLE settings ADD COLUMN sandbox TEXT")
            self.execute("UPDATE settings SET sandbox = ?", case["sandbox"])
        own = case["own"]
        if self.old:
            self.execute("CREATE TABLE profiles (path TEXT PRIMARY KEY, override_hook_wrapper TEXT, override_hook_pre_launch TEXT)")
            self.execute("INSERT INTO profiles VALUES ('One', ?, ?)", own.get("wrapper"), own.get("pre_launch"))
            return
        self.execute("CREATE TABLE instances (id TEXT PRIMARY KEY, path TEXT)")
        self.execute("CREATE TABLE instance_launch_overrides (instance_id TEXT PRIMARY KEY, overrides BLOB)")
        self.execute("INSERT INTO instances VALUES ('id1', 'One')")
        if own != "no row":
            self.execute("INSERT INTO instance_launch_overrides VALUES ('id1', ?)", json.dumps(own))

    def change_general(self, values):
        self.execute("UPDATE settings SET hook_wrapper = ?, hook_pre_launch = ?", values.get("wrapper"), values.get("pre"))

    def rewrite(self):
        pass

    def read(self):
        if self.old:
            wrapper, pre = self.execute("SELECT override_hook_wrapper, override_hook_pre_launch FROM profiles")[0]
            return {"hooks": {key: value for key, value in (("wrapper", wrapper), ("pre_launch", pre)) if value is not None}}
        rows = self.execute("SELECT overrides FROM instance_launch_overrides")
        return decode_jsonb(rows[0][0]) if rows else {}

    def edit(self, change):
        root = self.read()
        root["hooks"]["wrapper"] = change(root["hooks"]["wrapper"])
        if self.old:
            self.execute("UPDATE profiles SET override_hook_wrapper = ?", root["hooks"]["wrapper"])
        else:
            self.execute("UPDATE instance_launch_overrides SET overrides = ?", json.dumps(root))

    def commands(self):
        wrapper, pre = self.execute("SELECT hook_wrapper, hook_pre_launch FROM settings")[0]
        hooks = self.read().get("hooks") or {}
        return {"wrapper": hooks["wrapper"] if hooks.get("wrapper") is not None else wrapper or "",
                "pre": hooks["pre_launch"] if hooks.get("pre_launch") is not None else pre or ""}

    def others(self):
        root = copy.deepcopy(self.read())
        (root.get("hooks") or {}).pop("wrapper", None)
        if is_old_command((root.get("hooks") or {}).get("pre_launch") or ""):
            del root["hooks"]["pre_launch"]
        return {key: value for key, value in root.items() if value}

    split = staticmethod(shlex.split)


def decode_jsonb(data):
    """SQLite's binary JSON. Python's own SQLite can be too old for it."""
    if isinstance(data, str):
        return json.loads(data)
    if data[:1] == b"{":
        return json.loads(data)

    def element(at):
        kind, size, at = data[at] & 15, data[at] >> 4, at + 1
        if size > 11:
            length = 1 << (size - 12)
            size, at = int.from_bytes(data[at:at + length], "big"), at + length
        end = at + size
        if kind in (11, 12):
            items = []
            while at < end:
                item, at = element(at)
                items.append(item)
            return (items if kind == 11 else dict(zip(items[::2], items[1::2]))), end
        text = data[at:end].decode()
        value = {0: None, 1: True, 2: False}.get(kind, text) if kind < 3 else json.loads(text) if kind < 7 else json.loads(f'"{text}"') if kind == 8 else text
        return value, end

    return element(0)[0]


# ---- The cases ----


def without(values):
    return {key: value for key, value in values.items() if value is not None}


def make_cases(home):
    """home stands for the folder of the case, which is only known later."""
    ours = f"{home}/.config/toolscreen/dylibs/toolscreen-wrapper"
    own_wrappers = {"none": None, "empty": "", "time": "/usr/bin/time -l", "space": '"/My Tools/w.sh" -x', "ours": ours, "time+ours": f"/usr/bin/time -l {ours}",
                    "moved": "nice /old/toolscreen/toolscreen-wrapper", "windows": f'"{WINDOWS}"', "accent": "/T\u00e9st/\u914d/w.sh"}
    pres = {"none": None, "own": "echo own", "exe": OLD_EXE, "jar": OLD_JAR}
    generals = {"none": None, "nice": "nice -n 5", "ours": ours}
    cases = []

    def add(kind, name, **case):
        cases.append({"kind": kind, "name": f"{kind[0]}: {name}", **case})

    for launcher, plain in (("Prism", False), ("MultiMC", True)):
        for gate, (w, wrapper), (p, pre), (gw, general), gpre in itertools.product((None, "false", "true"), own_wrappers.items(), pres.items(), generals.items(), (None, "echo general")):
            own = without({"OverrideCommands": gate, "PreLaunchCommand": pre, "WrapperCommand": wrapper})
            add((launcher, plain), f"commands {gate}, wrapper {w}, pre {p}, general wrapper {gw}, general pre {gpre}", own=own,
                general=without({"PreLaunchCommand": gpre, "WrapperCommand": general}))
        add((launcher, plain), "without settings of the launcher", own={"OverrideCommands": "true", "WrapperCommand": "nice"}, general=None)
        add((launcher, plain), "nothing at all", own={}, general=None)
        for gate, pre in itertools.product((None, "false"), (None, "echo own", OLD_EXE)):
            add((launcher, plain), f"without settings of the launcher, own commands off, {gate}, pre {pre}", own=without({"OverrideCommands": gate, "WrapperCommand": "nice", "PreLaunchCommand": pre}), general=None)
        for gate, pre in itertools.product((None, "true"), (None, "echo own")):
            add((launcher, plain), f"the launcher has the command of Windows, commands {gate}, pre {pre}", own=without({"OverrideCommands": gate, "PreLaunchCommand": pre}), general={"PreLaunchCommand": OLD_EXE, "WrapperCommand": f'"{WINDOWS}"'})
            for layout in ("from Prism",) if plain else ("old format",):
                add((launcher, plain), f"file: {layout}, gate {gate}, pre {pre}", layout=layout, own=without({"OverrideCommands": gate, "PreLaunchCommand": pre}), general={"WrapperCommand": '"/My Tools/w.sh" -x', "PreLaunchCommand": "echo general"})
        add((launcher, plain), "a command of the player that looks like ours", own={"OverrideCommands": "true", "PreLaunchCommand": "/bin/toolscreen-backup --keep world.jar"}, general={})
        add((launcher, plain), "old name of the switch", own={"OverrideLaunchCmd": "true", "WrapperCommand": "nice"}, general={"WrapperCommand": "time"})
        for layout in ("section", "section first", "no header", "spaces", "twice", "windows lines", "no last line end", "byte order mark"):
            if plain and layout.startswith("section"):
                continue
            for gate in ("true", "false"):
                add((launcher, plain), f"file: {layout}, commands {gate}", layout=layout, general={"WrapperCommand": "nice -n 5"},
                    own={"OverrideCommands": gate, "PreLaunchCommand": "echo own", "WrapperCommand": "/usr/bin/time -l"})
    for gate, (w, wrapper), pre, post, ggate, general, gpre in itertools.product((None, False, True),
            {"none": None, "empty": "", "nice": "nice", "place": "env A=1 %command% --x", "ours": ours, "windows": WINDOWS.replace(" ", "")}.items(),
            (None, "echo own", OLD_EXE), (None, "echo post"), (None, False, True), (None, "nice -n 5"), (None, "echo general")):
        own = without({"enableCommands": gate, "wrapperCommand": wrapper, "preLaunchCommand": pre, "postExitCommand": post, "maximumMemory": 4096})
        add(("ATLauncher", None), f"commands {gate}, wrapper {w}, pre {pre}, post {post}, general {ggate}, wrapper {general}, pre {gpre}", own={"id": "1", "launcher": own},
            general=without({"enableCommands": ggate, "wrapperCommand": general, "preLaunchCommand": gpre, "theme": "x"}))
    add(("ATLauncher", None), "without settings of the launcher", own={"id": "1", "launcher": {"wrapperCommand": "nice", "enableCommands": True}}, general=None)
    add(("ATLauncher", None), "without its launcher part", own={"id": "1"}, general={"enableCommands": True, "wrapperCommand": "nice"})
    add(("ATLauncher", None), "a command of the player that looks like ours", own={"launcher": {"enableCommands": True, "preLaunchCommand": "/bin/toolscreen-backup --keep world.jar"}}, general={})
    for shares, (w, wrapper), pre, general, gpre, variables in itertools.product((None, True, False), {"none": None, "nice": "nice", "ours": ours, "windows": WINDOWS.replace(" ", "")}.items(),
            (None, "echo own"), (None, "nice -n 5"), (None, "echo general"), (None, {"A": "1"})):
        root = {"displayName": "One", "minecraftVersion": "1.16.1", "lwjglVersion": {"type": "lwjgl3"}}
        own = without({"useLauncherWorkarounds": shares, "wrapperCommand": wrapper, "preLaunchCommand": pre, "maxMemory": 4096})
        add(("MCSR Launcher", None), f"shares {shares}, wrapper {w}, pre {pre}, general wrapper {general}, pre {gpre}, variables {variables}", own={**root, "options": own},
            general=without({"wrapperCommand": general, "preLaunchCommand": gpre, "environmentVariables": variables, "useZink": True, "language": "x"}))
    for old, (w, wrapper), pre, general in itertools.product((False, True), {"none": None, "empty": "", "nice": "nice", "space": "'/My Tools/w.sh' -x", "ours": ours, "nice+ours": f"nice {ours}", "windows": f'"{WINDOWS}"'}.items(),
            (None, "echo own", OLD_EXE, OLD_JAR), (None, "nice -n 5", ours)):
        hooks = without({"wrapper": wrapper, "pre_launch": pre})
        add(("Modrinth App", old), f"{'old ' * old}database, wrapper {w}, pre {pre}, general {general}", own=hooks if old else {"extra_launch_args": ["-Da=1"], "hooks": hooks}, general=without({"wrapper": general}))
    for name, own in (("no row", "no row"), ("no hooks", {"memory": {"maximum": 5}}), ("hooks null", {"hooks": None}), ("sandbox never", {"sandbox": {"mode": "never"}})):
        add(("Modrinth App", False), name, own=own, general={"wrapper": "nice"})
    for sandbox, general, refused in (("always", "{}", True), ("unrecognized", "{}", True), (None, '{"mode": "always"}', True), ("never", '{"mode": "always"}', False), (None, '{"mode": "never"}', False)):
        add(("Modrinth App", False), f"sandbox {sandbox}, general {general}", own={"sandbox": {"mode": sandbox}} if sandbox else {}, general={}, sandbox=general, **({"refused": 78} if refused else {}))
    return cases


KINDS = {"Prism": Cfg, "MultiMC": Cfg, "ATLauncher": AtLauncher, "MCSR Launcher": Mcsr, "Modrinth App": Modrinth}
FOLDERS = {"Prism": "Library/Application Support/PrismLauncher", "MultiMC": "Library/Application Support/MultiMC", "ATLauncher": "ATLauncher", "MCSR Launcher": "mcsr",
           "Modrinth App": "Library/Application Support/ModrinthApp"}


def run_script(app, home, *arguments):
    environment = {"HOME": str(home), "PATH": "/usr/bin:/bin:/usr/sbin:/sbin", "TMPDIR": os.environ.get("TMPDIR", "/tmp"), "TOOLSCREEN_APP": "1"}  # As from the Finder
    return subprocess.run(["/bin/bash", app / "Contents/Resources/install.sh", *map(str, arguments)], env=environment, capture_output=True, text=True, timeout=120, check=False)


def make_home(home):
    """With a newer version, so that the script does not copy its files each time"""
    shutil.rmtree(home, ignore_errors=True)
    target = home / ".config/toolscreen/dylibs"
    target.mkdir(parents=True)
    for name in ("Toolscreen.dylib", "liblogger.dylib", "toolscreen-wrapper"):
        (target / name).write_text("")
    (target / "toolscreen-wrapper").chmod(0o755)
    (target / "VERSION").write_text("99.0.0\n")
    return target / "toolscreen-wrapper"


def snapshot(folder):
    return {path: path.read_bytes() for path in folder.rglob("*") if path.is_file() and ".new" not in path.name and not path.name.endswith((".before-toolscreen", "-wal", "-shm"))}


def check_case(app, home, case, older=None):
    problems, name = [], case["kind"][0]
    wrapper = make_home(home)
    launcher = KINDS[name](home / FOLDERS[name], case["kind"][1])
    launcher.prepare(case)

    def simplify(commands, step):
        """What runs, without ours and without what an installation on a PC left"""
        result = dict(commands)
        try:
            words = launcher.split(result["wrapper"])
        except ValueError:
            problems.append(f"{step}: the launcher cannot read {result['wrapper']}")
            words = []
        result["wrapper"] = [word for word in words if not is_ours(word)]
        for key in ("pre", "post"):
            if key in result and (result[key].strip() in NOTHING or is_old_command(result[key])):
                result[key] = ""
        return result

    def expect(step, actual, expected):
        if actual != expected:
            problems.append(f"{step}: {actual}, and not {expected}")

    def script(step, *arguments):
        result = run_script(app, home, *arguments, launcher.instance)
        if result.returncode:
            problems.append(f"{step}: exit code {result.returncode}: {result.stderr.strip()}")

    before, others = simplify(launcher.commands(), "before"), launcher.others()
    # Without the old command, that of the launcher is back.
    old = launcher.commands()["pre"]
    general_pre = (case["general"] or {}).get({"Modrinth App": "pre", "Prism": "PreLaunchCommand", "MultiMC": "PreLaunchCommand"}.get(name, "preLaunchCommand"), "")
    general_wrapper = (case["general"] or {}).get("wrapper" if name == "Modrinth App" else "WrapperCommand" if name in ("Prism", "MultiMC") else "wrapperCommand") or ""
    had_ours = "toolscreen-wrapper" in json.dumps([case["own"], case["general"]])
    allowed_pre = {before["pre"]} | ({general_pre} if is_old_command(old) else set())

    def check_on(step):
        now = launcher.commands()
        expect(f"{step}: prelaunch.txt in the instance folder", (launcher.instance / "prelaunch.txt").is_file(), True)
        expect(f"{step}: ours is the whole wrapper command", now["wrapper"], str(wrapper))
        if is_old_command(now["pre"]):
            problems.append(f"{step}: the pre-launch command of Windows is still there")
        seen = simplify(now, step)
        if seen["pre"] in allowed_pre:
            seen["pre"] = before["pre"]
        expect(f"{step}: the player's commands", seen, {**before, "wrapper": []})
        expect(f"{step}: other settings", launcher.others(), others)

    def check_off(step, wanted):
        now = launcher.commands()
        if any(is_ours(word) for word in launcher.split(now["wrapper"])) and "toolscreen-wrapper" not in general_wrapper:
            problems.append(f"{step}: ours is still there")
        seen = simplify(now, step)
        if seen["pre"] in allowed_pre:
            seen["pre"] = wanted["pre"]
        if had_ours and seen["wrapper"] == [word for word in launcher.split(general_wrapper) if not is_ours(word)]:
            seen["wrapper"] = wanted["wrapper"]  # The command of the launcher is back, which our old one had hidden.
        if had_ours and name == "ATLauncher" and seen["pre"] == "":
            seen["pre"] = wanted["pre"]  # An older installation can have turned the commands on.
        expect(f"{step}: the player's commands", seen, wanted)
        expect(f"{step}: other settings", launcher.others(), others)

    if case.get("refused"):
        files = snapshot(home)
        result = run_script(app, home, launcher.instance)
        expect("install", (result.returncode, launcher.commands() == before or simplify(launcher.commands(), "install") == before), (case["refused"], True))
        if "app.db" not in str(files) or snapshot(home) != files:
            problems.append("install: it changes files")
        return problems
    if older:
        result = run_script(older, home, launcher.instance)
        if result.returncode:
            problems.append(f"the older version: {result.stderr.strip()}")
        if case["rewrite"]:
            script("uninstall", "--remove")
            check_off("uninstall after the older version", before)
            return problems
    script("install")
    if problems:
        return problems
    check_on("install")
    files = snapshot(launcher.instance)
    script("again")
    if snapshot(launcher.instance) != files:
        problems.append("again: the second installation changes the files")
    check_on("again")
    if case["rewrite"]:
        launcher.rewrite()
        check_on("saved by the launcher")
        script("again after that")
        check_on("again after that")
    script("uninstall", "--remove")
    check_off("uninstall", before)
    files = snapshot(launcher.instance)
    script("uninstall again", "--remove")
    if snapshot(launcher.instance) != files:
        problems.append("uninstall again: changes the files")

    # The player changes the settings of the launcher later. That must do the same as if Toolscreen had never been here.
    if case["general"] is not None and not had_ours:
        changed = {"Prism": {"WrapperCommand": "later"}, "MultiMC": {"WrapperCommand": "later"}, "Modrinth App": {"wrapper": "later"}}.get(name, {"wrapperCommand": "later", "enableCommands": True})
        launcher.change_general(changed)
        now = simplify(launcher.commands(), "later")
        control = KINDS[name](home / "control" / FOLDERS[name], case["kind"][1])
        control.prepare(case)
        control.change_general(changed)
        wanted = simplify(control.commands(), "later")
        if is_old_command(old):
            now["pre"] = wanted["pre"] = ""
        expect("a later change in the launcher", now, wanted)

    if name == "ATLauncher" and "enableCommands" in case["own"].get("launcher", {}) and not case["own"]["launcher"]["enableCommands"]:
        # The player turns the commands off, to play without Toolscreen, and installs it again later.
        launcher.prepare(case)
        script("install")
        root = launcher.read(launcher.config)
        root["launcher"]["enableCommands"] = False
        launcher.config.write_text(json.dumps(root))
        script("install after turning off")
        script("uninstall after turning off", "--remove")
        kept = {key: value for key, value in case["own"]["launcher"].items() if not is_old_command(str(value)) and "toolscreen-wrapper" not in str(value)}
        expect("uninstall after turning off", launcher.read(launcher.config)["launcher"], kept)

    if case["changes"] and name != "Modrinth App":
        # The player goes back to the commands of the launcher, and installs again later.
        script("install once more")
        launcher.switch(False)
        wanted = simplify(launcher.commands(), "turned off")
        script("install after turning off")
        expect("install after turning off", launcher.commands()["wrapper"], str(wrapper))
        script("uninstall after turning off", "--remove")
        expect("uninstall after turning off", simplify(launcher.commands(), "uninstall after turning off"), wanted)

    if case["changes"] and name != "Modrinth App":
        # And has the old command when turning the own ones on again.
        for step in ("reinstalling", "uninstalling"):
            script("install once more")
            launcher.edit(lambda _: "newer -x")
            script("install over a newer command")
            launcher.switch(False)
            if step == "reinstalling":
                script("install after turning off")
            script("uninstall after turning off", "--remove")
            launcher.switch(True)
            expect(f"turned on again after {step}", launcher.split(launcher.commands()["wrapper"]), ["newer", "-x"])

    if case["changes"]:
        # What the player has set since the first installation counts.
        script("install once more")
        launcher.edit(lambda _: "newer -x")
        script("install over a newer command")
        expect("install over a newer command", launcher.commands()["wrapper"], str(wrapper))
        script("uninstall after a newer command", "--remove")
        expect("uninstall after a newer command", launcher.split(launcher.commands()["wrapper"]), ["newer", "-x"])
        script("install once more")
        launcher.edit(lambda command: f"both {command}")
        script("install over both")
        expect("install over both", launcher.commands()["wrapper"], str(wrapper))
        script("uninstall after both", "--remove")
        expect("uninstall after both", launcher.split(launcher.commands()["wrapper"]), ["both"])

    script("install once more")
    check_after = [word for word in launcher.split(launcher.commands()["wrapper"]) if is_ours(word)]
    expect("install once more", check_after, [str(wrapper)])
    launcher.edit(lambda command: f"mine {command}")
    script("uninstall after an edit", "--remove")
    words = launcher.split(launcher.commands()["wrapper"])
    if words[:1] != ["mine"] or any(is_ours(word) for word in words):
        problems.append(f"uninstall after an edit: {words}")
    return problems


NAMES = ("Caf\u00e9 \u914d", "a  b", "$HOME `id`", "[x]*?", "-n", "it's \"q\"", "100% +a&b;c", "\U0001f3ae", "back\\slash", "minecraft", ".minecraft", "#1", "a=b,c", "x" * 200)


def check_names(app, home):
    """Folder names that a shell script can get wrong"""
    problems = []
    for name, form in itertools.product(NAMES, ("NFC", "NFD")):
        for kind in ("cfg", "json", "Modrinth"):
            wrapper = make_home(home)
            folder = home / {"cfg": "data/instances", "json": "ATLauncher/instances", "Modrinth": "data/profiles"}[kind] / unicodedata.normalize(form, name)
            folder.mkdir(parents=True)
            if kind == "cfg":
                (folder / "instance.cfg").write_text("[General]\nConfigVersion=1.2\n")
            elif kind == "json":
                (folder / "instance.json").write_text('{"launcher": {}}')
            else:
                database = sqlite3.connect(home / "data/app.db")
                database.executescript("CREATE TABLE profiles (path TEXT, override_hook_wrapper TEXT, override_hook_pre_launch TEXT)")
                database.execute("INSERT INTO profiles VALUES (?, NULL, NULL)", (unicodedata.normalize("NFC", name),))
                database.commit()
                database.close()
            game = folder / ".minecraft"
            game.mkdir()

            def read():
                if kind == "Modrinth":
                    database = sqlite3.connect(home / "data/app.db")
                    value = database.execute("SELECT override_hook_wrapper FROM profiles").fetchone()[0]
                    database.close()
                    return value or ""
                return next(folder.glob("instance.*[gn]")).read_text()

            for start in (folder, game) if kind != "Modrinth" else (folder,):
                found = run_script(app, home, "--kind", start)
                on = run_script(app, home, start)
                is_on = str(wrapper) in read()
                listed = str(folder) in unicodedata.normalize(form, (wrapper.parent / "instances.txt").read_text()) if (wrapper.parent / "instances.txt").exists() else False
                off = run_script(app, home, "--remove", start)
                if on.returncode or off.returncode or not is_on or not listed or str(wrapper) in read() or not found.stdout.strip():
                    problems.append(f"{kind} {name!r} {form} from {start.name!r}: on {is_on}, listed {listed}, {on.stderr.strip()} {off.stderr.strip()} {found.stderr.strip()}")
    return problems


CFG = "[General]\nConfigVersion=1.2\nname=One\n"


class Troubles:
    """What can go wrong around an installation. The instance has to work afterwards, and the player has to learn the reason."""

    def __init__(self, app, output):
        self.app, self.output, self.problems, self.count = app, output, [], 0

    def expect(self, condition, message):
        if not condition:
            self.problems.append(message)

    def start(self, name, text=CFG, file="instance.cfg", files=False):
        """An empty home folder with one instance"""
        self.count += 1
        self.home = self.output / f"{self.count}"
        if files:
            make_home(self.home)
        folder = self.home / ("data/instances/One" if file else "data/profiles/One")
        folder.mkdir(parents=True)
        if file:
            (folder / file).write_bytes(text if isinstance(text, bytes) else text.encode())
        self.name, self.folder, self.config = name, folder, folder / (file or "none")
        self.target = self.home / ".config/toolscreen/dylibs"
        return folder

    def run(self, code, message="", *arguments, home=None):
        result = run_script(self.app, home or self.home, *(arguments or (self.folder,)))
        self.expect(result.returncode == code and message in result.stderr, f"{self.name}: exit code {result.returncode} and not {code}: {result.stderr.strip()!r}, wanted {message!r}")
        return result

    def is_complete(self):
        """Whether the installed files are those of the package"""
        files = self.app / "Contents/Resources/files"
        same = all((self.target / name).is_file() and (self.target / name).read_bytes() == (files / name).read_bytes() for name in ("Toolscreen.dylib", "liblogger.dylib", "toolscreen-wrapper", "VERSION"))
        return same and subprocess.run(["/usr/bin/codesign", "--verify", "--strict", self.target / "Toolscreen.app"], capture_output=True, check=False).returncode == 0

    def refuses(self, name, code, message, text=CFG, file="instance.cfg", before=None, after=None):
        """The settings and the folder of the instance stay as they are, and it works once the reason is gone."""
        self.start(name, text, file)
        files = snapshot(self.folder)
        if before:
            before()
        self.run(code, message)
        if after:
            after()
        self.expect(snapshot(self.folder) == files, f"{name}: the instance has changed")
        if after:
            self.run(0)
            self.expect("toolscreen-wrapper" in self.config.read_text(), f"{name}: it does not work afterwards")

    def flags(self, *flags):
        subprocess.run(["/usr/bin/chflags", flags[0], *flags[1:]], check=True)

    def files_and_folders(self):
        self.start("prelaunch.txt")
        game = self.folder / ".minecraft"
        game.mkdir()
        commands = self.folder / "prelaunch.txt"
        self.run(0, "", game)
        self.expect(commands.is_file() and not commands.read_bytes(), "no empty prelaunch.txt in the instance folder")
        commands.write_text("echo hello\n")
        self.run(0)
        self.run(0, "", "--remove", self.folder)
        self.expect(commands.read_text() == "echo hello\n", "reinstalling or uninstalling changed prelaunch.txt")

        self.refuses("locked in the Finder", 76, "instance.cfg", before=lambda: self.flags("uchg", self.config), after=lambda: self.flags("nouchg", self.config))
        self.refuses("read-only file", 76, "instance.cfg", before=lambda: self.config.chmod(0o444), after=lambda: self.config.chmod(0o644))
        self.refuses("read-only folder", 76, "instance.cfg", before=lambda: self.folder.chmod(0o555), after=lambda: self.folder.chmod(0o755))
        self.refuses("unreadable file", 76, "instance.cfg", before=lambda: self.config.chmod(0o000), after=lambda: self.config.chmod(0o644))
        self.refuses("read-only json", 76, "instance.json", '{"launcher": {}}', "instance.json", before=lambda: self.config.chmod(0o444), after=lambda: self.config.chmod(0o644))
        self.refuses("no folder for the files", 1, ".config", before=lambda: ((self.home / ".config").mkdir(), (self.home / ".config").chmod(0o555)), after=lambda: (self.home / ".config").chmod(0o755))
        self.refuses("a file in place of the folder", 1, ".config", before=lambda: (self.home / ".config").write_text(""), after=lambda: (self.home / ".config").unlink())

        self.start("left over from a stop")
        (self.folder / "instance.cfg.new").write_text("half")
        self.flags("uchg", self.folder / "instance.cfg.new")
        self.run(0)
        self.expect("toolscreen-wrapper" in self.config.read_text() and not (self.folder / "instance.cfg.new").exists(), "left over from a stop: it is in the way")

        self.start("a link in place of the file")
        real = self.home / "real.cfg"
        self.config.rename(real)
        self.config.symlink_to(real)
        self.run(0)
        self.expect("toolscreen-wrapper" in self.config.read_text(), "a link in place of the file: not installed")

        self.start("a link to the folder")
        (self.home / "link").symlink_to(self.folder)
        self.run(0, "", self.home / "link")
        self.run(0, "", "--remove", self.home / "link")
        self.expect(self.config.read_text() == CFG, "a link to the folder: uninstalling leaves something")

        # Prism with its instances in a folder of the player's choice: only its settings say so.
        path = "Gr\u00f6\u00dfe \u914d \U0001f3ae/a, b"
        for name, written in (("letters", f'"{{home}}/{path}"'), ("numbers", None)):
            self.start(f"instances elsewhere, as {name}")
            folder = self.home / path / "One"
            shutil.copytree(self.folder, folder)
            settings = self.home / FOLDERS["Prism"] / "prismlauncher.cfg"
            settings.parent.mkdir(parents=True)
            value = written.format(home=self.home) if written else write_qt(str(self.home / path))
            settings.write_text(f"[General]\nConfigVersion=1.3\nInstanceDir={value}\nPreLaunchCommand=echo general\n")
            self.run(0, "", folder)
            self.expect("PreLaunchCommand=echo general" in (folder / "instance.cfg").read_text(), f"{self.name}: the commands of the launcher are gone")

        self.start("settings folder elsewhere")
        (self.home / "dotfiles").mkdir()
        (self.home / ".config").symlink_to(self.home / "dotfiles")
        self.run(0)
        self.run(0)
        self.expect(self.is_complete(), "settings folder elsewhere: the files are not complete")

    def contents(self):
        self.refuses("damaged json", 1, "damaged", '{"launcher": ', "instance.json")
        self.refuses("empty json", 1, "damaged", "", "instance.json")
        self.refuses("json of another program", 1, "not an instance", '["a"]', "instance.json")
        self.refuses("launcher is a text", 1, "not an instance", '{"launcher": "a"}', "instance.json")
        for name, text in (("empty", b""), ("one line end", b"\n"), ("Latin-1", b"[General]\nConfigVersion=1.2\nname=Caf\xe9\nWrapperCommand=/T\xe9st/w.sh\nOverrideCommands=true\n")):
            self.start(f"cfg: {name}", text)
            self.run(0)
            data = self.config.read_bytes()
            self.expect(b"toolscreen-wrapper" in data and (b"\xe9" not in text or b"name=Caf\xe9\n" in data), f"cfg: {name}: {data!r}")
            self.run(0, "", "--remove", self.folder)
            data = self.config.read_bytes()
            self.expect(b"toolscreen-wrapper" not in data and (b"\xe9" not in text or data == text), f"cfg: {name}: after uninstalling: {data!r}")
        self.start("a format that Prism changes", '[General]\nname=One\nOverrideCommands=true\nWrapperCommand="/My Tools/w.sh" -x\n')
        self.run(0)
        self.config.write_text(self.config.read_text().replace("name=One", "ConfigVersion=1.2\nname=One"))
        self.run(0, "", "--remove", self.folder)
        self.expect(split_qt(read_cfg(self.config)[0]["WrapperCommand"]) == ["/My Tools/w.sh", "-x"], f"a format that Prism changes: {self.config.read_text()!r}")
        self.start("a json with a byte order mark", b'\xef\xbb\xbf{"launcher": {"name": "\xf0\x9f\x8e\xae"}}', "instance.json")
        self.run(0)
        self.expect("\U0001f3ae" in self.config.read_text("utf-8-sig") and "toolscreen-wrapper" in self.config.read_text("utf-8-sig"), "a json with a byte order mark: not installed")
        self.start("access rights of the file")
        self.config.chmod(0o640)
        self.run(0)
        self.expect(self.config.stat().st_mode & 0o777 == 0o640, "access rights of the file: they have changed")

    def installed_files(self):
        self.start("installed files")
        self.run(0)
        self.expect(self.is_complete(), "installed files: not complete after the first time")
        damages = {"library deleted": lambda: (self.target / "Toolscreen.dylib").unlink(), "library damaged": lambda: (self.target / "Toolscreen.dylib").write_bytes(b"x"),
                   "wrapper deleted": lambda: (self.target / "toolscreen-wrapper").unlink(), "app deleted": lambda: shutil.rmtree(self.target / "Toolscreen.app"),
                   "app damaged": lambda: (self.target / "Toolscreen.app/Contents/Info.plist").write_text("x"), "version deleted": lambda: (self.target / "VERSION").unlink(),
                   "everything deleted": lambda: shutil.rmtree(self.target), "older version": lambda: (self.target / "VERSION").write_text("1.0.0\n"),
                   "a file that is locked": lambda: self.flags("uchg", self.target / "liblogger.dylib")}
        for name, damage in damages.items():
            damage()
            self.name = f"installed files: {name}"
            self.run(0)
            self.expect(self.is_complete(), f"{self.name}: the installation does not repair it")
        self.expect(not list(self.target.glob(".new*")), "installed files: temporary files are left")

    def stopped(self):
        """The Mac goes off, or the player ends the installer"""
        self.start("stopped")
        begin = time.monotonic()
        self.run(0)
        duration = time.monotonic() - begin
        environment = {"HOME": str(self.home), "PATH": "/usr/bin:/bin:/usr/sbin:/sbin", "TMPDIR": os.environ.get("TMPDIR", "/tmp")}
        script = self.app / "Contents/Resources/install.sh"
        for step in range(60):
            on = step % 3 != 0
            if not on:
                self.run(0)
            elif step % 3 == 1:  # The next one has to turn it on, and to replace the files.
                self.run(0, "", "--remove", self.folder)
            delay = duration * (step + 1) / 60
            process = subprocess.Popen(["/bin/bash", script, *([] if on else ["--remove"]), self.folder], env=environment, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
            time.sleep(delay)
            try:
                os.killpg(process.pid, signal.SIGKILL)
            except (ProcessLookupError, PermissionError):  # It has ended.
                pass
            process.wait()
            text = self.config.read_text()
            self.expect("name=One" in text and text.endswith("\n"), f"stopped after {1000 * delay:.0f} ms: the settings are damaged: {text!r}")
            self.expect((self.target / "toolscreen-wrapper").exists(), f"stopped after {1000 * delay:.0f} ms: the wrapper is gone, and the game does not start")
        self.run(0)
        self.expect(self.is_complete() and "toolscreen-wrapper" in self.config.read_text(), "stopped: it does not work afterwards")

    def disks(self):
        """A full disk, and one for Windows, which has no access rights and no links"""
        for name, system, size in (("full disk", "HFS+", "12m"), ("ExFAT", "ExFAT", "80m")):
            image, mount = self.output / f"{system[:5]}.dmg", self.output / f"disk-{system[:5]}"
            for command in (["create", "-size", size, "-fs", system, "-volname", "Check", image], ["attach", "-nobrowse", "-mountpoint", mount, image]):
                for _ in range(3):  # "Resource busy" goes away.
                    result = subprocess.run(["/usr/bin/hdiutil", *command], capture_output=True, text=True, check=False)
                    if result.returncode == 0:
                        break
                    time.sleep(2)
                else:
                    raise OSError(result.stderr)
            try:
                self.start(name)
                if system == "ExFAT":
                    folder = mount / "instances/One"
                    shutil.copytree(self.folder, folder)
                    self.folder, self.config = folder, folder / "instance.cfg"
                    self.run(0)
                    self.expect("toolscreen-wrapper" in self.config.read_text(), "ExFAT: not installed")
                    self.run(0, "", "--remove", self.folder)
                    self.expect(self.config.read_text() == CFG, "ExFAT: uninstalling leaves something")
                else:
                    result = self.run(1, "", home=mount)
                    self.expect("No space left on device" in result.stderr, f"full disk: the message does not say so: {result.stderr!r}")
                    self.expect(self.config.read_text() == CFG, "full disk: the instance has changed")
                    self.expect(not list((mount / ".config/toolscreen/dylibs").glob(".new*")), "full disk: temporary files are left")
            finally:
                subprocess.run(["/usr/bin/hdiutil", "detach", "-quiet", "-force", mount], check=False)

    def databases(self):
        def make(sql="CREATE TABLE profiles (path TEXT, override_hook_wrapper TEXT); INSERT INTO profiles VALUES ('One', NULL)"):
            path = self.home / "data/app.db"
            database = sqlite3.connect(path)
            database.executescript(sql)
            database.close()
            return path

        self.start("database: damaged", file=None)
        path = make()
        path.write_bytes(b"not a database" * 100)
        self.run(77)
        self.start("database: another instance", file=None)
        make("CREATE TABLE profiles (path TEXT, override_hook_wrapper TEXT); INSERT INTO profiles VALUES ('Two', NULL)")
        self.expect(not self.run(0, "", "--kind", self.folder).stdout, "database: another instance: it counts as one")
        self.start("database: missing", file=None)
        self.expect(not self.run(0, "", "--kind", self.folder).stdout, "database: missing: it counts as an instance")
        self.start("database: in use for a moment", file=None)
        writer = sqlite3.connect(make(), isolation_level=None, check_same_thread=False)
        writer.execute("BEGIN IMMEDIATE")
        timer = threading.Timer(2, lambda: writer.execute("COMMIT"))
        timer.start()
        self.run(0)
        timer.join()
        self.expect("toolscreen-wrapper" in (writer.execute("SELECT override_hook_wrapper FROM profiles").fetchone()[0] or ""), "database: in use for a moment: not installed")
        writer.close()
        self.start("database: read-only", file=None)
        path = make()
        path.chmod(0o444)
        self.run(77)

    def all(self):
        for part in (self.files_and_folders, self.contents, self.installed_files, self.stopped, self.databases, self.disks):
            try:
                part()
            except Exception as error:  # The other parts go on.
                self.problems.append(f"{part.__name__}: {self.name}: {type(error).__name__}: {error}")
        return self.problems


def main():
    everything = "--all" in sys.argv
    arguments = [argument for argument in sys.argv[1:] if argument != "--all"]
    older = None
    if "--from" in arguments[:-1]:
        place = arguments.index("--from")
        older = Path(arguments[place + 1]).resolve() / "Toolscreen.app"
        del arguments[place:place + 2]
    if len(arguments) not in (2, 3):
        sys.exit(__doc__)
    app, output = Path(arguments[0]).resolve() / "Toolscreen.app", Path(arguments[1]).resolve() / "instances"
    wanted = arguments[2] if len(arguments) == 3 else ""
    marker = "/HOME-OF-THE-CASE"
    cases = []
    for index, case in enumerate(make_cases(marker)):
        case["rewrite"] = index % 2 == 1
        case["changes"] = random.Random(index).random() < 0.35
        if wanted in case["name"] and (everything or wanted or index % 17 == 0 or index % 29 == 3 or "commands" not in case["name"]):
            cases.append(case)
    subprocess.run(["/usr/bin/chflags", "-R", "nouchg", output], capture_output=True, check=False)
    subprocess.run(["/bin/chmod", "-R", "u+rwX", output], capture_output=True, check=False)
    shutil.rmtree(output, ignore_errors=True)
    output.mkdir(parents=True)

    def run(item):
        index, case = item
        home = output / f"home{index}"
        case = json.loads(json.dumps(case).replace(marker, str(home)))
        try:
            problems = check_case(app, home, case, older)
        except Exception as error:  # The other cases go on.
            problems = [f"{type(error).__name__}: {error}"]
        if not problems:
            shutil.rmtree(home)
        return case["name"], problems

    failed = 0
    with concurrent.futures.ThreadPoolExecutor(max(2, (os.cpu_count() or 4) - 2)) as pool:
        names = pool.submit(check_names, app, output / "names") if not wanted else None
        for name, problems in pool.map(run, enumerate(cases)):
            if problems:
                failed += 1
                print(f"FAILED: {name}\n    " + "\n    ".join(problems), flush=True)
        for problem in names.result() if names else ():
            failed += 1
            print(f"FAILED: folder name: {problem}", flush=True)
    for problem in Troubles(app, output / "troubles").all() if not wanted or wanted == "troubles" else ():
        failed += 1
        print(f"FAILED: trouble: {problem}", flush=True)
    print(f"{len(cases)} cases, {failed} failed")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
