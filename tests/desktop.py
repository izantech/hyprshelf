#!/usr/bin/env python3

import argparse
import json
from pathlib import Path

from hyprland_session import HyprlandSession, VirtualPointer, add_session_options, center, hold_modifier, parse_options, rectangle


def check_monitor_drag(session):
    other = next(m for m in session.query("monitors") if m["name"] == "ShelfTest")
    target = (other["x"] + 640, other["y"] + 400)
    home = center(session.positions()["A"])
    with VirtualPointer(session) as pointer:
        pointer.move_inside(session.clients()["C"])
        pointer.button(272, True)
        pointer.move(*target)
        assert session.clients()["C"]["workspace"]["id"] == 1
        pointer.button(272, False)
        session.wait_for("card moved to dwindle", lambda: session.clients()["C"]["workspace"]["id"]
                         == other["activeWorkspace"]["id"] and "C" not in session.card_titles())
        session.toggle()
        assert session.query("activeworkspace")["tiledLayout"] == "lua:hyprshelf"
        with hold_modifier(session, "logo", "Super_L"):
            pointer.move_inside(session.clients()["C"])
            pointer.button(272, True)
            pointer.move(*home)
            pointer.button(272, False)
        session.wait_for("stage moved back to Shelf", lambda: session.clients()["C"]["workspace"]["id"] == 1
                         and "A" in session.card_titles() and "C" not in session.card_titles())


def test(session, overview, previews):
    def dispatch(expression):
        session.evaluate("hl.dispatch(hl.dsp." + expression + ")")

    if overview:
        assert session.ctl("plugin", "load", str(overview.resolve())) == "ok"
    if previews:
        assert session.ctl("plugin", "load", str(previews.resolve())) == "ok"
    if overview:
        session.evaluate('hl.bind("F3",function() hl.plugin.hyprexpo.expo("toggle") end,{release=true})')
    elif previews:
        session.evaluate('hl.bind("F3",function() hl.plugin.hyprshelf.overview() end)')
        session.evaluate('hl.bind("9", function() desktop_key_seen = true end)')

    session.evaluate('hl.workspace_rule({workspace="1",layout="master"})')
    for title in ("A", "B", "C"):
        session.open_terminal(title)
    session.clear_maximized_windows()
    session.move_inside(session.clients()["A"])
    session.click()
    assert session.query("activeworkspace")["tiledLayout"] == "master"
    session.toggle()
    initial = session.positions()
    assert {"B", "C"} <= session.card_titles()

    dispatch('window.fullscreen({mode="fullscreen",action="set"})')
    assert session.clients()["A"]["fullscreen"] and session.positions()["A"][2] > initial["A"][2]
    dispatch('window.fullscreen({mode="fullscreen",action="unset"})')
    assert session.positions() == initial

    def window_selector(title):
        return json.dumps("address:" + session.clients()[title]["address"])

    dispatch(f'window.move({{window={window_selector("B")},workspace="name:other",follow=false}})')
    assert "B" not in session.card_titles()
    dispatch('focus({workspace="name:other"})')
    session.open_terminal("D")
    session.toggle()
    assert session.query("activeworkspace")["tiledLayout"] == "lua:hyprshelf"
    cards = session.card_titles()
    assert "B" in cards and "D" not in cards
    dispatch('focus({workspace=1})')
    assert {"B", "C"} <= session.card_titles()

    session.open_terminal("F")
    dispatch('window.float({action="set"})')
    dispatch('window.pin()')
    floating = rectangle(session.clients()["F"])
    assert session.clients()["F"]["pinned"] and "F" not in session.card_titles()
    dispatch(f'focus({{window={window_selector("A")}}})')
    if overview or previews:
        session.snapshot("Before overview")
        for opened in (True, False):
            session.run(session.options.wtype, "-k", "F3")
            if not overview:
                session.run(session.options.wtype, "-k", "9")
                key_seen = session.ctl("repl", "return desktop_key_seen == true") == "true"
                assert key_seen == (not opened)
        session.snapshot("After overview")
        assert session.query("activeworkspace")["tiledLayout"] == "lua:hyprshelf" and "C" in session.card_titles()

    monitor = session.query("monitors")[0]["name"]
    session.evaluate('hl.monitor({output="ShelfTest",mode="1280x800",position="auto-right",scale=1})')
    assert session.ctl("output", "create", "headless", "ShelfTest") == "ok"
    session.wait_for("second monitor", lambda: len(session.query("monitors")) == 2)
    if previews:
        check_monitor_drag(session)
        dispatch(f'focus({{window={window_selector("A")}}})')
        session.wait_for("A restored on stage", lambda: "C" in session.card_titles())
    dispatch('workspace.move({workspace=1,monitor="ShelfTest"})')
    session.wait_for("workspace migration", lambda: session.clients()["C"]["monitor"] != session.clients()["B"]["monitor"]
                     and session.clients()["C"]["at"][0] >= session.monitor["width"] / session.monitor["scale"])
    assert "C" in session.card_titles()
    assert session.ctl("output", "remove", "ShelfTest") == "ok"
    session.wait_for("monitor disconnect", lambda: len(session.query("monitors")) == 1)
    dispatch('focus({workspace=1})')
    assert session.query("activeworkspace")["monitor"] == monitor
    assert "C" in session.card_titles()
    session.toggle()
    assert session.query("activeworkspace")["tiledLayout"] == "master"
    cards = session.card_titles()
    assert "C" not in cards and "B" in cards
    dispatch('focus({workspace="name:other"})')
    session.toggle()
    assert session.query("activeworkspace")["tiledLayout"] == "dwindle"
    assert "B" not in session.card_titles()
    assert session.clients()["F"]["floating"] and rectangle(session.clients()["F"])[2:] == floating[2:]
    assert not session.ctl("configerrors")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Check workspace and monitor integration.")
    add_session_options(parser)
    parser.add_argument("--overview", type=Path, help="Path to a matching hyprexpo plugin")
    parser.add_argument("--plugin", type=Path, help="Path to the optional native HyprShelf plugin")
    options = parse_options(parser)
    with HyprlandSession(options) as session:
        test(session, options.overview, options.plugin)
    print("PASS")
