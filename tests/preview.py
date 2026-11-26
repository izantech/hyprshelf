#!/usr/bin/env python3

import argparse
from contextlib import contextmanager
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from threading import Thread
from urllib.parse import parse_qs, urlsplit

from hyprland_session import HyprlandSession, VirtualPointer, add_session_options, parse_options, rectangle
from visual import area, frame


TITLE = "HyprShelf Preview"
COLORS = {
    "left": (32, 224, 32),
    "right": (208, 32, 224),
    "blue": (32, 64, 240),
    "orange": (240, 160, 32),
    "narrow": (224, 32, 32),
}


@contextmanager
def serve_page():
    source = Path(__file__).with_name("preview.html").read_bytes()

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, message, *args):
            pass

        def do_GET(self):
            url = urlsplit(self.path)
            if url.path == "/":
                self.respond(200, source)
            elif url.path == "/metrics":
                values = parse_qs(url.query)
                self.server.metrics = {key: int(values[key][0]) for key in ("width", "height", "pointerDowns", "clicks")}
                self.server.samples.append(self.server.metrics)
                self.respond(204)
            else:
                self.respond(404)

        def respond(self, status, body=b""):
            self.send_response(status)
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            if body:
                self.wfile.write(body)

    with ThreadingHTTPServer(("127.0.0.1", 0), Handler) as server:
        server.metrics = None
        server.samples = []
        web = Thread(target=server.serve_forever, daemon=True)
        web.start()
        try:
            yield server
        finally:
            server.shutdown()
            web.join()


def screenshot(session, client):
    return area(session, frame(session), rectangle(client))


def palette(image):
    return {
        name
        for name, rgb in COLORS.items()
        if sum(
            count for count, pixel in image.getcolors(maxcolors=image.width * image.height)
            if all(abs(a - b) < 20 for a, b in zip(rgb, pixel))
        ) >= image.width * image.height * 0.05
    }


