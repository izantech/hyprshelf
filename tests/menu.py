#!/usr/bin/env python3

import argparse
import json
from io import BytesIO
from pathlib import Path
import shlex
import subprocess
import tempfile

from PIL import Image, ImageChops

from hyprland_session import HyprlandSession, VirtualPointer, add_session_options, center, parse_options, rectangle, stop
from visual import frame, present_frames


EDGES = ("left", "right", "top", "bottom")


class MenuSession(HyprlandSession):
    def __init__(self, options, state):
        super().__init__(options)
        self.state = state

    def spawn(self, label, *args, cwd=None):
        if label == "hyprland":
            self.env["XDG_STATE_HOME"] = str(self.state)
        return super().spawn(label, *args, cwd=cwd)


def keys(session, *names):
    session.run(session.options.wtype, *(part for name in names for part in ("-k", name)))


def activate(session, index, selected=-1):
    keys(session, *(["Down"] * (index - selected)), "Return")


def right_click(pointer, position):
    pointer.move(*position)
    pointer.button(273, True)
    pointer.button(273, False)


def work_area(session):
    values = session.ctl(
        "repl", '(function() local b = hl.plugin.hyprshelf.work_area(); return table.concat({b.x,b.y,b.w,b.h}, ",") end)()',
    )
    return tuple(float(value) for value in values.split(","))


def bottom_label(session, title):
    _, y, _, h = work_area(session)
    return center(rectangle(session.clients()[title]))[0], round(y + h - 16)


def dispatch(session, action):
    session.evaluate(f"hl.dispatch(hl.dsp.{action})")


def workspace(session, selector):
    dispatch(session, f"focus({{workspace={json.dumps(selector)}}})")


def focus(session, title):
    selector = json.dumps("address:" + session.clients()[title]["address"])
    dispatch(session, f"focus({{window={selector}}})")
    session.wait_for(f"{title} focused", lambda: session.focus() == title)


def roles(session, *cards):
    workspace_address = session.query("activeworkspace")["address"]

    def active_cards():
        return {
            title for title, client in session.clients().items()
            if client["workspace"]["address"] == workspace_address and "hyprshelf-card" in client["tags"]
        }

    session.wait_for(f"cards {cards}", lambda: active_cards() == set(cards))


def open_shelf(session, stage, *cards, restored=False, app_id="hyprshelf-test"):
    for title, color in zip((stage, *cards), ("#18283f", "#26382a", "#432e34")):
        session.open_terminal(title, app_id=app_id, options=("-o", "cursor_blink_interval=0", "-o", f"background={color}"))
    session.clear_maximized_windows()
    focus(session, stage)
    if not restored:
        session.toggle()
    roles(session, *cards)


def edge_matches(session, edge, stage, card):
    positions = session.positions()
    if stage not in positions or card not in positions:
        return False
    stage_rect, card_rect = positions[stage], positions[card]
    axis = int(edge in ("top", "bottom"))
    first, second = ((card_rect, stage_rect) if edge in ("left", "top") else (stage_rect, card_rect))
    return first[axis] + first[axis + 2] <= second[axis]


def wait_edge(session, edge, stage, card):
    session.wait_for(f"{edge} shelf", lambda: edge_matches(session, edge, stage, card))


def root_menu_position(session, position, rows):
    monitor = session.query("monitors")[0]
    def beside(anchor, origin, size, extent):
        limit = origin + size - extent - 6
        return max(origin + 6, min(limit, anchor + 8 if anchor + 8 <= limit else anchor - extent - 8))
    width, height = (monitor[key] / monitor["scale"] for key in ("width", "height"))
    return beside(position[0], monitor["x"], width, 218), beside(position[1], monitor["y"], height, 12 + rows * 34)


def change_edge(session, pointer, edge, stage, card):
    position = center(rectangle(session.clients()[card]))
    right_click(pointer, position)
    if edge in ("right", "top"):
        monitor = session.query("monitors")[0]
        left, top = root_menu_position(session, position, 4)
        pointer.move(round(left + 110), round(top + 6 + 2.5 * 34))
        right = left + 218
        fits = right + 206 <= monitor["x"] + monitor["width"] / monitor["scale"]
        x = right + 35 if fits else left - 35
        y = min(top + 68, monitor["y"] + monitor["height"] / monitor["scale"] - 188)
        pointer.move(round(x), round(y + 6 + (EDGES.index(edge) + 0.5) * 34))
        capture(session, **{"submenu_right" if fits else "submenu_left": frame(session)})
        pointer.click()
    else:
        activate(session, 2)
        activate(session, EDGES.index(edge), selected=0)
    wait_edge(session, edge, stage, card)


