#!/usr/bin/env python3
"""Temporary: starts the game many times and looks for a start with the wrong size."""
import re
import subprocess
import sys
import time
from pathlib import Path

import check_game as c

arguments = [Path(argument).resolve() for argument in sys.argv[1:4]]
output = Path(sys.argv[4]).resolve()
end = time.monotonic() + 60 * float(sys.argv[5])
number = bad = 0
while time.monotonic() < end:
    number += 1
    load = [subprocess.Popen(["/usr/bin/yes"], stdout=subprocess.DEVNULL) for _ in range(3 if number % 2 == 0 else 0)]
    game = c.Game("arm64", *arguments, output / f"start-{number}")
    game.output.mkdir(parents=True, exist_ok=True)
    game.start()
    try:
        game.need("window", 120, game.window, 0.1)
        game.need("title", 180, lambda: "textures/atlas/blocks.png-atlas" in game.game_log(), 0.2)
        time.sleep(4)
        _, left, top, width, _ = game.need_window()
        game.drive("click", left + width // 2, top + 10)
        time.sleep(3)
        log = game.toolscreen_log()
        told = re.findall(r"told framebuffer (\d+x\d+)", log)
        wrong = bool(told) and told[-1] != "960x540"
        bad += wrong
        print(f"start {number}: {'WRONG' if wrong else 'right'}, load {len(load)}, told {told}", flush=True)
        if wrong or number <= 2:
            game.capture("title")
            lines = [line for line in log.splitlines() if "[DIAG]" in line or "Toolscreen is active" in line or "Following" in line]
            (output / f"{'wrong' if wrong else 'right'}-{number}.txt").write_text("\n".join(lines).replace("[DIAG] ", ""))
    except c.Stop as problem:
        print(f"start {number}: {problem}", flush=True)
    finally:
        for process in [*load, game.process]:
            process.kill()
            process.wait()
print(f"{bad} of {number} starts were wrong")
