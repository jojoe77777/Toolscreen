#!/usr/bin/env python3
"""Starts Minecraft and checks the features that check_game.py leaves out, one group for each start.

check_features.py <switches|looks|input|info|broken|old|newest|newest-vulkan|latest|latest-vulkan> <x64|arm64> <unpacked package folder> <java home> <folder of the test programs> <output folder>

Everything else is as in check_game.py. Look at the pictures too: some features only get a check that something is there.
"""
import base64
import json
import os
import plistlib
import re
import signal
import subprocess
import sys
import threading
import time
import zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

sys.dont_write_bytecode = True
import check_game  # noqa: E402
from check_game import CYAN, GREEN, HEIGHT, KEY_F3, KEY_I, MAGENTA, WIDTH, difference  # noqa: E402

RED, BLUE, YELLOW, ORANGE, WHITE = (255, 0, 0), (0, 0, 255), (255, 255, 0), (255, 128, 0), (255, 255, 255)
KEYS = dict(zip("asdfhgzxcvbqweryt123465=97-80]ou[ipljk;,/nm. ", [
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 37,
    38, 40, 41, 43, 44, 45, 46, 47, 49]))
KEYS["`"] = 50
SHIFTED = {"~": "`", "@": "2", "_": "-", ":": ";"}
CLONE_HEIGHT = 2080

# 48 x 48 pixels. Red and blue for half a second each, and an MPEG-1 video that is yellow and then green for 0.6 s each
GIF = base64.b64decode(
    "R0lGODlhMAAwAIEAAP8AAAAAAAAAAAAAACH/C05FVFNDQVBFMi4wAwEAAAAh+QQIMgAAACwAAAAAMAAwAAAITwABCBxIsKDBgwgTKlzIsKHDhxAjSpxIsaLFixgzatzIsa"
    "PHjyBDihxJsqTJkyhTqlzJsqXLlzBjypxJs6bNmzhz6tzJs6fPn0CDCh2qMSAAIfkECDIAAAAsAAAAADAAMACBAAD/AAAAAAAAAAAACE8AAQgcSLCgwYMIEypcyLChw4cQ"
    "I0qcSLGixYsYM2rcyLGjx48gQ4ocSbKkyZMoU6pcybKly5cwY8qcSbOmzZs4c+rcybOnz59AgwodqjEgADs=")
VIDEO = zlib.decompress(base64.b64decode(
    "eNpjYGDcpcjAyMB42DidgYFxNwMniKH4/8GDZ0DuAxYmQwbm6o2CDMzxE4H8zcwMBsL//z/gALJ3MHAwOABpBgb+/z+ANKPwr6ma3h9+X9rpFaT0VNOjAyjGhEWMGYsYA0"
    "P4/x8NIEOEygpA+iAUM4RiYJiOV/Y6PllGcbyyeO1lxGsvI157mfDay4TXXia89jLhtZcZr73MeO1lxmcvWtyzN6DE/SeRpfqz9jkB47N7ylIlBXDcY4oxYxEbjfvBH/f7"
    "mK/z/x8Fo2AUDDMAALwDv3E="))
KEY_ESCAPE, KEY_RETURN, KEY_BACKSPACE, KEY_F11 = 53, 36, 51, 103


def mode(name, width, height, more="", sources="", background="selectedMode = 'color', color = [ 255, 0, 255 ]"):
    return f"""
[[mode]]
id = '{name}'
width = {width}
height = {height}
sources = [ {sources} ]
background = {{ {background} }}
{more}
"""


def hotkey(letter, name, more="", states="'title', 'inworld,cursor_grabbed'"):
    """It does not work in the chat, as with a mod that writes down the state of the game."""
    return f"""
[[hotkey]]
keys = [ {ord(letter.upper())} ]
mainMode = 'Fullscreen'
secondaryMode = '{name}'
{more}
[hotkey.conditions]
gameState = [ {states} ]
ignoreStatesWithoutSource = false
"""