def capture(session, **images):
    present_frames(session.options.frames, session.options.scale, **images)


def load(session):
    assert session.ctl("plugin", "load", str(session.options.plugin.resolve())) == "ok"


def popup_row(session, pointer, position, row, row_count):
    right_click(pointer, position)
    current = frame(session)
    monitor = session.query("monitors")[0]
    left, top = root_menu_position(session, position, row_count)
    y = round(top + 6 + (row + 0.5) * 34)
    x = round(left + 120)
    pointer.move(x, y)

    def with_cursor():
        raw = subprocess.check_output(["grim", "-c", "-o", monitor["name"], "-t", "ppm", "-"], env=session.env)
        return Image.open(BytesIO(raw)).convert("RGB")

    hovered = with_cursor()
    pointer.move(x + 48, y)
    scale = monitor["scale"]
    offset_x, offset_y = monitor["x"], monitor["y"]
    crop = tuple(round(value * scale) for value in (x - offset_x - 2, y - offset_y - 2,
                                                     x - offset_x + 28, y - offset_y + 22))
    session.wait_for("cursor visible above selected menu row",
                     lambda: ImageChops.difference(hovered.crop(crop), with_cursor().crop(crop)).getbbox())
    capture(session, hovered_menu=hovered)
    pointer.click()
    return current


def test(session):
    load(session)
    session.evaluate("hl.config({cursor={no_hardware_cursors=1}})")
    open_shelf(session, "A", "B", "C")
    for edge in ("right", "top", "left", "bottom"):
        with VirtualPointer(session) as pointer:
            change_edge(session, pointer, edge, "A", "B")
            pointer.move_inside(session.clients()["A"])
            capture(session, **{edge: frame(session)})

    with VirtualPointer(session) as pointer:
        right_click(pointer, bottom_label(session, "B"))
        capture(session, singleton_menu=frame(session))
        assert session.focus() == "A"
        activate(session, 0)
        roles(session, "A", "C")
        assert session.focus() == "B"

        pointer_menu = popup_row(session, pointer, bottom_label(session, "A"), 1, 4)
        capture(session, pointer_menu=pointer_menu)
        roles(session, "C")
        pointer.move(*bottom_label(session, "C"))
        pointer.click()
        roles(session, "A", "B")

        right_click(pointer, center(rectangle(session.clients()["A"])))
        capture(session, grouped_menu=frame(session))
        activate(session, 4)
        capture(session, close_group_menu=frame(session))
        keys(session, "Escape")
        roles(session, "A", "B")
        right_click(pointer, center(rectangle(session.clients()["A"])))
        activate(session, 2)
        _, _, width, height = work_area(session)
        slot_width = min(width / 2, min(height / 5, 240) * 4 / 3)
        positions = session.wait_for("split card slots", lambda: separated(session, slot_width))
        assert positions["B"][0] < positions["A"][0], positions
        right_click(pointer, center(positions["A"]))
        keys(session, "Escape")
        roles(session, "A", "B")
        assert session.focus() == "C"

        right_click(pointer, center(positions["A"]))
        pointer.move_inside(session.clients()["B"])
        pointer.click()
        roles(session, "A", "B")
        pointer.click()
        roles(session, "A", "C")
        pointer.move_inside(session.clients()["C"])
        pointer.click()
        roles(session, "A", "B")

        x, y, _, h = work_area(session)
        bottom_corner = round(x + 2), round(y + h - 3)
        right_click(pointer, bottom_corner)
        capture(session, empty_menu=frame(session))
        activate(session, 0)
        activate(session, EDGES.index("top"), selected=0)
        wait_edge(session, "top", "C", "A")
        right_click(pointer, (round(x + 2), round(y + 3)))
        activate(session, 0)
        activate(session, EDGES.index("bottom"), selected=0)
        wait_edge(session, "bottom", "C", "A")

    workspace(session, "name:menu-test")
    open_shelf(session, "D", "E")
    with VirtualPointer(session) as pointer:
        change_edge(session, pointer, "right", "D", "E")
    workspace(session, 1)
    wait_edge(session, "bottom", "C", "A")
    disappearing_target(session)
    workspace(session, "name:menu-test")
    wait_edge(session, "right", "D", "E")


def separated(session, slot_width):
    positions = session.positions()
    a, b = center(positions["A"]), center(positions["B"])
    if abs(a[0] - b[0]) >= slot_width - 4:
        return positions