def test(session, server, pointer):
    options = session.options
    plugin = options.plugin.resolve() if options.plugin else None
    session.open_terminal("A")
    session.open_terminal("C")
    url = f"http://127.0.0.1:{server.server_port}/"
    session.spawn(
        "browser",
        options.browser, f"--user-data-dir={session.runtime / 'browser'}",
        "--ozone-platform=wayland", "--no-first-run", "--no-default-browser-check",
        "--disable-component-update", "--disable-background-networking",
        "--disable-background-timer-throttling", "--disable-renderer-backgrounding",
        "--disable-backgrounding-occluded-windows", f"--app={url}",
    )
    session.wait_for("browser window", lambda: session.clients().get(TITLE))
    session.clear_maximized_windows()
    if plugin:
        assert plugin.is_file(), plugin
        result = session.ctl("plugin", "load", str(plugin))
        assert result == "ok", result

    _, focus, _ = session.snapshot("Before enabling")
    assert focus == TITLE, focus
    session.toggle()
    _, focus, enabled = session.snapshot("Browser on stage")
    assert focus == TITLE, focus
    def match_stage():
        metrics = server.metrics
        _, _, width, height = enabled[TITLE]
        if metrics and abs(metrics["width"] - width) <= 2 and abs(metrics["height"] - height) <= 2:
            return metrics

    stage = session.wait_for("stage viewport", match_stage)
    print(f"Stage browser viewport {stage['width']}x{stage['height']}", flush=True)

    pointer.move_inside(session.clients()["C"])
    pointer.click()
    _, focus, shelved = session.snapshot("Browser shelved")
    assert focus == "C" and shelved[TITLE] == enabled["C"], (focus, shelved)
    card = session.clients()[TITLE]
    after_shelving = len(server.samples)

    def card_frame(colors):
        image = screenshot(session, session.clients()[TITLE])
        found = palette(image)
        if colors <= found:
            return image

    if plugin:
        for color in ("blue", "orange"):
            image = session.wait_for(f"scaled preview with {color} motion", lambda: card_frame({"left", color, "right"}))
            if options.frames:
                options.frames.mkdir(parents=True, exist_ok=True)
                image.save(options.frames / f"card-{options.scale:g}-{color}.png")
        sizes = {(sample["width"], sample["height"]) for sample in server.samples[after_shelving:]}
        assert sizes == {(stage["width"], stage["height"])}, sizes
        print("Card shows both animation colors at preserved stage viewport size", flush=True)
    else:
        session.wait_for("red reflowed Lua card", lambda: card_frame({"narrow"}))
        session.wait_for("Lua card viewport", lambda: server.metrics["width"] < stage["width"])

    x, y, width, height = rectangle(card)
    pointer.move(x + width - 5, y + height // 2)
    click_position = session.query("cursorpos")
    before_click = server.metrics
    before_sequence = len(server.samples)
    pointer.click()
    _, focus, promoted = session.snapshot("Browser promoted at right edge")
    assert focus == TITLE and promoted == enabled, (focus, promoted)
    session.wait_for("browser telemetry after click", lambda: len(server.samples) >= before_sequence + 3)
    if plugin:
        assert session.query("cursorpos") == click_position
        assert server.metrics["pointerDowns"] == before_click["pointerDowns"], server.metrics
        assert server.metrics["clicks"] == before_click["clicks"], server.metrics
        print("Promotion click consumed before reaching browser content", flush=True)

        pointer.move_inside(session.clients()[TITLE])
        pointer.click()
        session.wait_for("browser click on stage", lambda: server.metrics["clicks"] > before_click["clicks"])
        assert server.metrics["clicks"] == before_click["clicks"] + 1, server.metrics
        assert server.metrics["pointerDowns"] == before_click["pointerDowns"] + 1, server.metrics
        print("Normal stage click reached browser content exactly once", flush=True)

        pointer.move_inside(session.clients()["C"])
        pointer.click()
        session.wait_for("browser shelved for unload", lambda: rectangle(session.clients()[TITLE]) == shelved[TITLE])
        result = session.ctl("plugin", "unload", str(plugin))
        assert result == "ok", result
        session.wait_for("dwindle after plugin unload", lambda: session.query("activeworkspace")["tiledLayout"] == "dwindle")
        _, _, unloaded = session.snapshot("Plugin unloaded")
        assert unloaded.keys() == enabled.keys(), unloaded
        assert all("hyprshelf-card" not in client["tags"] for client in session.clients().values())
        if options.packaged:
            assert session.ctl("plugin", "load", str(plugin)) == "ok"
            session.toggle()
            session.wait_for("live preview after reloading", lambda: card_frame({"left", "blue", "right"}))
        else:
            session.toggle()
            layout, focus, fallback = session.snapshot("Shelf re-enabled in Lua")
            assert layout == "lua:hyprshelf" and focus == "C" and fallback[TITLE][0] < fallback["C"][0], fallback
            session.wait_for("Lua preview after unloading", lambda: card_frame({"narrow"}))

    session.toggle()
    layout, _, restored = session.snapshot("Shelf disabled")
    assert layout == "dwindle" and restored.keys() == enabled.keys(), (layout, restored)
    assert all("hyprshelf-card" not in client["tags"] for client in session.clients().values())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Verify animated browser previews in nested Hyprland.")
    add_session_options(parser)
    parser.add_argument("--browser", default="chromium", help="Path to a Chromium-based browser")
    parser.add_argument("--frames", type=Path, help="Directory to save preview frames")
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--plugin", type=Path, help="Path to the native HyprShelf plugin")
    mode.add_argument("--lua-control", action="store_true", help="Verify the browser fixture against Lua-only resizing")
    with serve_page() as server, HyprlandSession(parse_options(parser)) as session:
        with VirtualPointer(session) as pointer:
            test(session, server, pointer)
    print("PASS")
