#!/usr/bin/env python3

import argparse
from pathlib import Path
import tempfile

from hyprland_session import HyprlandSession, VirtualPointer, add_session_options, center, hold_modifier, parse_options, rectangle
from subsurface import build_client
from visual import added_blue, area, frame, mask_for, present_frames, wait_for_blue


MOVE = "Client decoration drag"
FLOAT = "Floating decoration drag"


def events(log, name):
    return sum(line.startswith(name + " ") for line in log.read_text().splitlines())


def grip(session, title):
    x, y, width, height = rectangle(session.clients()[title])
    return x + width // 4, y + height // 8


def start_move(session, pointer, title, log):
    count = events(log, "move")
    pointer.move(*grip(session, title))
    pointer.button(272, True)
    session.wait_for(f"{title} requested xdg_toplevel.move", lambda: events(log, "move") > count)


def finish_move(session, pointer, log):
    count = events(log, "release")
    pointer.button(272, False)
    session.wait_for("client received the release", lambda: events(log, "release") > count)


def check_stage_move(session, pointer, log):
    original = session.positions()
    start_move(session, pointer, MOVE, log)
    finish_move(session, pointer, log)
    assert session.positions() == original, (original, session.positions())
    print("Client move request without pointer travel left the layout unchanged", flush=True)

    source = grip(session, MOVE)
    target = center(original["B"])
    sample_box = target[0] - 35, target[1] - 35, 70, 70
    pointer.move(*source)
    before = frame(session)

    with hold_modifier(session, "logo", "Super_L"):
        pointer.button(272, True)
        pointer.move(*target)
        reference = wait_for_blue(session, before, sample_box, 101, "Shelf preview on Super drag")
        pointer.move(*source)
        pointer.button(272, False)
    assert session.positions() == original
    before = frame(session)

    start_move(session, pointer, MOVE, log)
    pointer.move(*target)
    held = wait_for_blue(session, before, sample_box, 101, "Shelf preview on client-initiated drag")

    def preview_mask(image):
        return mask_for(area(session, image, sample_box), lambda r, g, b: b - r > 35 and b - g > 12)

    expected, actual = preview_mask(reference), preview_mask(held)
    assert expected.getbbox() and expected.tobytes() == actual.tobytes(), "Client and Super drags rendered different previews"
    assert session.positions() == original, "Shelf geometry changed before release"
    assert not session.clients()[MOVE]["floating"], "Stage window floated during the client drag"
    finish_move(session, pointer, log)
    session.wait_for("client shelved", lambda: "hyprshelf-card" in session.clients()[MOVE]["tags"])
    _, focus, shelved = session.snapshot("Client-initiated move dropped in the strip")
    assert focus == "A" and shelved[MOVE][0] < shelved["A"][0], (focus, shelved)
    assert not session.clients()[MOVE]["floating"]
    after = frame(session)
    assert added_blue(area(session, before, sample_box), area(session, after, sample_box)) < 100
    present_frames(session.options.frames, session.options.scale, before=before, super_drag=reference, held=held, after=after)


def check_floating_move(session, pointer, client):
    before = session.positions()
    session.evaluate('hl.window_rule({match={initial_title="Floating decoration drag"},float=true})')
    session.spawn("floating-move", client, "--move", FLOAT)
    floating = session.wait_for("floating move client", lambda: session.clients().get(FLOAT))
    assert floating["floating"], floating
    log = session.runtime / "floating-move.log"
    origin = rectangle(floating)
    releases = events(log, "release")
    start_move(session, pointer, FLOAT, log)
    x, y = grip(session, FLOAT)
    dx, dy = 90, 52
    pointer.move(x + dx, y + dy)
    session.wait_for("compositor moved the floating window", lambda: session.positions()[FLOAT] != origin)
    pointer.button(272, False)
    session.wait_for("floating client received a release", lambda: events(log, "release") > releases)
    current = session.positions()
    moved = current.pop(FLOAT)
    assert current == before, (before, current)
    assert moved[:2] == (origin[0] + dx, origin[1] + dy) and moved[2:] == origin[2:], (origin, moved)
    assert session.clients()[FLOAT]["floating"] and "hyprshelf-card" not in session.clients()[FLOAT]["tags"]
    print(f"Floating client retained normal move by {dx}×{dy} logical px", flush=True)


def test(session, pointer, client):
    assert session.ctl("plugin", "load", str(session.options.plugin.resolve())) == "ok"
    session.ctl("dismissnotify")
    session.evaluate('hl.config({misc={disable_hyprland_logo=true}})')
    session.evaluate('hl.on("input.keyboard.key", function(_, _, state) if state == 1 then test_modifier_seen = true end end)')
    for title in ("A", "B"):
        session.open_terminal(title)
    session.spawn("stage-move", client, "--move", MOVE)
    session.wait_for("stage move client", lambda: session.clients().get(MOVE))
    session.clear_maximized_windows()
    session.toggle()
    _, focus, _ = session.snapshot("Move client on stage")
    assert focus == MOVE, focus

    pointer.move_inside(session.clients()["A"])
    with hold_modifier(session, "ctrl", "Control_L"):
        pointer.click()
    session.wait_for("A joined the stage", lambda: "hyprshelf-card" not in session.clients()["A"]["tags"])
    check_stage_move(session, pointer, session.runtime / "stage-move.log")
    check_floating_move(session, pointer, client)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Verify client-initiated xdg_toplevel.move in nested Hyprland.")
    add_session_options(parser)
    parser.add_argument("--plugin", required=True, type=Path, help="Path to the built native HyprShelf plugin")
    parser.add_argument("--frames", type=Path, help="Save verification frames in this directory")
    options = parse_options(parser)
    with tempfile.TemporaryDirectory(prefix="hyprshelf-client-") as directory:
        client = build_client(Path(directory))
        with HyprlandSession(options) as session, VirtualPointer(session) as pointer:
            test(session, pointer, client)
    print("PASS")
