#!/usr/bin/env python3
"""Shows why a GitHub Actions run failed on the page of the run, which needs no login and no log download.

ci_report_failures.py <log or CTest build folder>...
ci_report_failures.py --skipped <CTest build folder>
A log is reported from its first error on. A build folder is reported with the output of each failed test.
"""
import re
import sys
from pathlib import Path

LIMIT = 3900  # the runner cuts a message at 4096 characters
MAX_ANNOTATIONS = 10  # GitHub drops more errors than this in one step
# The lines that our own tests and scripts print
FAILURE = re.compile(r"FAIL(ED)?\b|error: ")
ERROR = re.compile(r"\berror\b|Undefined symbols|duplicate symbol|\*\*\*", re.IGNORECASE)


def chunks(title, text, count):
    text = re.sub(r"\x1b\[[0-9;]*m", "", text).strip()
    for index in range(0, min(len(text), LIMIT * count), LIMIT):
        yield title, text[index:index + LIMIT]


def from_log(path):
    data = path.read_bytes()
    lines = data.decode("utf-16" if data[:2] == b"\xff\xfe" else "utf-8", errors="replace").splitlines()
    failures = [number for number, line in enumerate(lines) if FAILURE.match(line)]
    if failures:
        wanted = sorted({near for number in failures for near in range(max(0, number - 4), min(len(lines), number + 3))})
        yield from chunks(path.name, "\n".join(lines[number] for number in wanted if lines[number].strip()), 5)
        # A group of the GUI tests that crashed has no such line, so show how each failed group ended.
        for name in re.findall(r"[\w-]+", "".join(re.findall(r"groups failed: (.*)", "\n".join(lines)))):
            end = next((number for number, line in enumerate(lines) if f"END GROUP {name} " in line), None)
            if end is not None:
                yield from chunks(f"End of group {name}", "\n".join([line for line in lines[:end + 1] if line.strip()][-25:]), 1)
        return
    first = next((number for number, line in enumerate(lines) if ERROR.search(line)), max(0, len(lines) - 60))
    yield from chunks(path.name, "\n".join(lines[max(0, first - 12):]), 3)


def from_ctest(folder):
    log = folder / "Testing" / "Temporary" / "LastTest.log"
    if not log.is_file():
        return
    parts = re.split(r"(?m)^-{58}$\n\n(?=\d+/\d+ Testing: )", log.read_text(errors="replace"))
    failed = [part for part in parts if re.search(r"(?m)^Test (Failed|Timeout)|\*\*\*", part)]
    if len(failed) > 6:
        names = [match.group(1) for part in failed if (match := re.search(r"Testing: (\S+)", part))]
        yield from chunks("Failed tests", "\n".join(names), 1)
    share = max(400, LIMIT * 5 // max(1, len(failed)))
    text = ""
    for part in failed:
        text += (part if len(part) <= share else part[:share // 2] + "\n[...]\n" + part[-share // 2:]) + "\n"
    yield from chunks("Test output", text, 6)


def show_skipped(folder):
    # LastTest.log calls a skipped test passed. This file exists only when there are skipped or disabled tests.
    log = folder / "Testing" / "Temporary" / "LastTestsDisabled.log"
    names = [line.split(":", 1)[-1] for line in log.read_text().split()] if log.is_file() else []
    print(f"::notice title=Skipped tests ({len(names)})::" + ("%0A".join(names) or "none"))


def main():
    if sys.argv[1] == "--skipped":
        show_skipped(Path(sys.argv[2]))
        return
    shown = 0
    for argument in sys.argv[1:]:
        path = Path(argument)
        source = from_ctest(path) if path.is_dir() else from_log(path) if path.is_file() else ()
        for title, text in source:
            if shown == MAX_ANNOTATIONS:
                return
            shown += 1
            text = text.replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")
            sys.stdout.buffer.write(f"::error title={title}::{text}\n".encode())


main()
