#!/usr/bin/env python3

import argparse
import json
from pathlib import Path

from hyprland_session import HyprlandSession, VirtualPointer, add_session_options, center, hold_modifier, parse_options, rectangle, stop


def wait_roles(session, description, cards, focused=None):
    try:
        session.wait_for(description, lambda: session.card_titles() == cards and (focused is None or session.focus() == focused))
    except RuntimeError:
        session.snapshot(f"Timed out for {description}")
        raise
    return session.snapshot(description)[2]


def assert_adjacent(first, second, axis, tolerance=0):
    cross = 1 - axis
    assert first[axis] + first[axis + 2] <= second[axis], (first, second)
    assert abs(first[cross] - second[cross]) <= tolerance, (first, second)
    assert abs(first[cross + 2] - second[cross + 2]) <= tolerance, (first, second)


def drag(session, start, end, button=272):
    with VirtualPointer(session) as pointer:
        pointer.move(*start)
        pointer.button(button, True)
        pointer.move(*end)
        pointer.button(button, False)


def join_card(session, title):
    session.move_inside(session.clients()[title])
    with hold_modifier(session, "ctrl", "Control_L"):
        session.click()


def press_toggle_binding(session):
    session.run(session.options.wtype, "-M", "ctrl", "-M", "alt", "-k", "s", "-m", "alt", "-m", "ctrl")


