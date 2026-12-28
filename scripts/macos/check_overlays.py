#!/usr/bin/env python3
"""Starts Minecraft with a window overlay and a browser overlay, and checks that they are live and take input.

check_overlays.py <x64|arm64> <unpacked package folder> <java home> <folder of the test programs> <output folder>

Everything else is as in check_game.py.
"""
import subprocess
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

sys.dont_write_bytecode = True
import check_game  # noqa: E402

TITLE = "Toolscreen overlay test"
RED, BLUE, YELLOW = (230, 51, 51), (51, 51, 230), (242, 204, 26)
CSS, WEBGL, VIDEO, BLINK = (40, 200, 90), (230, 120, 20), (180, 60, 200), (0, 0, 0)
KEY_K, KEY_R, KEY_M = "40", "15", "46"
PAGE_WIDTH, PAGE_HEIGHT = 500, 200  # Five parts of 100 pixels, and the last one is transparent

PAGE = f"""<!doctype html><title>Page</title><style>
html {{ overflow: hidden }}
body {{ margin: 0; background: transparent }}
body > * {{ position: absolute; top: 0; width: 100px; height: {PAGE_HEIGHT}px }}
</style>
<div style="left: 0; background: rgb{CSS}"></div>
<canvas id="webgl" width="100" height="{PAGE_HEIGHT}" style="left: 100px"></canvas>
<video id="video" autoplay muted playsinline style="left: 200px; object-fit: fill"></video>
<div id="blink" style="left: 300px; background: black"></div>
<canvas id="source" width="100" height="{PAGE_HEIGHT}" style="left: 1000px"></canvas>
<script>
const gl = webgl.getContext("webgl"), context = source.getContext("2d");
video.srcObject = source.captureStream(30);
function frame() {{
  gl.clearColor({WEBGL[0] / 255}, {WEBGL[1] / 255}, {WEBGL[2] / 255}, 1);
  gl.clear(gl.COLOR_BUFFER_BIT);
  context.fillStyle = "rgb{VIDEO}";
  context.fillRect(0, 0, 100, {PAGE_HEIGHT});
  requestAnimationFrame(frame);
}}
frame();
let count = 0;
setInterval(() => {{ blink.style.background = ++count % 2 ? "white" : "black"; }}, 700);
setInterval(() => fetch("/alive?" + count + "&" + video.currentTime), 1000);
</script>"""

OVERLAYS = f"""
[[windowOverlay]]
name = 'Panel'
windowTitle = '{TITLE}'
executableName = 'toolscreen_game_driver'
relativeTo = 'topLeftScreen'
x = 40
y = 40
fps = 30
enableInteraction = true

[[browserOverlay]]
name = 'Page'
url = 'PAGE_URL'
browserWidth = {PAGE_WIDTH}
browserHeight = {PAGE_HEIGHT}
relativeTo = 'bottomRightScreen'
x = -40
y = -40
fps = 30
transparentBackground = true
"""