def disappearing_target(session):
    departing = session.open_terminal("Departing", options=("-o", "cursor_blink_interval=0"))
    roles(session, "A", "B", "C")
    with VirtualPointer(session) as pointer:
        pointer.move_inside(session.clients()["C"])
        pointer.click()
        roles(session, "A", "B", "Departing")
        right_click(pointer, center(rectangle(session.clients()["Departing"])))
        stop(departing)
        session.wait_for("menu target to disappear", lambda: "Departing" not in session.clients())
        keys(session, "Down", "Return")
        assert session.focus() == "C"
        marker = session.runtime / "keyboard-C.txt"
        session.wait_for("Return delivered to stage after menu target closed", marker.exists)


def open_resize_shelf(session, restored=False):
    session.evaluate('hl.window_rule({name="resize-test", match={class="hyprshelf-resize-test"}, suppress_event="maximize"})')
    workspace(session, 7)
    open_shelf(session, "Resize", restored=restored, app_id="hyprshelf-resize-test")


def resize_test(session):
    open_resize_shelf(session)
    x, y, w, h = work_area(session)
    with VirtualPointer(session) as pointer:
        for edge in EDGES:
            session.evaluate(f'assert(hl.plugin.hyprshelf.position("{edge}"))')
            session.evaluate("assert(hl.plugin.hyprshelf.strip_size(150))")
            extent = w if edge in ("left", "right") else h
            axis = 2 if edge in ("left", "right") else 3
            before = session.positions()["Resize"][axis]
            resized = min(196, extent * 0.45)
            if edge == "left":
                start, end = (x + 150, y + h / 2), (x + resized, y + h / 2)
            elif edge == "right":
                start, end = (x + w - 150, y + h / 2), (x + w - resized, y + h / 2)
            elif edge == "top":
                start, end = (x + w / 2, y + 150), (x + w / 2, y + resized)
            else:
                start, end = (x + w / 2, y + h - 150), (x + w / 2, y + h - resized)
            pointer.move(*map(round, start))
            pointer.button(272, True)
            pointer.move(*map(round, end))
            expected = before - (resized - 150)
            session.wait_for(f"{edge} strip to resize while held",
                             lambda: abs(session.positions()["Resize"][axis] - expected) <= 3)
            pointer.button(272, False)
            path = Path(session.state) / "hyprshelf" / "37.size"
            assert abs(float(path.read_text()) - resized) <= 3

        before_cancel = session.positions()["Resize"]
        pointer.move(*map(round, end))
        pointer.button(272, True)
        pointer.move(*map(round, start))
        session.wait_for("strip to resize before cancellation",
                         lambda: session.positions()["Resize"] != before_cancel)
        keys(session, "Escape")
        pointer.button(272, False)
        session.wait_for("Escape to restore the strip size",
                         lambda: session.positions()["Resize"] == before_cancel)

        right_click(pointer, (round(x + w / 2), round(y + h - 4)))
        activate(session, 0)
        activate(session, 4, selected=0)
        session.wait_for("strip to collapse with one window",
                         lambda: session.positions()["Resize"][3] >= h - 12)
        second = session.open_terminal("Resize card", app_id="hyprshelf-resize-test")
        roles(session, "Resize")
        session.wait_for("strip to return with a card",
                         lambda: session.positions()["Resize card"][3] < h - 50)
        stop(second)
        roles(session)
        session.wait_for("strip to collapse after closing the last card",
                         lambda: session.positions()["Resize"][3] >= h - 12)

        right_click(pointer, (round(x + w / 2), round(y + h - 4)))
        activate(session, 0)
        activate(session, 4, selected=0)
        session.wait_for("permanent strip to return from the edge menu",
                         lambda: session.positions()["Resize"][3] < h - 50)
        session.evaluate("hl.plugin.hyprshelf.collapse_empty(true)")


def restart_test(session):
    load(session)
    open_shelf(session, "A", "B", restored=True)
    wait_edge(session, "bottom", "A", "B")
    workspace(session, "name:menu-test")
    open_shelf(session, "D", "E", restored=True)
    wait_edge(session, "right", "D", "E")
    open_resize_shelf(session, restored=True)
    _, _, _, h = work_area(session)
    assert session.positions()["Resize"][3] >= h - 12
    session.evaluate("hl.plugin.hyprshelf.collapse_empty(false)")
    session.wait_for("persisted strip size after a compositor restart",
                     lambda: abs(session.positions()["Resize"][3] - (h - min(196, h * 0.45))) < 12)


