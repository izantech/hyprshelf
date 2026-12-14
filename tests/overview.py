#!/usr/bin/env python3

import argparse
import re
from pathlib import Path

from hyprland_session import HyprlandSession, VirtualPointer, add_session_options, hold_key, parse_options
from visual import area, frame, present_frames


def overview_bar(width, spaces):
    action, gap, separation = 132, 16, 40
    available = width - min(120, width * 0.1)
    fixed = 3 * action + 2 * separation + spaces * gap
    card = min(210, max(120, (available - fixed) / spaces))
    natural = fixed + spaces * card
    fit = min(1, available / natural)
    x = (width - natural * fit) / 2
    tiles = []
    for tile_width, spacing in [(action, separation), *[(card, gap)] * spaces, (action, separation), (action, 0)]:
        tiles.append((x, x + tile_width * fit))
        x += (tile_width + spacing) * fit
    return tiles


def bar_center(tile):
    return round(sum(tile) / 2), 78


def window_targets(width, height):
    grid_width = width - min(120, width * 0.1)
    grid_height = height - 164 - min(40, (height - 164) / 8)
    cell_width = (grid_width - 24) / 2
    center_y = round(164 + grid_height / 2)
    left = (round(width / 2 - (cell_width + 24) / 2), center_y)
    right = (round(width / 2 + (cell_width + 24) / 2), center_y)
    preview_height = min((cell_width - 16) * height / width, grid_height - 54)
    card_width = min(cell_width, max(180, preview_height * width / height + 16))
    close = (
        round(right[0] + card_width / 2 - 18),
        round(164 + (grid_height - preview_height) / 2 - 4),
    )
    return left, right, close


def test(session):
    options = session.options
    assert session.ctl("plugin", "load", str(options.plugin.resolve())) == "ok"
    session.evaluate('hl.bind("F3", function() hl.plugin.hyprshelf.overview() end)')
    session.evaluate('hl.bind("mouse:275", hl.dsp.focus({workspace="m+1"}))')
    session.evaluate('hl.bind("mouse:276", hl.dsp.focus({workspace="m-1"}))')

    def key(name):
        session.run(options.wtype, "-k", name)

    def check_terminal(title, digit):
        session.run(options.wtype, "-k", digit, "-k", "Return")
        output = session.runtime / f"keyboard-{title}.txt"
        received = session.wait_for(f"keyboard returned to {title}", lambda: output.exists() and output.read_text())
        assert received == digit, received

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
    shelf, first_tile, second_tile, _, _ = overview_bar(width, 2)
    first, second = map(bar_center, (first_tile, second_tile))
    _, _, single_add, single_aux = overview_bar(width, 1)
    left, right, close = window_targets(width, height)

    def titles(image):
        return [area(session, image, (x - 40, 46, 80, 30)).tobytes() for x, _ in (first, second)]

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
        with hold_key(session, "F8"):
            assert session.query("activeworkspace")["id"] == 1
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
        check_terminal("C", "1")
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
        pointer.move(round(first_tile[1] - 16), 44)
        pointer.click()
        workspace(1)
        session.wait_for("space removed without closing clients", merged)
        capture("merged")

        pointer.drag((width // 2, left[1]), bar_center(single_aux))
        session.wait_for("B moved to Aux", lambda: session.clients()["B"]["workspace"]["name"] == "special:hyprshelf")
        key("0")
        session.wait_for("Aux active", lambda: session.query("monitors")[0]["specialWorkspace"]["name"] == "special:hyprshelf")
        capture("aux")
        key("1")
        workspace(1)
        pointer.move(*bar_center(single_add))
        pointer.click()
        workspace(2)
        capture("empty")
        key("1")
        workspace(1)
        pointer.move(*bar_center(shelf))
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
        session.focus_window("C")
        session.evaluate('hl.dispatch(hl.dsp.window.fullscreen({mode="fullscreen",action="set"}))')
        session.wait_for("C fullscreen", lambda: session.clients()["C"]["fullscreen"])
        key("F3")
        pointer.move(*right)
        fullscreen = session.wait_for("overview above fullscreen", lambda: previews((71, 135, 84)))
        capture("fullscreen", fullscreen)
        close_event = re.compile(rb"xdg_toplevel[#@]\d+\.close\(")
        with (session.runtime / "hyprland.log").open("rb") as trace:
            trace.seek(0, 2)
            # Each pointer round trip waits for Hyprland to process the gesture.
            pointer.drag(close, right)
            assert not close_event.search(trace.read())
            pointer.move(*close)
            capture("close_after_cancel")
            pointer.click()
            assert len(close_event.findall(trace.read())) == 1
        session.wait_for("C closed", lambda: "C" not in session.clients())
        key("2")
        workspace(2)
        key("1")
        workspace(1)
        assert session.ctl("reload") == "ok"
        session.focus_window("A")
        check_terminal("A", "2")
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
    session.evaluate('hl.bind("F8", hl.dsp.focus({workspace=1}))')
    key("F8")
    workspace(1)
    primary = session.query("activeworkspace")
    monitor = next(monitor for monitor in session.query("monitors") if monitor["name"] == "ShelfTest")
    shelf_x, shelf_y = bar_center(overview_bar(round(monitor["width"] / monitor["scale"]), 2)[0])
    with VirtualPointer(session) as pointer:
        pointer.move(monitor["x"] + shelf_x, monitor["y"] + shelf_y)
        pointer.click()
    session.wait_for(
        "Shelf toggled on the overview monitor",
        lambda: any(w.get("id") == 7 and w["tiledLayout"] == "lua:hyprshelf" for w in session.query("workspaces")),
    )
    workspace(1)
    assert session.query("activeworkspace")["tiledLayout"] == primary["tiledLayout"]
    key("Escape")
    assert not session.ctl("configerrors")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Exercise the native overview in nested Hyprland.")
    add_session_options(parser)
    parser.set_defaults(packaged=True)
    parser.add_argument("--plugin", type=Path, required=True, help="Path to the native plugin")
    parser.add_argument("--frames", type=Path, help="Directory for screenshots")
    with HyprlandSession(parse_options(parser), compositor_env={"WAYLAND_DEBUG": "server"}) as session:
        test(session)
    print("PASS")