class Overlays(check_game.Game):
    def settings(self):
        outer = self
        self.requests = []

        class Handler(BaseHTTPRequestHandler):
            def do_GET(self):
                outer.requests.append(self.path)
                data = PAGE.encode() if self.path == "/" else b""
                self.send_response(200)
                self.send_header("Content-Type", "text/html")
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)

            def log_message(self, *arguments):
                pass

        server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        text = super().settings()
        sources = "sources = [ { type = 'Mirror'"
        assert sources in text
        text = text.replace(sources, "sources = [ { type = 'WindowOverlay', id = 'Panel' }, { type = 'BrowserOverlay', id = 'Page' }, { type = 'Mirror'")
        return text + OVERLAYS.replace("PAGE_URL", f"http://127.0.0.1:{server.server_port}/")

    def events(self):
        return self.panel_log.read_text().splitlines()

    def panel_area(self, picture, width=300, height=228):
        """The shares of the window that the overlay covers. It has the pixels of the panel's screen."""
        left, top = 40, 40
        return (left / picture.width, top / picture.height, (left + width * self.density) / picture.width, (top + height * self.density) / picture.height)

    def click_panel(self, x, y):
        """A point of the panel's content, in its own points. Its title bar is 28 points high."""
        _, left, top, _, height = self.need_window()
        self.drive("click", round(left + 40 / self.density + x), round(top + height - check_game.HEIGHT + 40 / self.density + 28 + y))

    def is_covered(self):
        """The game window is in the middle of the screen, and the other one has to be under it."""
        order = [line for line in self.drive("order").splitlines() if line in (str(self.process.pid), str(self.panel.pid))]
        return order[:1] == [str(self.process.pid)]

    def check_panel(self):
        area = lambda: self.panel_area(self.capture())
        half = 150 * 200 * 4 if self.density == 2 else 150 * 200
        shown = self.wait_for("the window overlay", 15, lambda: self.capture().count(RED, area()) > half * 0.9)
        picture = self.capture("overlays")
        self.expect(shown, f"the window overlay shows the red half ({picture.count(RED, area())} of {half:.0f} pixels)")
        self.expect(picture.count(BLUE, area()) > half * 0.9, "and the blue one")

        self.click_panel(75, 100)
        clicked = self.wait_for("a click", 5, lambda: any(line.startswith("down") for line in self.events()))
        self.expect(clicked, f"a click reaches the window: {self.events()}")
        line = next((line for line in self.events() if line.startswith("down")), "down 0 0").split()
        self.expect(abs(int(line[1]) - 75) <= 1 and abs(int(line[2]) - 100) <= 1, f"at the right place ({line[1]}, {line[2]})")
        self.expect(self.wait_for("the release", 3, lambda: any(line.startswith("up") for line in self.events())), "and so does its release")
        self.expect(self.wait_for("yellow", 5, lambda: self.capture().count(YELLOW, area()) > half * 0.9), "the overlay shows the change")
        self.key(KEY_K)
        self.expect(self.wait_for("a key", 3, lambda: "key k" in self.events()), "a key reaches the window")
        self.expect("java" in self.drive("status"), "the game keeps the focus of the Mac")
        self.expect(self.is_covered(), "the window stays behind the game")
        self.key(KEY_R)
        wide = lambda: self.capture().count(BLUE, self.panel_area(self.capture(), 400, 278))
        larger = 200 * 250 * self.density ** 2
        self.expect(self.wait_for("the new size", 5, lambda: wide() > larger * 0.9), f"the overlay follows a new window size ({wide()} of {larger:.0f} pixels)")
        self.capture("larger")

        count = len(self.events())
        self.expect("active" in self.events(), "the window was told that it is active")
        _, left, top, width, height = self.need_window()
        self.drive("click", left + width // 2, top + height - 60)  # Beside both overlays
        self.key(check_game.KEY_J)
        self.expect(self.wait_for("the Thin mode", 5, lambda: self.mode() == "Thin"), "after a click beside it the keys go to the game")
        self.expect(self.events()[count:] == ["inactive"], f"and no longer to the window, which knows it ({self.events()[count:]})")
        self.key(check_game.KEY_J)
        self.wait_for("the Fullscreen mode", 5, lambda: self.mode() == "Fullscreen")

    def page_part(self, index, picture):
        left = picture.width - 40 - PAGE_WIDTH + index * 100 + 10
        top = picture.height - 40 - PAGE_HEIGHT + 10
        return left / picture.width, top / picture.height, (left + 80) / picture.width, (top + PAGE_HEIGHT - 20) / picture.height

    def check_page(self):
        def share(index, color):
            picture = self.capture()
            return picture.share(color, self.page_part(index, picture))

        for index, (color, name) in enumerate(((CSS, "the page"), (WEBGL, "WebGL"), (VIDEO, "a video"))):
            self.expect(self.wait_for(name, 15, lambda: share(index, color) > 0.95), f"the browser overlay shows {name} ({share(index, color):.0%})")
        picture = self.capture("page")
        # The colors of the title screen behind it, which are neither plain nor those of the page
        pixels = list(picture.part(*self.page_part(4, picture)))
        self.expect(len(set(pixels)) > 50, f"the transparent part shows the game ({len(set(pixels))} colors)")
        seen = set()
        end = time.monotonic() + 6
        while time.monotonic() < end and len(seen) < 2:
            seen.add("white" if share(3, (255, 255, 255)) > 0.9 else "black" if share(3, BLINK) > 0.9 else "between")
            seen.discard("between")
        self.expect(len(seen) == 2, f"it keeps moving ({', '.join(sorted(seen))})")

    def check_minimised(self):
        self.click_panel(75, 100)
        self.key(KEY_M)
        self.expect(self.wait_for("the window in the Dock", 5, lambda: not self.drive("window", self.panel.pid)), "the window goes into the Dock")
        time.sleep(1)
        shown = self.capture("minimised").count(BLUE, self.panel_area(self.capture(), 400, 278))
        self.expect(shown > 200 * 200 * self.density ** 2, "and its overlay keeps the last picture, as on Windows")

    def play(self):
        self.panel_log = self.output / "panel.log"
        self.panel = subprocess.Popen([self.tests / "toolscreen_game_driver", "panel", TITLE], stdin=subprocess.DEVNULL, stdout=open(self.panel_log, "wb"))
        try:
            self.reach_title()
            self.check_panel()
            self.check_page()
            self.check_minimised()
            self.key(check_game.KEY_Q, "command")
            self.expect(self.wait_for_end() == 0, "the game ends normally")
        finally:
            self.panel.kill()

    def wait_for_end(self):
        try:
            return self.process.wait(30)
        except subprocess.TimeoutExpired:
            return None


if __name__ == "__main__":
    check_game.main(Overlays, __doc__)