def empty_workspace_test(session):
    workspace(session, "name:empty-test")
    session.toggle()
    assert session.query("activeworkspace")["tiledLayout"] == "lua:hyprshelf"
    roles(session)
    x, y, w, h = work_area(session)
    with VirtualPointer(session) as pointer:
        right_click(pointer, (round(x + 4), round(y + h / 2)))
        capture(session, no_windows_menu=frame(session))
        activate(session, 0)
        activate(session, EDGES.index("right"), selected=0)

        session.open_terminal("Only")
        session.clear_maximized_windows()
        roles(session)
        session.wait_for("empty strip moved to the right", lambda: session.positions()["Only"][0] < x + 10)
        right_click(pointer, (round(x + w - 4), round(y + h / 2)))
        capture(session, one_window_menu=frame(session))
        activate(session, 0)
        activate(session, EDGES.index("top"), selected=0)
        session.wait_for("empty strip moved to the top", lambda: session.positions()["Only"][1] >= y + min(h / 5, 240))
        roles(session)


def save_dialog_test(session):
    binary = session.runtime / "save-dialog"
    flags = subprocess.check_output(["pkg-config", "--cflags", "--libs", "gtk+-3.0"], text=True)
    subprocess.run(
        ["cc", str(Path(__file__).with_name("save_dialog.c")), "-o", str(binary), *shlex.split(flags)],
        check=True,
    )
    workspace(session, "name:close-test")
    no_confirmation = ("-o", "confirm_os_window_close=0")
    stage = session.open_terminal("Stage", options=no_confirmation)
    member = session.open_terminal("Member", options=no_confirmation)
    save_app = session.spawn("save-dialog", str(binary))
    session.wait_for("unsaved window", lambda: "Unsaved document" in session.clients())
    anchor = session.open_terminal("Anchor")
    session.clear_maximized_windows()
    focus(session, "Stage")
    session.toggle()
    roles(session, "Member", "Unsaved document", "Anchor")
    with VirtualPointer(session) as pointer:
        for title in ("Member", "Unsaved document"):
            right_click(pointer, center(rectangle(session.clients()[title])))
            activate(session, 1)
        roles(session, "Anchor")
        pointer.move_inside(session.clients()["Anchor"])
        pointer.click()
        roles(session, "Stage", "Member", "Unsaved document")

        right_click(pointer, center(rectangle(session.clients()["Member"])))
        activate(session, 4)
        capture(session, close_member_menu=frame(session))
        activate(session, 1, selected=0)
        session.wait_for("selected member to close", lambda: "Member" not in session.clients())
        roles(session, "Stage", "Unsaved document")
        assert member.wait(timeout=5) == 0
        assert "Save changes" not in session.clients()

        right_click(pointer, center(rectangle(session.clients()["Unsaved document"])))
        activate(session, 4)
        activate(session, 2, selected=0)
        session.wait_for("remaining group terminal to close", lambda: "Stage" not in session.clients())
        session.wait_for("client save dialog", lambda: "Save changes" in session.clients())
        session.wait_for("client save dialog focused", lambda: session.focus() == "Save changes")
        dialog_log = session.runtime / "save-dialog.log"
        session.wait_for("client received dialog focus", lambda: "Save dialog focused" in dialog_log.read_text())
        assert "Unsaved document" in session.clients() and save_app.poll() is None
        capture(session, save_dialog=frame(session))
        keys(session, "Escape")
        session.wait_for("client save dialog canceled by keyboard", lambda: "Save changes" not in session.clients())
        assert "Unsaved document" in session.clients() and save_app.poll() is None
        assert stage.wait(timeout=5) == 0
    stop(save_app)
    stop(anchor)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Verify card menus and persisted shelf position in nested Hyprland.")
    add_session_options(parser)
    parser.add_argument("--plugin", type=Path, required=True, help="Path to the native plugin")
    parser.add_argument("--frames", type=Path, help="Directory for screenshots")
    parser.add_argument("--save-dialog", action="store_true", help="Build and run the GTK close confirmation client")
    options = parse_options(parser)
    with tempfile.TemporaryDirectory(prefix="hyprshelf-menu-state-") as state:
        with MenuSession(options, state) as session:
            test(session)
            resize_test(session)
        with MenuSession(options, state) as session:
            restart_test(session)
            empty_workspace_test(session)
            if options.save_dialog:
                save_dialog_test(session)
    print("PASS")
