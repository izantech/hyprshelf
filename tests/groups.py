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


def join_card(session, title):
    session.move_inside(session.clients()[title])
    with hold_modifier(session, "ctrl", "Control_L"):
        session.click()


def test(session):
    session.evaluate('hl.bind("CTRL + mouse:272", package.loaded.hyprshelf.join, {non_consuming=true})')
    session.evaluate('hl.on("input.keyboard.key", function(_, _, state) if state == 1 then test_modifier_seen = true end end)')

    for title in ("A", "B", "C"):
        session.open_terminal(title)
    session.clear_maximized_windows()
    session.move_inside(session.clients()["A"])
    session.click()
    session.toggle()
    enabled = wait_roles(session, "Shelf enabled", {"B", "C"}, "A")
    axis = int(enabled["A"][3] > enabled["A"][2])

    join_card(session, "B")
    joined = wait_roles(session, "Ctrl+click joined B to A", {"C"}, "B")
    assert_adjacent(joined["A"], joined["B"], axis, tolerance=2)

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
    wait_roles(session, "Group shelved for splitting", {"A", "B"}, "C")
    session.move_inside(session.clients()["B"])
    session.evaluate("package.loaded.hyprshelf.split()")
    split = session.wait_for("two singleton card slots", lambda: split_geometry(session))
    assert split["A"][1] < split["B"][1], split
    session.snapshot("Group split in place")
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


def split_geometry(session):
    windows = session.positions()
    if abs(windows["A"][0] - windows["B"][0]) <= 2 and windows["A"][1] != windows["B"][1]:
        return windows


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Verify tiled groups and pointer gestures in nested Hyprland.")
    add_session_options(parser)
    with HyprlandSession(parse_options(parser)) as session:
        test(session)
    print("PASS")