def test(session):
    plugin = session.options.plugin
    if plugin:
        result = session.ctl("plugin", "load", str(plugin.resolve()))
        assert result == "ok", result
    else:
        session.evaluate('hl.bind("CTRL + mouse:272", package.loaded.hyprshelf.join, {non_consuming=true})')
    session.evaluate('hl.on("input.keyboard.key", function(_, _, state) if state == 1 then test_modifier_seen = true end end)')

    for title in ("A", "B", "C"):
        session.open_terminal(title)
    session.clear_maximized_windows()
    session.move_inside(session.clients()["A"])
    session.click()
    if session.options.packaged:
        press_toggle_binding(session)
    else:
        session.toggle()
    enabled = wait_roles(session, "Shelf enabled", {"B", "C"}, "A")
    axis = int(enabled["A"][3] > enabled["A"][2])

    join_card(session, "B")
    joined = wait_roles(session, "Ctrl+click joined B to A", {"C"}, "B")
    assert_adjacent(joined["A"], joined["B"], axis, tolerance=2)

    session.evaluate('hl.bind("SUPER + J", hl.dsp.layout("togglesplit"))')
    for expected_axis in (1 - axis, axis):
        session.run(session.options.wtype, "-M", "logo", "-k", "j", "-m", "logo")
        def reoriented():
            positions = session.positions()
            return positions if positions["B"][expected_axis] > positions["A"][expected_axis] else None
        positions = session.wait_for("Super+J changes the group orientation", reoriented)
        assert_adjacent(positions["A"], positions["B"], expected_axis, tolerance=2)
        assert session.focus() == "B" and session.card_titles() == {"C"}
    assert positions == joined

    session.move_inside(session.clients()["C"])
    session.click()
    shelved = wait_roles(session, "A and B shelved as one card", {"A", "B"}, "C")
    assert_adjacent(shelved["A"], shelved["B"], axis, tolerance=4)
    extent = axis + 2
    assert shelved["A"][extent] + shelved["B"][extent] < joined["A"][extent] + joined["B"][extent]

    session.move_inside(session.clients()["A"])
    session.click()
    restored = wait_roles(session, "A and B restored with A focused", {"C"}, "A")
    assert restored == joined, (restored, joined)

    newcomer = session.open_terminal("D")
    wait_roles(session, "D opened and shelved the group", {"A", "B", "C"}, "D")
    stop(newcomer)
    after_close = wait_roles(session, "D closed and the group returned", {"C"}, "A")
    assert after_close == restored, (after_close, restored)

    session.move_inside(session.clients()["C"])
    session.click()
    grouped_card = wait_roles(session, "Group shelved for splitting", {"A", "B"}, "C")
    session.move_inside(session.clients()["B"])
    session.evaluate(f"{session.shelf}.split()")
    split = session.wait_for("two singleton card slots", lambda: split_geometry(session))
    assert split["A"][1] < split["B"][1], split
    session.snapshot("Group split in place")

    session.evaluate(f"assert({session.shelf}.undo())")
    undone = wait_roles(session, "Undo restored the grouped card", {"A", "B"}, "C")
    assert undone == grouped_card, (undone, grouped_card)
    session.evaluate(f"assert(not {session.shelf}.undo())")
    session.move_inside(session.clients()["B"])
    session.evaluate(f"{session.shelf}.split()")
    session.wait_for("group split again", lambda: session.positions() == split)

    if plugin:
        x, y = center(split["A"])
        drag(session, center(split["B"]), (x, y - 12))
        session.wait_for("B reordered before A", lambda: session.clients()["B"]["at"][1] < session.clients()["A"]["at"][1])
        session.snapshot("B reordered before A")

        drag(session, center(rectangle(session.clients()["A"])), center(split["C"]))
        dropped = wait_roles(session, "A dropped onto the stage with C", {"B"}, "A")
        assert_adjacent(dropped["C"], dropped["A"], axis, tolerance=2)

        x, y, w, h = dropped["C"]
        strip_x = center(dropped["B"])[0]
        start = (x + w - 10, y + h // 2) if axis == 0 else (x + w // 2, y + h - 10)
        end = (strip_x, start[1]) if axis == 0 else (strip_x, start[1] - h // 2)
        with hold_modifier(session, "logo", "Super_L"):
            drag(session, start, end, button=273)
        session.wait_for("shared group boundary resized", lambda: rectangle(session.clients()["C"])[extent] < dropped["C"][extent])
        resized = wait_roles(session, "Resize ending over strip kept the group on stage", {"B"})
        assert_adjacent(resized["C"], resized["A"], axis, tolerance=2)
        assert resized["A"][extent] > dropped["A"][extent]

        session.evaluate(f"assert({session.shelf}.undo())")
        session.wait_for("Undo restored the group proportions", lambda: session.positions() == dropped)
        with hold_modifier(session, "logo", "Super_L"):
            drag(session, center(dropped["A"]), center(dropped["B"]))
        wait_roles(session, "A dragged from stage onto strip", {"A", "B"}, "C")

    if session.options.packaged:
        session.move_inside(session.clients()["A"])
        session.evaluate(f"{session.shelf}.join()")
    else:
        join_card(session, "A")
    wait_roles(session, "C and A joined", {"B"}, "A")
    session.move_inside(session.clients()["B"])
    session.click()
    before_move = wait_roles(session, "C and A shelved for a workspace move", {"A", "C"}, "B")
    selector = json.dumps(f'address:{session.clients()["A"]["address"]}')
    source = json.dumps(session.query("activeworkspace")["name"])
    session.evaluate(f'hl.dispatch(hl.dsp.window.move({{window={selector},workspace="name:group-test",follow=false}}))')
    after_move = wait_roles(session, "C remained in its card after moving A", {"C"}, "B")
    assert session.clients()["A"]["workspace"]["name"] == "group-test"
    assert after_move["C"][extent] > before_move["C"][extent]
    session.evaluate(f"hl.dispatch(hl.dsp.window.move({{window={selector},workspace={source},follow=false}}))")
    wait_roles(session, "A reentered Shelf as a newcomer", {"B", "C"})

    session.toggle()
    layout, _, windows = session.snapshot("Shelf disabled")
    assert layout == "dwindle" and set(windows) == {"A", "B", "C"}, (layout, windows)
    assert not session.card_titles()

    if session.options.packaged:
        assert session.ctl("reload") == "ok"
        assert not session.ctl("configerrors")
        focused = session.focus()
        press_toggle_binding(session)
        wait_roles(session, "Shelf enabled with hotkey after reload", set(windows) - {focused}, focused)


def split_geometry(session):
    windows = session.positions()
    if abs(windows["A"][0] - windows["B"][0]) <= 2 and windows["A"][1] != windows["B"][1]:
        return windows


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Verify tiled groups and pointer gestures in nested Hyprland.")
    add_session_options(parser)
    parser.add_argument("--plugin", type=Path, help="Load the native plugin and test its drag and resize gestures")
    with HyprlandSession(parse_options(parser)) as session:
        test(session)
    print("PASS")
