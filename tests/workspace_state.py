#!/usr/bin/env python3

import argparse
import json
import tempfile
from pathlib import Path

from hyprland_session import HyprlandSession, add_session_options, parse_options


SHELF = "lua:hyprshelf"


class StateSession(HyprlandSession):
    def __init__(self, options, home):
        super().__init__(options)
        self.home = home

    def spawn(self, label, *args, cwd=None):
        if label == "hyprland":
            self.env.pop("XDG_STATE_HOME")
            self.env["HOME"] = str(self.home)
            with (self.runtime / "hyprland.lua").open("a") as config:
                for workspace in ("1", "4", "name:gaming"):
                    config.write(f'\nhl.workspace_rule({{workspace="{workspace}",persistent=true}})\n')
        return super().spawn(label, *args, cwd=cwd)

    def load(self):
        if self.options.packaged:
            assert self.ctl("plugin", "load", str(self.options.plugin)) == "ok"

    def layout(self, name):
        return next((ws["tiledLayout"] for ws in self.query("workspaces") if ws["name"] == name), None)

    def expect_layout(self, name, layout=SHELF):
        self.wait_for(f"{name} layout {layout}", lambda: self.layout(name) == layout)

    def switch(self, workspace):
        self.evaluate(f'hl.dispatch(hl.dsp.focus({{workspace="{workspace}"}}))')

    def special(self):
        self.evaluate('hl.dispatch(hl.dsp.workspace.toggle_special("scratch"))')

    def view(self):
        monitors = [
            (monitor["name"], monitor["activeWorkspace"], monitor["specialWorkspace"])
            for monitor in self.query("monitors")
        ]
        return self.focus(), self.query("cursorpos"), monitors

    def show(self, address):
        return self.ctl("repl", f"return {self.shelf}.show({json.dumps(address)})")


def test_hidden(session):
    session.switch("4")
    for title in ("First", "Second"):
        session.open_terminal(title)
    session.clear_maximized_windows()
    session.wait_for("one card on workspace 4", lambda: len(session.card_titles()) == 1)
    card, = session.card_titles()
    stage = ({"First", "Second"} - {card}).pop()
    session.switch("1")
    session.open_terminal("Anchor")
    session.clear_maximized_windows()
    before = session.positions()

    current_view = session.view()
    address = session.clients()[card]["address"]
    assert session.show(f"address:{address}") == "true"
    session.wait_for("hidden stage switched", lambda: session.card_titles() == {stage})
    assert session.positions()[card] != before[card]
    assert session.show(address) == "false"
    assert session.show(session.clients()[stage]["address"]) == "true"
    session.wait_for("raw address promoted the old stage", lambda: session.card_titles() == {card})
    assert session.show("invalid") == "false"
    assert session.show("0x1") == "false"
    assert session.show(session.clients()["Anchor"]["address"]) == "false"
    assert session.view() == current_view


def test_profiles(options, home):
    state = home / ".local/state/hyprshelf"
    state.mkdir(parents=True)
    (state / "enabled-workspaces").write_text("31\n34\n35\n")
    with StateSession(options, home) as session:
        session.load()
        session.expect_layout("1")
        session.expect_layout("4")

        def profile(*args):
            arguments = ", ".join("nil" if arg is None else json.dumps(arg) for arg in args)
            return session.ctl("repl", f"return {session.shelf}.profile({arguments})")

        assert profile() == "default"
        assert profile("A") == "true"
        assert profile("B") == "true"
        session.toggle()
        session.expect_layout("1", "dwindle")
        session.switch("4")
        for title in ("First", "Second"):
            session.open_terminal(title)
        session.clear_maximized_windows()
        session.wait_for("one card", lambda: len(session.card_titles()) == 1)
        session.switch("2")
        session.open_terminal("Anchor")
        session.clear_maximized_windows()

        before = session.view()
        cards = session.card_titles()
        positions = session.positions()
        for name, layout in (("A", SHELF), ("B", "dwindle")):
            assert profile(name) == "true"
            assert session.layout("1") == layout
            assert session.view() == before
            assert session.card_titles() == cards
            assert session.positions() == positions
            assert profile(name) == "true"
            assert profile("../invalid") == "false"
            assert profile(None) == "false"
            assert session.view() == before
            assert session.card_titles() == cards
            assert session.positions() == positions
        card, = session.card_titles()
        assert profile("A") == "true"
        assert session.show(session.clients()[card]["address"]) == "true"
        after = session.view()
        assert after == before, (before, after)
        assert profile("B") == "true"
        assert session.layout("5") is None
        session.switch("5")
        session.expect_layout("5")
        session.toggle()
        session.expect_layout("5", "dwindle")
        assert profile("A") == "true"
        session.expect_layout("5")
        assert profile("B") == "true"
        session.expect_layout("5", "dwindle")
        assert (state / "enabled-workspaces.A").read_text() == "31\n34\n35\n"
        assert (state / "enabled-workspaces.B").read_text() == "34\n"

    with StateSession(options, home) as session:
        session.load()
        session.expect_layout("4")
        session.expect_layout("1", "dwindle")
        getter = f"return {session.shelf}.profile()"
        assert session.ctl("repl", getter) == "B"
        assert session.ctl("reload") == "ok"
        session.expect_layout("4")
        assert session.ctl("repl", getter) == "B"
        if options.packaged:
            assert session.ctl("plugin", "unload", str(options.plugin)) == "ok"
            session.expect_layout("4", "dwindle")
            session.load()
            session.expect_layout("4")
            assert session.ctl("repl", getter) == "B"
        session.switch("5")
        session.expect_layout("5", "dwindle")


def test(options, home):
    state = home / ".local/state/hyprshelf/enabled-workspaces"
    with StateSession(options, home) as session:
        session.load()
        session.switch("4")
        session.toggle()
        session.expect_layout("4")
        session.switch("name:gaming")
        session.toggle()
        session.expect_layout("gaming")
        session.open_terminal("Scratch")
        session.evaluate('hl.dispatch(hl.dsp.window.move({workspace="special:scratch",follow=false}))')
        session.special()
        session.toggle()
        session.expect_layout("special:scratch")
        assert set(state.read_text().splitlines()) == {
            key.encode().hex() for key in ("4", "name:gaming", "special:scratch")
        }

    with StateSession(options, home) as session:
        session.load()
        session.expect_layout("4")
        session.expect_layout("gaming")
        session.expect_layout("1", "dwindle")
        session.open_terminal("Scratch")
        session.evaluate('hl.dispatch(hl.dsp.window.move({workspace="special:scratch",follow=false}))')
        session.expect_layout("special:scratch")
        test_hidden(session)
        assert session.ctl("reload") == "ok"
        session.expect_layout("4")
        session.expect_layout("gaming")
        if options.packaged:
            assert session.ctl("plugin", "unload", str(options.plugin)) == "ok"
            session.expect_layout("4", "dwindle")
            session.load()
            session.expect_layout("4")
        session.switch("name:gaming")
        session.toggle()
        session.expect_layout("gaming", "dwindle")

    with StateSession(options, home) as session:
        session.load()
        session.expect_layout("4")
        session.expect_layout("gaming", "dwindle")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Verify workspace persistence and promotion without focus.")
    add_session_options(parser)
    parser.add_argument("--plugin", type=Path)
    options = parse_options(parser)
    if options.plugin:
        options.plugin = options.plugin.resolve()
    with tempfile.TemporaryDirectory(prefix="hyprshelf-state-") as home:
        test(options, Path(home))
    with tempfile.TemporaryDirectory(prefix="hyprshelf-profiles-") as home:
        test_profiles(options, Path(home))
    print("PASS")
