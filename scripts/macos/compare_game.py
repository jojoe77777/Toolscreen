#!/usr/bin/env python3
"""Temporary: the same pictures of the game without and with Toolscreen."""
import os
import sys
import time
from pathlib import Path

import check_game as c


def run(variant, arguments, output):
    game = c.Game("arm64", *arguments, output / variant)
    game.output.mkdir(parents=True, exist_ok=True)
    os.environ["TOOLSCREEN_DISABLE"] = "1" if variant == "plain" else "0"
    game.start()
    try:
        game.need("window", 120, game.window)
        game.need("title", 180, lambda: "textures/atlas/blocks.png-atlas" in game.game_log() and not game.capture().is_plain(), 0.5)
        shown = time.monotonic()
        _, left, top, width, _ = game.need_window()
        game.drive("click", left + width // 2, top + 10)
        for second in (6, 12, 18, 24, 30, 36):
            time.sleep(max(0, shown + second - time.monotonic()))
            game.capture(f"title-{second}")
        content = c.HEIGHT * game.density / c.GUI_SCALE
        game.click(0, content // 4 + 58)
        time.sleep(3)
        game.click(-80, -18)
        game.need("world", 300, lambda: "joined the game" in game.game_log(), 1)
        time.sleep(15)
        game.drive("move", 20, 0)
        game.drive("move", 0, 300)
        for turn in range(4):
            time.sleep(1.5)
            game.capture(f"world-{turn}")
            game.drive("move", 600, 0)
        print(variant, "Toolscreen log:", len(game.toolscreen_log()), "characters")
    except c.Stop as problem:
        print(f"FAILED: {variant}: {problem}")
    finally:
        game.process.kill()
        game.process.wait()


for name in ("plain", "toolscreen"):
    run(name, [Path(argument).resolve() for argument in sys.argv[1:4]], Path(sys.argv[4]).resolve())
