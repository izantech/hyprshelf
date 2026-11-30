#!/usr/bin/env python3

import argparse
from pathlib import Path

from hyprland_session import HyprlandSession, add_session_options, parse_options, stop


def bounds(windows):
    return (
        min(x for x, _, _, _ in windows.values()),
        min(y for _, y, _, _ in windows.values()),
        max(x + width for x, _, width, _ in windows.values()),
        max(y + height for _, y, _, height in windows.values()),
    )


def test(session):
    if session.options.plugin:
        result = session.ctl("plugin", "load", str(session.options.plugin.resolve()))
        assert result == "ok", result
    for title in ("A", "B", "C"):
        session.open_terminal(title)
    session.clear_maximized_windows()

    session.move_inside(session.clients()["A"])
    session.click()
    original_layout, focus, baseline = session.snapshot("Before enabling")
    assert original_layout == "dwindle" and focus == "A", (original_layout, focus)
    assert len(set(baseline.values())) == 3, baseline

    session.toggle()
    layout, focus, enabled = session.snapshot("Enabled")
    assert layout == "lua:hyprshelf" and focus == "A", (layout, focus)
    assert enabled["A"][0] > max(enabled[card][0] for card in ("B", "C")), enabled
    assert enabled["B"] != enabled["C"], enabled

    previous_stage = "A"
    expected = dict(enabled)
    for card in ("B", "C"):
        session.move_inside(session.clients()[card])
        _, focus, hovered = session.snapshot(f"Hovering {card}")
        assert focus == previous_stage and hovered == expected, (focus, hovered)
        session.click()
        expected[card], expected[previous_stage] = expected[previous_stage], expected[card]
        _, focus, observed = session.snapshot(f"Clicked {card}")
        assert focus == card and observed == expected, (focus, observed, expected)
        previous_stage = card

    session.run(session.options.wtype, "hyprshelf-focus", "-k", "Return")
    receipt = session.runtime / "keyboard-C.txt"
    session.wait_for("keyboard input delivered to C", receipt.is_file)
    assert receipt.read_text() == "hyprshelf-focus"
    assert not any((session.runtime / f"keyboard-{title}.txt").exists() for title in ("A", "B"))
    print("Keyboard input received by C", flush=True)

    new_window = session.open_terminal("D")
    _, focus, with_new_window = session.snapshot("Opened D")
    assert focus == "D" and with_new_window["D"] == enabled["A"], with_new_window
    assert with_new_window["C"][1] < min(with_new_window[title][1] for title in ("A", "B")), with_new_window
    stop(new_window)
    session.wait_for("D to close", lambda: "D" not in session.clients())
    _, focus, after_close = session.snapshot("Closed D")
    assert focus == "C" and after_close == expected, (focus, after_close, expected)

    invalid_indices = ("", "0", "-1", "1.5", "10", '"1"', "0 / 0", "math.huge")
    for index in invalid_indices:
        assert session.ctl("repl", f"return {session.shelf}.activate({index})") == "false", index
    assert session.focus() == "C" and session.positions() == expected

    ordered = sorted(("A", "B"), key=lambda title: expected[title][1])
    stage = "C"
    for index, card in enumerate(ordered, start=1):
        session.evaluate(f'hl.bind("SUPER + ALT + {index}", function() {session.shelf}.activate({index}) end)')
        session.run(session.options.wtype, "-M", "logo", "-M", "alt", "-k", str(index), "-m", "alt", "-m", "logo")
        session.wait_for(f"shortcut focus on {card}", lambda: session.focus() == card)
        expected[card], expected[stage] = expected[stage], expected[card]
        assert session.positions() == expected, (session.positions(), expected)
        stage = card

    session.evaluate('package.loaded.hyprshelf.position("top")')
    horizontal = session.positions()
    leftmost = min(session.card_titles(), key=lambda title: horizontal[title][0])
    assert session.ctl("repl", f"return {session.shelf}.activate(1)") == "true"
    assert session.focus() == leftmost and session.positions()[leftmost] == horizontal[stage]
    session.evaluate(f"assert({session.shelf}.undo())")
    session.wait_for("indexed swap undone", lambda: session.focus() == stage and session.positions() == horizontal)

    session.toggle()
    assert session.ctl("repl", f"return {session.shelf}.activate(1)") == "false"
    layout, _, restored = session.snapshot("Disabled")
    assert layout == original_layout and restored.keys() == baseline.keys(), (layout, restored)
    assert len(set(restored.values())) == 3 and bounds(restored) == bounds(baseline), (restored, baseline)
    clients = session.clients().values()
    assert all(not client["floating"] and not client["fullscreen"] for client in clients)
    assert all("hyprshelf-card" not in client["tags"] for client in clients)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Run the A-B-C swap acceptance test in nested Hyprland.")
    add_session_options(parser)
    parser.add_argument("--plugin", type=Path, help="Path to the native HyprShelf plugin")
    with HyprlandSession(parse_options(parser)) as session:
        test(session)
    print("PASS")
