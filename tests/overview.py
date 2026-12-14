#!/usr/bin/env python3

import argparse
from pathlib import Path

from hyprland_session import HyprlandSession, VirtualPointer, add_session_options, parse_options
from visual import area, frame, present_frames


def test(session):
    options = session.options
    assert session.ctl("plugin", "load", str(options.plugin.resolve())) == "ok"
    session.evaluate('hl.bind("F3", function() hl.plugin.hyprshelf.overview() end)')
    session.evaluate('hl.bind("mouse:275", hl.dsp.focus({workspace="m+1"}))')
    session.evaluate('hl.bind("mouse:276", hl.dsp.focus({workspace="m-1"}))')

    def key(name):
        session.run(options.wtype, "-k", name)

    def workspace(number):
        session.wait_for(f"workspace {number}", lambda: session.query("activeworkspace")["id"] == number)

    def capture(name, image=None):
        if options.frames:
            present_frames(options.frames, options.scale, **{name: image or frame(session)})

    def merged():
        clients = session.clients()
        return all(clients[name]["workspace"]["id"] == 1 for name in "ABC")

    def terminal(title, color):
        session.open_terminal(title, options=("-o", f"background={color}", "-o", "cursor_blink_interval=0", "-o", "confirm_os_window_close=0"))

    terminal("A", "#16596c")
    terminal("B", "#914661")
    session.clear_maximized_windows()
    session.evaluate("hl.dispatch(hl.dsp.focus({workspace=2}))")
    terminal("C", "#478754")
    session.clear_maximized_windows()
    session.evaluate("hl.dispatch(hl.dsp.focus({workspace=1}))")
    session.move_inside(session.clients()["A"])
    session.click()
    session.toggle()
    session.wait_for("B parked", lambda: session.card_titles() == {"B"})

    width, height = (round(session.monitor[axis] / options.scale) for axis in ("width", "height"))
    first, second = (width // 2 - 187, 78), (width // 2 + 39, 78)
    left = (round((width + 96) / 4), (height + 124) // 2)
    right = (width - left[0], left[1])

    def titles(image):
        return [area(session, image, (x - 55, 46, 110, 30)).tobytes() for x, _ in (first, second)]

    def previews(second=(145, 70, 97)):
        image = frame(session)
        for (x, y), color in [(left, (22, 89, 108)), (right, second)]:
            pixel = image.getpixel((round(x * options.scale), round((y + 40) * options.scale)))
            if any(abs(a - b) > 15 for a, b in zip(pixel, color)):
                return None
        return image

    with VirtualPointer(session) as pointer:
        key("F3")
        pointer.move(*right)
        try:
            grid = session.wait_for("stage and parked surface previews", previews)
        except RuntimeError:
            capture("missing-previews")
            raise
        capture("grid", grid)
        initial_titles = titles(grid)
        for button, expected in ((275, 2), (276, 1)):
            pointer.button(button, True)
            pointer.button(button, False)
            workspace(expected)

        session.evaluate('hl.bind("F8", hl.dsp.focus({workspace=2}), {release=true})')
        session.evaluate('hl.bind("CTRL + 2", hl.dsp.focus({workspace=1}))')
        session.evaluate('hl.bind("mouse:277", hl.dsp.focus({workspace=2}), {release=true})')
        session.evaluate('hl.bind("mouse_down", hl.dsp.focus({workspace=1}))')
        session.evaluate('hl.bind("F10", function() hl.plugin.hyprshelf.overview() end)')
        session.evaluate('hl.bind("2", function() overview_conflict = true end)')
        session.evaluate('hl.bind("mouse:272", function() overview_conflict = true end)')
        session.evaluate('hl.bind("mouse:278", function() hl.plugin.hyprshelf.overview() end)')
        key("F8")
        workspace(2)
        session.run(options.wtype, "-M", "ctrl", "-k", "2", "-m", "ctrl")
        workspace(1)
        pointer.button(277, True)
        workspace(1)
        pointer.button(277, False)
        workspace(2)
        pointer.scroll(15)
        workspace(1)

        key("2")
        workspace(2)
        capture("second")
        key("x")
        key("F10")
        key("1")
        key("Return")
        output = session.runtime / "keyboard-C.txt"
        session.wait_for("keyboard returned to C", lambda: output.exists() and output.read_text())
        assert output.read_text() == "1", output.read_text()
        workspace(2)

        pointer.button(278, True)
        pointer.button(278, False)
        pointer.move(*first)
        pointer.click()
        workspace(1)
        assert session.ctl("repl", "return overview_conflict == nil") == "true"
        pointer.move(*right)
        pointer.button(272, True)
        pointer.move(*second)
        capture("drag")
        key("Escape")
        pointer.button(272, False)
        assert session.clients()["B"]["workspace"]["id"] == 1
        pointer.move(*right)
        pointer.click()
        session.wait_for("B selected and promoted", lambda: session.focus() == "B" and session.card_titles() == {"A"})

        key("F3")
        pointer.drag(right, second)
        session.wait_for("B moved to second workspace", lambda: session.clients()["B"]["workspace"]["id"] == 2)
        workspace(1)
        pointer.click()
        workspace(2)
        capture("moved")
        pointer.move(10, 10)
        pointer.click()
        key("1")
        workspace(2)

        key("F3")
        pointer.drag(first, (second[0], height // 2))
        key("2")
        workspace(1)
        key("1")
        workspace(2)
        session.wait_for("space numbers stay in position after reorder", lambda: titles(frame(session)) == initial_titles)
        capture("reordered")
        pointer.move(first[0] + 89, 44)
        pointer.click()
        workspace(1)
        session.wait_for("space removed without closing clients", merged)
        capture("merged")

        pointer.drag((width // 2, (height + 124) // 2), (width // 2 + 285, 78))
        session.wait_for("B moved to Aux", lambda: session.clients()["B"]["workspace"]["name"] == "special:hyprshelf")
        key("0")
        session.wait_for("Aux active", lambda: session.query("monitors")[0]["specialWorkspace"]["name"] == "special:hyprshelf")
        capture("aux")
        key("1")
        workspace(1)
        pointer.move(width // 2 + 113, 78)
        pointer.click()
        workspace(2)
        capture("empty")
        key("1")
        workspace(1)
        pointer.move(width // 2 - 398, 78)
        pointer.click()
        session.wait_for("Shelf disabled", lambda: session.query("activeworkspace")["tiledLayout"] == "dwindle")
        pointer.click()
        session.wait_for("Shelf enabled", lambda: session.query("activeworkspace")["tiledLayout"] == "lua:hyprshelf")
        key("Escape")

        address = session.clients()["C"]["address"]
        session.evaluate(f'hl.dispatch(hl.dsp.window.float({{window="address:{address}",action="set"}}))')
        session.wait_for("floating C", lambda: session.clients()["C"]["floating"])
        key("F3")
        pointer.move(*right)
        key("p")
        session.wait_for("C pinned", lambda: session.clients()["C"]["pinned"])
        capture("pinned")
        key("p")
        session.wait_for("C unpinned", lambda: not session.clients()["C"]["pinned"])
        key("Escape")
        session.evaluate(f'hl.dispatch(hl.dsp.focus({{window="address:{address}"}}))')
        session.evaluate('hl.dispatch(hl.dsp.window.fullscreen({mode="fullscreen",action="set"}))')
        session.wait_for("C fullscreen", lambda: session.clients()["C"]["fullscreen"])
        key("F3")
        pointer.move(*right)
        fullscreen = session.wait_for("overview above fullscreen", lambda: previews((71, 135, 84)))
        capture("fullscreen", fullscreen)
        preview_width = (width - 144) / 2 - 16
        preview_height = preview_width * height / width
        close = (round(width - 78), round(right[1] - preview_height / 2 - 4))
        pointer.drag(close, right)
        assert "C" in session.clients()
        pointer.move(*close)
        capture("close_after_cancel")
        pointer.click()
        session.wait_for("C closed", lambda: "C" not in session.clients())
        key("2")
        workspace(2)
        key("1")
        workspace(1)
        assert session.ctl("reload") == "ok"
        key("2")
        workspace(1)
        assert not session.ctl("configerrors")

    session.evaluate('hl.bind("F3", function() hl.plugin.hyprshelf.overview() end)')
    session.evaluate('hl.workspace_rule({workspace="6",monitor="ShelfTest",default=true,persistent=true})')
    session.evaluate(f'hl.monitor({{output="ShelfTest",mode="1920x1200",position="auto-right",scale={options.scale}}})')
    assert session.ctl("output", "create", "headless", "ShelfTest") == "ok"
    session.wait_for("second monitor", lambda: len(session.query("monitors")) == 2)
    for number in (6, 7):
        session.evaluate(f"hl.dispatch(hl.dsp.focus({{workspace={number}}}))")
        workspace(number)
        assert session.query("activeworkspace")["monitor"] == "ShelfTest"
        session.open_terminal(f"Local{number}")
    key("F3")
    key("1")
    workspace(6)
    key("2")
    workspace(7)
    session.run(options.wtype, "-M", "ctrl", "-M", "shift", "-k", "Left", "-m", "shift", "-m", "ctrl")
    key("2")
    workspace(6)
    key("1")
    workspace(7)
    key("Escape")
    assert not session.ctl("configerrors")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Exercise the native overview in nested Hyprland.")
    add_session_options(parser)
    parser.set_defaults(packaged=True)
    parser.add_argument("--plugin", type=Path, required=True, help="Path to the native plugin")
    parser.add_argument("--frames", type=Path, help="Directory for screenshots")
    with HyprlandSession(parse_options(parser)) as session:
        test(session)
    print("PASS")