class Features(check_game.Game):
    more_settings = ""

    def settings(self):
        return super().settings() + self.more_settings

    def tell_state(self, state):
        """In place of the mod"""
        (self.folder / "wpstateout.txt").write_text(state)
        time.sleep(0.1)

    def start(self):
        super().start()
        self.tell_state("title")

    def type(self, text):
        for letter in text:
            if letter in SHIFTED or letter.isupper():
                self.key(KEYS[SHIFTED.get(letter, letter.lower())], "shift")
            else:
                self.key(KEYS[letter])

    def chat(self, text):
        """Types it into the chat and returns the lines that the game adds to its log."""
        seen = len(self.chat_lines())
        self.tell_state("inworld,gamescreenopen")
        if text.startswith("/"):
            self.key(KEYS["/"])
            text = text[1:]
        else:
            self.key(KEYS["t"])
        time.sleep(0.4)
        self.type(text)
        self.key(KEY_RETURN)
        self.wait_for("an answer in the chat", 3, lambda: len(self.chat_lines()) > seen, 0.1)
        time.sleep(0.3)
        self.tell_state("inworld,unpaused")
        return self.chat_lines()[seen:]

    def chat_lines(self):
        return [line.split("[CHAT] ")[1] for line in self.game_log().splitlines() if "[CHAT] " in line]

    def rotation(self):
        lines = self.chat("/data get entity @s Rotation")
        values = re.search(r"\[(-?[\d.E-]+)f, (-?[\d.E-]+)f\]", lines[-1] if lines else "")
        if not values:
            raise check_game.Stop(f"The game does not tell where the player looks: {lines}")
        return float(values[1]), float(values[2])

    def turn(self, x=300, y=0):
        """How far the player turns when the mouse moves this far."""
        self.drive("move", 20, 0)  # The game ignores the first event after it hides the cursor
        time.sleep(0.3)
        before = self.rotation()
        time.sleep(0.5)
        self.drive("move", 20, 0)
        self.drive("move", x, y)
        time.sleep(0.5)
        after = self.rotation()
        return (after[0] - before[0] + 540) % 360 - 180, after[1] - before[1]

    def create_world(self):
        self.click(0, HEIGHT * self.density / check_game.GUI_SCALE // 4 + 58)
        time.sleep(3)
        self.click(-80, 161)  # Allow Cheats
        time.sleep(1)
        self.capture("new-world")
        self.click(-80, -18)
        self.need("the world loads", 300, lambda: "joined the game" in self.game_log(), 1)
        time.sleep(12)
        self.chat("/gamemode creative")
        self.chat("/time set 6000")
        self.chat("/tp @s 0 200 0 0 0")
        time.sleep(3)

    def switch(self, letter, name, wait=1.5):
        self.key(KEYS[letter])
        self.expect(self.wait_for(name, 5, lambda: self.mode() == name, 0.1), f"the hotkey switches to {name}")
        time.sleep(wait)

    def end(self):
        self.key(check_game.KEY_Q, "command")
        try:
            code = self.process.wait(60)
        except check_game.subprocess.TimeoutExpired:
            code = None
        self.expect(code == 0, f"the game ends normally ({code})")


class Looks(Features):
    """Backgrounds, borders, mirrors, images, transitions and EyeZoom"""
    def compare_eyezoom(self, picture):
        """The share of rows with the same color in the middle of the game and in the zoomed picture, which shows CLONE_HEIGHT rows of it.
        None when all rows look the same, as in the sky."""
        close = lambda first, second, limit: all(abs(a - b) <= limit for a, b in zip(first, second))
        zoomed = [y for y in range(20, picture.height) if not close(picture.pixel(0.2 * picture.width - 16, y), MAGENTA, 70)]
        top, height = zoomed[0], len(zoomed)
        middle = top + height / 2
        rows = [offset for offset in range(-200, 200, 4) if abs(offset) > 30]  # Without the numbers
        same, colors = 0, []
        for offset in rows:
            pixel = picture.pixel(picture.width * 0.2 - 16, middle + offset)
            if not any(close(pixel, color, 24) for color in colors):
                colors.append(pixel)
        if len(colors) < 3:
            return None
        for offset in rows:
            shown = [picture.pixel(picture.width / 2 - 1, middle + offset * CLONE_HEIGHT / height + near) for near in (-4, -2, 0, 2, 4)]
            same += any(close(picture.pixel(picture.width * 0.2 - 16, middle + offset), pixel, 12) for pixel in shown)
        return same / len(rows)

    def check_eyezoom(self):
        self.switch("z", "EyeZoom", 2)
        for direction in range(12):
            picture = self.capture("eyezoom")
            same = self.compare_eyezoom(picture)
            if same is not None:
                break
            self.drive("move", 100, 40 if direction < 6 else -40)
            time.sleep(0.7)
        self.expect(picture.count(YELLOW) > 1000, "EyeZoom shows its numbers")
        self.expect(same and same > 0.9, f"and the same part of the game in the middle and in the zoomed picture ({same or 0:.0%} of the rows)")
        self.switch("z", "Fullscreen", 2)
        after = self.capture("after-eyezoom")
        self.expect(after.share(MAGENTA) < 0.02 and after.count(YELLOW) < 1000 and after.share((0, 0, 0)) < 0.97, "and the normal picture comes back")
        self.expect_square(after, "after EyeZoom")

    fullscreen = "{ type = 'Mirror', id = 'F3 text' }, { type = 'Image', id = 'Square' }"
    more_settings = (
        mode("Gradient", 300, "'screenHeight'", "border = { enabled = true, color = [ 255, 255, 0 ], width = 10, radius = 0 }", "",
             "selectedMode = 'gradient', gradientAngle = 0.0, gradientStops = [ { color = [ 255, 0, 0 ], position = 0.0 }, { color = [ 0, 0, 255 ], position = 1.0 } ]")
        + mode("Picture", 300, "'screenHeight'", "", "", "selectedMode = 'image', image = 'IMAGE_PATH', imageFit = 'stretch'")
        + mode("Wide", "'screenWidth'", 200)
        + mode("Raw", 600, "'screenHeight'", "", "{ type = 'Mirror', id = 'Raw' }, { type = 'MirrorGroup', id = 'Group' }")
        + mode("Images", 300, "'screenHeight'", "", "{ type = 'Image', id = 'Bordered' }, { type = 'Image', id = 'Faint' }, { type = 'Image', id = 'Keyed' }, { type = 'Image', id = 'Animated' }, { type = 'Image', id = 'Video' }",
               "selectedMode = 'color', color = [ 0, 0, 0 ]")
        + mode("Slow", 300, "'screenHeight'",
               "transition = { gameTransition = 'Bounce', overlayTransition = 'Cut', backgroundTransition = 'Cut', transitionDurationMs = 3000, easeInPower = 1.0, easeOutPower = 1.0 }")
        + mode("EyeZoom", 384, 16384)
        + "".join(hotkey(*pair) for pair in (("g", "Gradient"), ("h", "Picture"), ("k", "Wide"), ("l", "Raw"), ("o", "Images"), ("u", "Slow"), ("z", "EyeZoom")))
        + """
[eyezoom]
cloneWidth = 24
cloneHeight = CLONE_HEIGHT
gridColor1 = [ 255, 255, 0 ]

[[mirror]]
name = 'Raw'
captureWidth = 100
captureHeight = 50
rawOutput = true
input = [ { relativeTo = 'topLeftViewport', x = 100, y = 100 } ]
output = { relativeTo = 'topLeftScreen', x = 30, y = 30, scale = 2.0 }
border = { type = 'Static', staticShape = 'Rectangle', staticColor = [ 255, 0, 0 ], staticThickness = 6, staticWidth = 0, staticHeight = 0 }

[[mirror]]
name = 'Part'
captureWidth = 40
captureHeight = 40
rawOutput = true
input = [ { relativeTo = 'topLeftViewport', x = 200, y = 200 } ]
output = { relativeTo = 'topLeftScreen', x = 0, y = 0, scale = 1.0 }
border = { type = 'Static', staticShape = 'Rectangle', staticColor = [ 0, 0, 255 ], staticThickness = 6, staticWidth = 0, staticHeight = 0 }

[[mirrorGroup]]
name = 'Group'
mirrors = [ { mirrorId = 'Part', enabled = true, widthPercent = 1.0, heightPercent = 1.0, offsetX = 0, offsetY = 0 } ]
output = { relativeTo = 'bottomLeftScreen', x = 40, y = 40, scale = 1.0 }

[[image]]
name = 'Bordered'
path = 'IMAGE_PATH'
relativeTo = 'topLeftScreen'
x = 40
y = 40
border = { enabled = true, color = [ 255, 0, 0 ], width = 10, radius = 0 }

[[image]]
name = 'Animated'
path = 'FOLDER/animated.gif'
relativeTo = 'topLeftScreen'
x = 40
y = 520

[[image]]
name = 'Video'
path = 'FOLDER/video.mpg'
relativeTo = 'topLeftScreen'
x = 40
y = 680

[[image]]
name = 'Faint'
path = 'IMAGE_PATH'
relativeTo = 'topLeftScreen'
x = 40
y = 200
opacity = 0.5

[[image]]
name = 'Keyed'
path = 'IMAGE_PATH'
relativeTo = 'topLeftScreen'
x = 40
y = 360
enableColorKey = true
colorKeys = [ { color = [ 0, 255, 255 ], sensitivity = 0.05 } ]
background = { enabled = true, color = [ 255, 128, 0 ], opacity = 1.0 }
""")

    def settings(self):
        (self.output / "animated.gif").write_bytes(GIF)
        (self.output / "video.mpg").write_bytes(VIDEO)
        return super().settings().replace("FOLDER", str(self.output)).replace("IMAGE_PATH", str(self.output / "square.png")).replace("CLONE_HEIGHT", str(CLONE_HEIGHT))

    def area(self, picture, left, top, width, height):
        return left / picture.width, top / picture.height, (left + width) / picture.width, (top + height) / picture.height

    def play(self):
        self.reach_title()
        self.switch("g", "Gradient")
        picture = self.capture("gradient")
        left, right = list(picture.part(0, 0.4, 0.02, 0.6)), list(picture.part(0.98, 0.4, 1, 0.6))
        average = lambda pixels: tuple(sum(pixel[i] for pixel in pixels) // len(pixels) for i in range(3))
        self.expect(average(left)[0] > 200 and average(right)[2] > 200, f"the gradient goes from red to blue ({average(left)}, {average(right)})")
        border = picture.count(YELLOW)
        self.expect(border > 2 * 10 * (picture.width * HEIGHT / WIDTH) * 0.8, f"the game has a yellow border ({border} pixels)")
        self.switch("g", "Fullscreen")

        self.switch("h", "Picture")
        self.expect(self.capture("picture").share(CYAN, (0, 0.1, 0.2, 0.9)) > 0.95, "the background is the picture")
        self.switch("h", "Fullscreen")

        self.switch("k", "Wide")
        picture = self.capture("wide")
        expected = 1 - 200 / (picture.width * HEIGHT / WIDTH)
        self.expect(abs(picture.share(MAGENTA) - expected) < 0.06, f"Wide leaves {picture.share(MAGENTA):.0%} for the background (expected {expected:.0%})")
        self.switch("k", "Fullscreen")

        self.switch("l", "Raw")
        picture = self.capture("raw-mirror")
        red, blue = picture.count(RED, (0, 0, 0.3, 0.4)), picture.count(BLUE, (0, 0.6, 0.3, 1))
        self.expect(red > 6 * 500, f"the raw mirror has a red border ({red} pixels)")
        inside = set(picture.part(*self.area(picture, 40, 40, 180, 80)))
        self.expect(len(inside) > 100 and MAGENTA not in inside, f"and shows the game ({len(inside)} colors)")
        self.expect(blue > 6 * 120, f"the mirror group is at the bottom ({blue} blue pixels)")
        self.switch("l", "Fullscreen")

        self.switch("o", "Images")
        picture = self.capture("images")
        size = check_game.IMAGE_SIZE
        self.expect(picture.count(RED, (0, 0, 0.2, 0.15)) > 4 * 10 * size * 0.8, "the image has a red border")
        faint = list(picture.part(*self.area(picture, 50, 210, size - 20, size - 20)))
        self.expect(all(abs(pixel[1] - 128) < 40 and pixel[0] < 40 for pixel in faint), f"the image is half transparent ({faint[0]})")
        self.expect(picture.share(ORANGE, self.area(picture, 50, 370, size - 20, size - 20)) > 0.9, "the color key shows the image's background")
        for y, name, colors in ((520, "GIF", {"red": RED, "blue": BLUE}), (680, "video", {"yellow": YELLOW, "green": (0, 128, 0)})):
            seen, end = set(), time.monotonic() + 8
            while len(seen) < 2 and time.monotonic() < end:
                picture = self.capture()
                seen |= {color for color, value in colors.items() if picture.share(value, self.area(picture, 50, y + 10, size - 20, size - 20)) > 0.9}
            self.expect(len(seen) == 2, f"the {name} moves ({', '.join(sorted(seen))})")
        self.switch("o", "Fullscreen")

        shares = []
        self.switch("u", "Slow", 0)
        end = time.monotonic() + 4.5
        while time.monotonic() < end:
            shares.append(self.capture().share(MAGENTA))
        self.capture("after-transition")
        between = [share for share in shares if 0.05 < share < max(shares) - 0.05]
        self.expect(len(between) >= 2 and shares[-1] > 0.6, f"the transition is gradual ({', '.join(f'{share:.0%}' for share in shares)})")
        self.switch("u", "Fullscreen", 4)

        self.create_world()
        self.chat("/gamemode spectator")  # Does not fall
        self.chat("/fill -8 80 -8 8 80 8 minecraft:bookshelf")  # Something with a pattern, wherever the world starts
        self.chat("/tp @s 0 85 0 0 80")
        time.sleep(3)
        self.check_eyezoom()
        self.end()


class Input(Features):
    """Rebinding, sensitivity, key repeat, kinds of hotkeys and game states"""
    more_settings = (
        mode("Fast", 300, "'screenHeight'", "sensitivityOverrideEnabled = true\nmodeSensitivity = 2.0")
        + mode("Held", 400, "'screenHeight'") + mode("Released", 500, "'screenHeight'") + mode("Mouse", 350, "'screenHeight'")
        + mode("Paused", 450, "'screenHeight'")
        + hotkey("g", "Fast") + hotkey("h", "Held", "triggerOnHold = true") + hotkey("k", "Released", "triggerOnRelease = true")
        + hotkey("w", "Paused", states="'inworld,cursor_free'")
        + f"""
[[hotkey]]
keys = [ 5 ]
mainMode = 'Fullscreen'
secondaryMode = 'Mouse'

[[sensitivityHotkey]]
keys = [ {ord('N')} ]
sensitivity = 0.5
toggle = true
conditions = {{ gameState = [ 'inworld,cursor_grabbed' ], ignoreStatesWithoutSource = false }}

[keyRebinds]
enabled = true
rebinds = [
    {{ fromKey = {ord('X')}, toKey = {ord('Y')}, enabled = true, useCustomOutput = true, customOutputVK = {ord('Y')} }},
    {{ fromKey = {ord('B')}, toKey = {ord('B')}, enabled = true, useCustomOutput = true, customOutputVK = 0, customOutputUnicode = {ord('é')} }},
    {{ fromKey = {ord('Z')}, toKey = 114, enabled = true }},
    {{ fromKey = {ord('P')}, toKey = {ord('Q')}, enabled = true, cursorState = 'cursor_grabbed' }},
]
""")

    def settings(self):
        return super().settings().replace("startupIndicatorMode = 0", "startupIndicatorMode = 0\nkeyRepeatStartDelay = 200\nkeyRepeatDelay = 20")

    def key_repeat(self):
        run = lambda name: check_game.subprocess.run(["hidutil", "property", "--get", name], capture_output=True, text=True).stdout.split()[-1]
        return tuple(int(run(name)) // 1000000 for name in ("HIDInitialKeyRepeat", "HIDKeyRepeat"))

    def play(self):
        own_repeat = self.key_repeat()
        self.reach_title()
        self.create_world()

        lines = self.chat("x marks")
        self.expect(lines == ["<Player> y marks"], f"X types a Y ({lines})")
        lines = self.chat("cab")
        self.expect(lines == ["<Player> caé"], f"B types an é ({lines})")
        lines = self.chat("p")
        self.expect(lines == ["<Player> p"], f"a rebind for the game stays out of the chat ({lines})")
        self.key(KEYS["z"])
        time.sleep(1.5)
        found = self.capture("rebound-f3").count(GREEN, (0.2, 0.5, 0.8, 1))
        self.expect(found > 300, f"Z opens the F3 screen ({found} pixels)")
        self.key(KEYS["z"])
        lines = self.chat("Shift And CAPS")
        self.expect(lines == ["<Player> Shift And CAPS"], f"capital letters work ({lines})")

        # macOS makes the repeats, but not for keys that a program presses.
        self.expect(self.key_repeat() == (200, 20), f"macOS repeats keys with the game's timing ({self.key_repeat()} ms)")
        check_game.subprocess.run(["open", "-a", "Finder"], check=True)
        time.sleep(2)
        self.expect(self.key_repeat() == own_repeat, f"and with its own in another program ({self.key_repeat()} ms, before {own_repeat})")
        _, left, top, _, height = self.need_window()
        self.drive("click", left + 40, top + height - 25)  # Finder's window can cover the rest
        time.sleep(1.5)
        self.expect(self.key_repeat() == (200, 20), f"and back in the game ({self.key_repeat()} ms)")

        normal = self.turn()
        self.expect(abs(normal[0]) > 5 and abs(normal[1]) < 1, f"the mouse turns the player by {normal[0]:.1f} degrees")
        again = self.turn()
        self.expect(abs(again[0] - normal[0]) < abs(normal[0]) * 0.03, f"and the same again ({again[0]:.1f})")
        back = self.turn(-300)
        self.expect(abs(back[0] + normal[0]) < abs(normal[0]) * 0.2, f"and back ({back[0]:.1f})")
        self.switch("g", "Fast")
        fast = self.turn()
        self.expect(abs(fast[0] / normal[0] - 2) < 0.1, f"a mode with the sensitivity 2.0 turns {fast[0] / normal[0]:.2f} times as far")
        self.switch("g", "Fullscreen")
        self.key(KEYS["n"])
        time.sleep(0.5)
        slow = self.turn()
        self.expect(abs(slow[0] / normal[0] - 0.5) < 0.05, f"the sensitivity hotkey with 0.5 turns {slow[0] / normal[0]:.2f} times as far")
        self.key(KEYS["n"])
        time.sleep(0.5)
        self.expect(abs(self.turn()[0] / normal[0] - 1) < 0.05, "and switches off again")

        before = self.rotation()
        holding = threading.Thread(target=self.drive, args=("hold", KEYS["h"], 1500))
        holding.start()
        time.sleep(0.8)
        held = self.mode()
        holding.join()
        time.sleep(0.5)
        self.expect((held, self.mode()) == ("Held", "Fullscreen"), f"a hotkey for holding works while it is down ({held}, then {self.mode()})")
        holding = threading.Thread(target=self.drive, args=("hold", KEYS["k"], 1200))
        holding.start()
        time.sleep(0.7)
        held = self.mode()
        holding.join()
        time.sleep(0.5)
        self.expect((held, self.mode()) == ("Fullscreen", "Released"), f"a hotkey for letting go works then ({held}, then {self.mode()})")
        self.key(KEYS["k"])
        time.sleep(0.5)
        self.drive("button", 3)
        self.expect(self.wait_for("Mouse", 3, lambda: self.mode() == "Mouse", 0.1), "a button at the side of the mouse is a hotkey")
        self.drive("button", 3)
        time.sleep(0.5)
        self.expect(self.mode() == "Fullscreen", "and switches back")

        self.key(KEYS["w"])
        time.sleep(0.7)
        self.expect(self.mode() == "Fullscreen", "a hotkey for menus does nothing in the game")
        self.tell_state("inworld,paused")
        self.key(KEY_ESCAPE)
        time.sleep(1)
        self.capture("paused")
        self.key(KEYS["w"])
        self.expect(self.wait_for("Paused", 3, lambda: self.mode() == "Paused", 0.1), "and works in the pause menu")
        self.key(KEYS["w"])
        time.sleep(0.5)
        self.key(KEY_ESCAPE)
        self.tell_state("inworld,unpaused")
        time.sleep(1)
        self.expect(self.rotation() == before, "the player looks where they did, after all this")
        for _ in range(3):
            self.drive("scroll", -1)
        self.capture("scrolled")
        lines = self.chat("/data get entity @s SelectedItemSlot")
        self.expect(lines and lines[-1].endswith(" 3"), f"three steps of the wheel select the fourth slot ({lines})")
        self.end()


class Info(Features):
    """Ninjabrain, cursors, the debug displays, the full screen, sizes of the window, and each page of the settings"""
    more_settings = """
[ninjabrainOverlay]
enabled = true
alwaysShow = true
apiBaseUrl = 'http://127.0.0.1:API_PORT'
bgColor = [ 10, 90, 30 ]
overlayScale = 0.3
relativeTo = 'bottomLeftScreen'
x = 20
y = -20

[cursors]
enabled = true
[cursors.title]
cursorName = 'Cross (Inverted, medium)'
cursorSize = 64
[cursors.ingame]
cursorName = 'Cross (Inverted, medium)'
cursorSize = 64
[cursors.wall]
cursorName = 'Arrow'
cursorSize = 32

[cursorTrail]
enabled = true
lifetimeMs = 3000
spriteSizePx = 20
color = [ 255, 0, 0 ]
opacity = 1.0
"""
    events = {
        "stronghold": {
            "resultType": "TRIANGULATION",
            "playerPosition": {"xInOverworld": 100.5, "zInOverworld": -200.5, "isInNether": False, "horizontalAngle": 45.0},
            "eyeThrows": [{"xInOverworld": 100.5, "zInOverworld": -200.5, "angle": 45.1, "angleWithoutCorrection": 45.1, "correction": 0.0, "error": 0.01, "type": "NORMAL"}],
            "predictions": [{"chunkX": -60, "chunkZ": 40, "certainty": 0.83, "overworldDistance": 1290.0},
                            {"chunkX": -61, "chunkZ": 41, "certainty": 0.12, "overworldDistance": 1310.0}],
        },
        "information-messages": {"informationMessages": [{"severity": "INFO", "type": "TEST", "message": "A message of the bot"}]},
        "boat": {"boatState": "VALID", "boatAngle": 12.5},
        "blind": {"isBlindModeEnabled": False, "hasDivine": False},
    }

    def settings(self):
        outer = self
        self.requests = []

        class Handler(BaseHTTPRequestHandler):
            def do_GET(self):
                outer.requests.append(self.path)
                name = self.path.split("/")[3] if self.path.count("/") >= 4 else ""
                self.send_response(200 if name in outer.events else 404)
                self.send_header("Content-Type", "text/event-stream")
                self.end_headers()
                try:
                    while name in outer.events:
                        self.wfile.write(f"data: {json.dumps(outer.events[name])}\n\n".encode())
                        self.wfile.flush()
                        time.sleep(2)
                except OSError:
                    pass

            def log_message(self, *arguments):
                pass

        server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        server.daemon_threads = True
        threading.Thread(target=server.serve_forever, daemon=True).start()
        text = super().settings().replace("API_PORT", str(server.server_port))
        text = text.replace("startupIndicatorMode = 0", "startupIndicatorMode = 0\nborderlessHotkey = [ 66 ]")
        return text.replace("[debug]", "[debug]\nshowPerformanceOverlay = true\nshowProfiler = true\nfakeCursor = true")

    def play(self):
        self.reach_title()
        picture = self.capture("info")
        found = picture.count((10, 90, 30), (0, 0.4, 0.8, 1))
        self.expect(found > 5000, f"the Ninjabrain overlay shows ({found} pixels)")
        self.expect(len({request.split("/")[3] for request in self.requests}) == 4, f"it asks for all events ({sorted(set(self.requests))})")

        _, left, top, width, height = self.need_window()
        for step in range(3):
            self.drive("click", left + 300 + step * 60, top + 80)
        self.drive("move", 200, 60)
        shown = self.capture("trail").count(RED)
        self.expect(shown > 500, f"the cursor leaves a trail ({shown} pixels)")

        self.key(KEY_I, "control")
        time.sleep(2)
        previous = self.capture("settings-modes")
        for name, x in (("overlays", 466), ("hotkeys", 566), ("inputs", 654), ("other", 730), ("appearance", 834), ("misc", 933), ("supporters", 1028)):
            _, left, top, _, height = self.need_window()
            self.drive("click", round(left + x / self.density), round(top + height - HEIGHT + 175 / self.density))
            time.sleep(1.5)
            picture = self.capture(f"settings-{name}")
            changed = difference(previous, picture, (0.2, 0.25, 0.8, 0.9))
            self.expect(changed > 0.01, f"the settings show the page {name} ({changed:.0%} changed)")
            previous = picture
        self.key(KEY_I, "control")
        time.sleep(1)

        self.key(KEY_F11)
        time.sleep(4)
        full = self.window()
        self.expect(full and full[3] > width * 1.2, f"F11 fills the screen ({full})")
        picture = self.capture("fullscreen")
        self.expect(not picture.is_plain(), "and shows the game")
        self.key(KEYS["j"])
        self.expect(self.wait_for("Thin", 5, lambda: self.mode() == "Thin"), "the hotkey works there")
        time.sleep(1.5)
        shown = self.capture("fullscreen-thin").share(MAGENTA)
        self.expect(shown > 0.6, f"with the background at the sides ({shown:.0%})")  # The displays cover some
        self.key(KEYS["j"])
        time.sleep(1)
        self.key(KEY_F11)
        time.sleep(4)
        window = self.window()
        self.expect(window and window[3:] == [width, height], f"F11 brings the window back ({window}, before {[left, top, width, height]})")

        _, left, top, width, height = self.need_window()
        self.drive("drag", left + width - 2, top + height - 2, left + width - 202, top + height - 102)
        time.sleep(2)
        window = self.window()
        # macOS can take the point for the side instead of the corner.
        self.expect(window[3] == width - 200 and window[4] in (height, height - 100), f"the window can get smaller ({window[3:]})")
        self.capture("smaller")
        self.key(KEYS["j"])
        self.expect(self.wait_for("Thin", 5, lambda: self.mode() == "Thin"), "and modes work in it")
        time.sleep(1.5)
        shown = self.capture("smaller-thin").share(MAGENTA)
        self.expect(shown > 0.5, f"with the background at the sides ({shown:.0%})")
        self.key(KEYS["j"])
        time.sleep(1)
        self.drive("drag", left + width - 202, top + height - 102, left + width + 100, top + height + 60)
        time.sleep(2)

        self.key(KEYS["j"])
        time.sleep(1)

        self.key(KEYS["b"])
        time.sleep(2)
        borderless = self.window()
        self.expect(borderless[3] > width + 200, f"the borderless hotkey fills the screen ({borderless})")
        self.capture("borderless")
        self.key(KEYS["b"])
        time.sleep(2)
        window = self.window()
        self.expect(window[1:] == [borderless[3] // 4, borderless[4] // 4, borderless[3] // 2, borderless[4] // 2], f"and leaves a window half as large in the middle ({window})")
        self.end()


class Newest(Looks, Input):
    """A version of the game that uses SDL. It needs Java 25."""
    window_library = "libSDL3.dylib"
    more_settings = """
[eyezoom]
cloneWidth = 24
cloneHeight = CLONE_HEIGHT
gridColor1 = [ 255, 255, 0 ]

[keyRebinds]
enabled = true
rebinds = [ { fromKey = 88, toKey = 89, enabled = true, useCustomOutput = true, customOutputVK = 89 } ]
""" + mode("EyeZoom", 384, 16384) + hotkey("z", "EyeZoom") + mode("Fast", 300, "'screenHeight'", "sensitivityOverrideEnabled = true\nmodeSensitivity = 2.0") + hotkey("g", "Fast")
    version = lwjgl_version = "26.3"
    backend = "opengl"
    options = check_game.OPTIONS.replace("version:2567\n", "") + "onboardAccessibility:false\nskipMultiplayerWarning:true\n"
    java_arguments = ("-XstartOnFirstThread", "--enable-native-access=ALL-UNNAMED", "--add-exports", "java.base/jdk.internal.misc=ALL-UNNAMED")

    def start(self):
        self.game_arguments = ("--graphicsBackend", self.backend)
        super().start()

    def play(self):
        self.reach_title()
        self.expect_square(self.capture("title"), "title")
        self.check_modes("title")
        self.check_settings("title", False)

        self.click(0, HEIGHT * self.density / check_game.GUI_SCALE // 4 + 58)
        time.sleep(3)
        self.capture("new-world")
        self.click(-80, -18)
        self.need("the world loads", 300, lambda: "joined the game" in self.game_log(), 1)
        time.sleep(12)
        self.capture("world")
        lines = self.chat("x marks")
        self.expect(lines == ["<Player> y marks"], f"X types a Y ({lines})")
        self.check_modes("world")
        self.check_settings("world", True)
        self.look_around("world", 0, 150)
        self.check_eyezoom()
        self.end()


class NewestVulkan(Newest):
    backend = "vulkan"

    def settings(self):
        return super().settings().replace("x = -20\n", "x = 20\n")  # With Vulkan, distances count from the edge inwards


class Latest(Newest):
    version = lwjgl_version = "26.4.1"


class LatestVulkan(NewestVulkan):
    version = lwjgl_version = "26.4.1"


class DesktopProcess:
    """A program in the session of the desktop. LWJGL 2 needs that, and does not work in a program that was started over SSH."""
    def __init__(self, command, folder, console):
        self.pid = self.returncode = None
        self.name = f"gui/{os.getuid()}/toolscreen.test.game"
        subprocess.run(["launchctl", "bootout", self.name], capture_output=True)
        job = folder.parent / "job.plist"
        job.write_bytes(plistlib.dumps({"Label": "toolscreen.test.game", "ProgramArguments": command, "WorkingDirectory": str(folder), "RunAtLoad": True,
                                        "StandardOutPath": str(console), "StandardErrorPath": str(console)}))
        subprocess.run(["launchctl", "bootstrap", self.name.rsplit("/", 1)[0], job], check=True)
        end = time.monotonic() + 10
        while self.pid is None and time.monotonic() < end:
            self.poll()
            time.sleep(0.1)

    def poll(self):
        state = subprocess.run(["launchctl", "print", self.name], capture_output=True, text=True).stdout
        if pid := re.search(r"^\tpid = (\d+)", state, re.M):
            self.pid = int(pid[1])
        elif self.returncode is None and self.pid:
            code = re.search(r"^\tlast exit code = (\d+)", state, re.M)
            self.returncode = int(code[1]) if code else -1
            subprocess.run(["launchctl", "bootout", self.name], capture_output=True)
        return self.returncode

    def wait(self, seconds=20):
        end = time.monotonic() + seconds
        while self.poll() is None:
            if time.monotonic() > end:
                raise subprocess.TimeoutExpired("the game", seconds)
            time.sleep(0.2)
        return self.returncode

    def send_signal(self, number):
        os.kill(self.pid, number)

    def kill(self):
        self.send_signal(signal.SIGKILL)


class Old(Newest):
    """A version of the game that uses LWJGL 2. Only for x64"""
    version = lwjgl_version = "1.8.9"
    window_library = "liblwjgl.dylib"
    atlas = "textures-atlas"
    options = "guiScale:2\nrenderDistance:3\nsoundCategory_master:0.0\npauseOnLostFocus:false\n"
    java_arguments, game_arguments = (), ("--userProperties", "{}")

    def java_output(self):
        return self.read_log(self.output / "console.log")  # It stays out of latest.log.

    def launch(self, command):
        return DesktopProcess(command, self.folder, self.output / "console.log")

    def click(self, x, y):
        self.density = 1.0  # It does not use the pixels of a Retina display
        super().click(x, y)

    def expect_square(self, picture, where):
        found = picture.count(CYAN, (0.8, 0, 1, 0.3))
        expected = (check_game.IMAGE_SIZE * 2) ** 2
        self.expect(abs(found - expected) < expected * 0.15, f"{where}: the image overlay has {found} pixels")

    def check_mode_is_off(self, where):
        """Toolscreen changes the resolution from Minecraft 1.13 on."""
        self.key(KEYS["j"])
        time.sleep(1.5)
        picture = self.capture(f"{where}-hotkey")
        self.expect(picture.share(MAGENTA) < 0.02, f"{where}: the hotkey of a mode changes nothing")
        self.expect_square(picture, where)

    def play(self):
        self.reach_title()
        self.check_mode_is_off("title")
        self.check_settings("title", False)

        self.click(0, HEIGHT // check_game.GUI_SCALE // 4 + 58)
        time.sleep(1.5)
        self.click(79, -42)
        time.sleep(1.5)
        self.capture("new-world")
        self.click(-80, -18)
        self.need("the world loads", 60, lambda: "logged in with entity id" in self.game_log(), 1)
        time.sleep(8)
        self.capture("world")
        lines = self.chat("x marks")
        self.expect(lines == ["<Player> y marks"], f"X types a Y ({lines})")
        self.look_around("world", 100, 150)
        self.check_mode_is_off("world")
        self.check_settings("world", True)
        self.end()


class Broken(Features):
    """A settings file that cannot be read"""
    def settings(self):
        return "configVersion = = 6\n[[mode"

    def play(self):
        self.need("the game shows its window", 120, self.window)
        self.need("Toolscreen says that it cannot read the settings", 60, lambda: re.search("(?i)config.*(fail|error|invalid|could not)", self.toolscreen_log()))
        time.sleep(15)
        picture = self.capture("broken")
        self.expect(picture.share((53, 83, 136), (0.27, 0.342, 0.73, 0.365)) > 0.8, "and a window that starts with a blue bar")
        self.expect((self.toolscreen / "config.toml").read_text() == self.settings(), "the file is as before")
        self.end()

    def check_logs(self):
        self.expect(not [*self.folder.glob("hs_err*"), *self.folder.glob("crash-reports/*")], "no crash report")


class Switches(Looks):
    """Films the screen while modes come and go. No frame may be empty or show another part of the game."""
    options = check_game.OPTIONS.replace("maxFps:60", "maxFps:260") + "enableVsync:false\n"

    def is_lime(self, color):
        red, green, blue = color
        return green > 80 and green > red * 1.3 and green > blue * 1.8

    def play(self):
        self.reach_title()
        self.create_world()
        self.chat("/gamemode spectator")
        self.chat("/tp @s 0.5 85 0.5 0 90")
        time.sleep(4)
        answers = self.chat("/setblock 0 80 0 minecraft:lime_concrete")  # Only this block is green, and only in the middle
        time.sleep(2)
        picture = self.capture("block")
        color = picture.pixel(picture.width / 2 - 40, picture.height / 2 - 28)
        if not self.is_lime(color):
            raise check_game.Stop(f"There is no green block to film: {color}, {answers}")
        _, left, top, width, height = self.need_window()
        x, y = left + width // 2 - 24, top + height - HEIGHT // 2 - 18  # Next to the crosshair
        for key, name, seconds in (("j", "Thin", 10), ("z", "EyeZoom", 30)):
            film = subprocess.Popen([self.tests / "toolscreen_game_driver", "film", *map(str, (x, y, 8, (seconds + 2) * 1000))], stdout=subprocess.PIPE, text=True)
            time.sleep(1)
            switches, end = 0, time.monotonic() + seconds
            while time.monotonic() < end:
                self.key(KEYS[key])
                time.sleep(0.17 + 0.013 * (switches % 7))
                switches += 1
            frames = [tuple(map(int, line.split())) for line in film.communicate()[0].splitlines()]
            wrong = [color for color in frames if not self.is_lime(color)]
            self.expect(len(frames) > seconds * 20 and switches > seconds, f"{name}: {len(frames)} frames of {switches} switches")
            self.expect(not wrong, f"{name}: none is empty or shows another part ({len(wrong)} do: {wrong[:5]})")
            if self.mode() != "Fullscreen":
                self.key(KEYS[key])
                time.sleep(1)
        self.end()


KINDS = {"switches": Switches, "looks": Looks, "input": Input, "info": Info, "broken": Broken, "old": Old, "newest": Newest, "newest-vulkan": NewestVulkan,
         "latest": Latest, "latest-vulkan": LatestVulkan}

if __name__ == "__main__":
    kind = KINDS.get(sys.argv.pop(1) if len(sys.argv) > 1 else "")
    if not kind:
        sys.exit(__doc__)
    check_game.main(kind, __doc__)
