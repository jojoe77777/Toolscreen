#!/usr/bin/env python3
"""Check that shared code names nothing of one operating system.

Everything in src/ is shared except src/platform/windows, src/platform/macos and src/third_party. Shared code reaches the
system through the headers in src/platform. A Windows build does not notice a mistake there, only the macOS build does.

Comments do not count. In string literals only words of the Windows API do: a log line on macOS would name them.

Exits 0 clean, 1 on findings, 2 on usage error.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

SOURCE_EXTS = {".cpp", ".cc", ".cxx", ".c", ".h", ".hpp", ".hh", ".hxx", ".inl", ".mm"}
SYSTEM_DIRS = ("src/platform/windows/", "src/platform/macos/", "src/third_party/")

TOKEN_RE = re.compile(
    r"""//(?:\\\r?\n|[^\n])*
    |/\*.*?\*/
    |(?:\bu8|\b[LuU])?R"(?P<delimiter>[^()\\\s]{0,16})\(.*?\)(?P=delimiter)"
    |(?P<string>(?:\bu8|\b[LuU])?"(?:[^"\\\n]|\\.)*")
    |(?<![0-9A-Za-z_])(?:u8|[LuU])?'(?:[^'\\\n]|\\.)+'""",
    re.DOTALL | re.VERBOSE,
)

# By name, because Vulkan has the same prefix.
VIRTUAL_KEY = (
    r"VK_(?:[LMR]BUTTON|XBUTTON[12]|CANCEL|BACK|TAB|CLEAR|RETURN|[LR]?(?:SHIFT|CONTROL|MENU)|PAUSE|CAPITAL|KANA|HANGUL|JUNJA|"
    r"FINAL|HANJA|KANJI|ESCAPE|CONVERT|NONCONVERT|ACCEPT|MODECHANGE|SPACE|PRIOR|NEXT|END|HOME|LEFT|UP|RIGHT|DOWN|SELECT|PRINT|"
    r"EXECUTE|SNAPSHOT|INSERT|DELETE|HELP|[LR]WIN|APPS|SLEEP|NUMPAD\d|MULTIPLY|ADD|SEPARATOR|SUBTRACT|DECIMAL|DIVIDE|F\d+|"
    r"NUMLOCK|SCROLL|PROCESSKEY|PACKET|(?:BROWSER|VOLUME|MEDIA|LAUNCH|OEM|TOOLSCREEN)_\w+)"
)
WORDS = re.compile(
    r"(?<!ImGui::)\b(?:" + VIRTUAL_KEY + r"|WM_\w+|wgl[A-Z]\w*|GetTickCount(?:64)?|QueryPerformance\w+|"
    r"HWND(?:_\w+)?|HMODULE|HINSTANCE|HCURSOR|HICON|HBITMAP|HDC|HGLRC|HHOOK|HKEY|"
    r"D?WORD|LP?RECT|RECT|LP?POINT|POINT|LARGE_INTEGER|FILETIME|WPARAM|LPARAM|LRESULT|WINAPI|CALLBACK|MAX_PATH|"
    r"Get(?:Module(?:Handle|FileName)|ProcAddress|LastError|CursorPos|CursorInfo|AsyncKeyState|KeyState)[AW]?|"
    r"__declspec|__stdcall|__try|__except)\b"
)
SYSTEM_MACROS = re.compile(r"\b(?:_?WIN32|_WIN64|__APPLE__|__MACH__|TARGET_OS_\w+|__linux__)\b")
CONDITION = re.compile(r"\s*#\s*(?:el)?if(?:n?def)?\b")
INCLUDE = re.compile(r'\s*#\s*(?:include|import)\s*[<"]([^>"]+)[>"]')
SYSTEM_HEADERS = re.compile(
    r"(?:windows|winuser|shlwapi|shellapi|shlobj|dwmapi|winhttp)\.h$|(?:cocoa|appkit|foundation|mach|mach-o)/|platform/(?:windows|macos)/",
    re.IGNORECASE,
)
# Log lines take these words from platform::GetLogNames.
LOG_WORDS = re.compile(r"\b(?:Win32|WGL|DLL|HWND|WM_\w+|Windows fonts)\b")
# A path that is put together by hand: L"\\", L"\\config.toml"
BACKSLASH_PATH = re.compile(r'L"\\\\(?:[^/\\][^"]*)?"$')


def check_text(text: str) -> list[tuple[int, str]]:
    findings = []

    def blank(match: re.Match) -> str:
        found = match.group(0)
        if match.group("string") and BACKSLASH_PATH.match(found):
            findings.append((text.count("\n", 0, match.start()) + 1, f"{found}: use platform::JoinPath"))
        if match.group("string"):
            line = text.count("\n", 0, match.start()) + 1
            findings.extend((line, f"{word} in a text: use platform::GetLogNames") for word in LOG_WORDS.findall(found))
        # The name of a header is a string, too.
        line_start = text.rfind("\n", 0, match.start()) + 1
        if match.group("string") and INCLUDE.match(text, line_start):
            return found
        return " " + "\n" * found.count("\n")

    for number, line in enumerate(TOKEN_RE.sub(blank, text).split("\n"), 1):
        include = INCLUDE.match(line)
        if include:
            if SYSTEM_HEADERS.search(include.group(1)):
                findings.append((number, f"includes {include.group(1)}"))
            continue
        if CONDITION.match(line):
            findings += [(number, f"depends on {name}") for name in SYSTEM_MACROS.findall(line)]
        findings += [(number, name) for name in WORDS.findall(line)]
    return sorted(findings)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parent.parent, help="repository folder")
    root = parser.parse_args().root
    if not (root / "src").is_dir():
        print(f"no src folder in {root}", file=sys.stderr)
        return 2

    files = findings = 0
    for path in sorted((root / "src").rglob("*")):
        name = path.relative_to(root).as_posix()
        if path.suffix.lower() not in SOURCE_EXTS or name.startswith(SYSTEM_DIRS) or not path.is_file():
            continue
        files += 1
        for line, message in check_text(path.read_text(encoding="utf-8-sig")):
            findings += 1
            print(f"{name}:{line}: {message}")
    print(f"{files} shared files, {findings} finding(s)")
    return 1 if findings else 0


if __name__ == "__main__":
    sys.exit(main())
