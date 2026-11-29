#!/usr/bin/env python3

import argparse
import json
from pathlib import Path
import subprocess
import tempfile
import threading
import time

from PIL import Image

from hyprland_session import HyprlandSession, VirtualPointer, add_session_options, center, hold_modifier, parse_options, rectangle
from visual import screencopy

ROOT = Path(__file__).resolve().parents[1]

ESC = r"\033"
HTOP = rf"""
printf '{ESC}[1;36m  CPU {ESC}[32m||||||||||||{ESC}[90m.......  {ESC}[0m 58.2%%\n'
printf '{ESC}[1;36m  Mem {ESC}[32m|||||||{ESC}[33m|||{ESC}[90m.........{ESC}[0m 6.1G/16.0G\n'
printf '{ESC}[1;36m  Swp {ESC}[90m...................{ESC}[0m 0K/8.0G\n\n'
printf '{ESC}[30;42m  PID USER      CPU%% MEM%%  COMMAND            {ESC}[0m\n'
printf ' 1204 demo     41.3  3.2  render-worker\n 2210 demo     12.8  1.1  compositor\n 3318 demo      6.4  8.7  index-service\n  871 root       2.1  0.4  scheduler\n 4102 demo      1.3  2.9  sync-daemon\n  412 root       0.2  0.1  systemd-journald\n'
exec sleep 600
"""
FILES = rf"""
printf '{ESC}[1;34m~/projects/atlas{ESC}[0m  {ESC}[90m(main){ESC}[0m\n\n'
printf '{ESC}[1;34mdrwxr-xr-x{ESC}[0m  src/\n{ESC}[1;34mdrwxr-xr-x{ESC}[0m  docs/\n{ESC}[1;34mdrwxr-xr-x{ESC}[0m  assets/\n{ESC}[1;34mdrwxr-xr-x{ESC}[0m  tests/\n'
printf '{ESC}[1;32m-rwxr-xr-x{ESC}[0m  build.sh\n-rw-r--r--  Makefile\n-rw-r--r--  README.md\n-rw-r--r--  LICENSE\n-rw-r--r--  notes.txt\n-rw-r--r--  config.toml\n'
exec sleep 600
"""
EDITOR = rf"""
printf '{ESC}[90m  1 {ESC}[35mfn {ESC}[33mmain{ESC}[0m() {{\n'
printf '{ESC}[90m  2 {ESC}[0m    {ESC}[35mlet{ESC}[0m cards = {ESC}[33mload{ESC}[0m({ESC}[32m"strip"{ESC}[0m);\n'
printf '{ESC}[90m  3 {ESC}[0m    {ESC}[35mfor{ESC}[0m card {ESC}[35min{ESC}[0m cards {{\n'
printf '{ESC}[90m  4 {ESC}[0m        card.{ESC}[33mrender{ESC}[0m();\n'
printf '{ESC}[90m  5 {ESC}[0m    }}\n{ESC}[90m  6 {ESC}[0m}}\n{ESC}[90m  7 {ESC}[0m\n'
printf '{ESC}[90m  8 {ESC}[36m// stage and shelf{ESC}[0m\n'
printf '{ESC}[90m  9 {ESC}[35mfn {ESC}[33mpromote{ESC}[0m(card) {{ {ESC}[36m/* ... */{ESC}[0m }}\n'
exec sleep 600
"""
LOGS = rf"""
printf '{ESC}[90m12:04:01{ESC}[0m {ESC}[32mINFO {ESC}[0m server listening on :8080\n'
printf '{ESC}[90m12:04:02{ESC}[0m {ESC}[32mINFO {ESC}[0m worker 1 ready\n'
printf '{ESC}[90m12:04:05{ESC}[0m {ESC}[33mWARN {ESC}[0m cache miss ratio 0.42\n'
printf '{ESC}[90m12:04:09{ESC}[0m {ESC}[32mINFO {ESC}[0m job 4411 finished in 212ms\n'
printf '{ESC}[90m12:04:11{ESC}[0m {ESC}[31mERROR{ESC}[0m retry 2/3: upstream timeout\n'
printf '{ESC}[90m12:04:14{ESC}[0m {ESC}[32mINFO {ESC}[0m job 4412 finished in 187ms\n'
printf '{ESC}[90m12:04:18{ESC}[0m {ESC}[32mINFO {ESC}[0m checkpoint saved\n'
exec sleep 600
"""

DEMO = (
    ("Monitor", "btop", HTOP, "#0f1c24", "#cfe8ef"),
    ("Files", "org.kde.dolphin", FILES, "#1d1b2b", "#e2dcf5"),
    ("main.rs", "micro", EDITOR, "#2a2118", "#f1e6d2"),
    ("server.log", "Alacritty", LOGS, "#14241a", "#d4ecd9"),
)


class Recorder(threading.Thread):
    def __init__(self, session, fps):
        super().__init__(daemon=True)
        self.session = session
        self.interval = 1 / fps
        self.frames = []
        self.running = True

    def run(self):
        while self.running:
            started = time.monotonic()
            try:
                self.frames.append((started, screencopy(self.session)[0]))
            except Exception:
                pass
            time.sleep(max(0, self.interval - (time.monotonic() - started)))

    def stop(self):
        self.running = False
        self.join()


def open_demo(session):
    for title, app_id, script, background, foreground in DEMO:
        session.open_terminal(
            title, app_id=app_id,
            options=(
                "-o", f"background={background}", "-o", f"foreground={foreground}",
                "-o", "font_size=16", "-o", "cursor_blink_interval=0", "-o", "cursor_shape=underline",
                "-o", "window_padding_width=10", "-o", "confirm_os_window_close=0",
            ),
            command=("sh", "-c", script),
        )
    session.clear_maximized_windows()


def style(session, width, height):
    session.evaluate(f'hl.monitor({{ output = "", mode = "{width}x{height}", position = "0x0", scale = 1 }})')
    session.wait_for("output size", lambda: [m for m in session.query("monitors") if (m["width"], m["height"]) == (width, height)])
    session.monitor = session.query("monitors")[0]
    session.evaluate("""hl.config({
        animations = { enabled = true },
        general = { gaps_in = 6, gaps_out = 14, border_size = 0 },
        decoration = { rounding = 12 },
        misc = { background_color = 0xff2b3040, disable_hyprland_logo = true, disable_splash_rendering = true },
    })""")


def click_card(session, pointer, title):
    pointer.move_inside(session.clients()[title])
    time.sleep(0.5)
    pointer.click()


def join_card(session, pointer, title):
    pointer.move_inside(session.clients()[title])
    time.sleep(0.5)
    session.evaluate(f"{session.shelf}.join()")


def storyboard(session, pointer):
    time.sleep(0.9)
    session.toggle()
    time.sleep(1.4)
    cards = session.card_titles()
    assert len(cards) == 3, cards
    second = sorted(cards)[0]
    click_card(session, pointer, second)
    time.sleep(1.4)
    third = sorted(session.card_titles())[-1]
    click_card(session, pointer, third)
    time.sleep(1.4)
    candidate = sorted(session.card_titles())[0]
    join_card(session, pointer, candidate)
    time.sleep(1.5)
    remaining = sorted(session.card_titles())
    clients = session.clients()
    start = center(rectangle(clients[remaining[-1]]))
    end = center(rectangle(clients[remaining[0]]))
    pointer.move(*start)
    time.sleep(0.3)
    pointer.button(272, True)
    steps = 12
    for index in range(1, steps + 1):
        pointer.move(round(start[0] + (end[0] - start[0]) * index / steps), round(start[1] + (end[1] - start[1]) * index / steps))
        time.sleep(0.05)
    time.sleep(0.4)
    pointer.button(272, False)
    time.sleep(1.4)
    pointer.move(session.monitor["width"] - 5, session.monitor["height"] - 5)
    time.sleep(0.9)
    still = screencopy(session)[0]
    session.toggle()
    time.sleep(1.4)
    return still


def encode(frames, gif, width, fps, start, end):
    step = 1 / fps
    picked = []
    t = start
    index = 0
    while t < end and index < len(frames):
        while index + 1 < len(frames) and frames[index + 1][0] <= t:
            index += 1
        picked.append(frames[index][1])
        t += step
    height = round(picked[0].height * width / picked[0].width)
    with tempfile.TemporaryDirectory() as directory:
        for number, image in enumerate(picked):
            image.resize((width, height), Image.LANCZOS).save(Path(directory) / f"{number:04d}.png")
        palette = Path(directory) / "palette.png"
        source = ["-framerate", str(fps), "-i", str(Path(directory) / "%04d.png")]
        subprocess.run(["ffmpeg", "-loglevel", "error", "-y", *source, "-vf", "palettegen=max_colors=192:stats_mode=diff", str(palette)], check=True)
        gif.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run(
            ["ffmpeg", "-loglevel", "error", "-y", *source, "-i", str(palette), "-lavfi",
             "paletteuse=dither=bayer:bayer_scale=4:diff_mode=rectangle", "-loop", "0", str(gif)],
            check=True,
        )
    print(f"{gif}: {len(picked)} frames, {gif.stat().st_size / 1e6:.2f} MB, {width}x{height}", flush=True)


def test(session, options):
    plugin = session.ctl("plugin", "load", str(options.plugin.resolve()))
    assert plugin == "ok", plugin
    style(session, options.size[0], options.size[1])
    session.ctl("dismissnotify")
    open_demo(session)
    session.move_pointer(session.monitor["width"] - 5, session.monitor["height"] - 5)
    time.sleep(1.0)
    session.ctl("dismissnotify")

    with VirtualPointer(session) as pointer:
        recorder = Recorder(session, options.fps)
        recorder.start()
        begin = time.monotonic()
        still = storyboard(session, pointer)
        finish = time.monotonic()
        recorder.stop()

    frames = recorder.frames
    assert frames, "No frames captured"
    encode(frames, options.gif, options.width, options.fps, begin, finish)
    options.png.parent.mkdir(parents=True, exist_ok=True)
    still.save(options.png, optimize=True)
    print(f"{options.png}: {still.width}x{still.height}, {options.png.stat().st_size / 1e6:.2f} MB", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Record the README demo GIF and still from a nested Hyprland session.")
    add_session_options(parser)
    parser.add_argument("--plugin", type=Path, default=ROOT / "native" / "hyprshelf.so", help="Plugin binary to load")
    parser.add_argument("--gif", type=Path, default=ROOT / "docs" / "media" / "hyprshelf.gif", help="Output GIF")
    parser.add_argument("--png", type=Path, default=ROOT / "docs" / "media" / "hyprshelf.png", help="Output still")
    parser.add_argument("--width", type=int, default=1000, help="GIF width in pixels")
    parser.add_argument("--fps", type=int, default=12, help="GIF frame rate")
    parser.add_argument("--size", default="1600x900", help="Nested output size as WIDTHxHEIGHT")
    options = parse_options(parser)
    options.packaged = True
    options.size = tuple(int(part) for part in options.size.split("x"))
    with HyprlandSession(options) as session:
        test(session, options)
    print("PASS")
