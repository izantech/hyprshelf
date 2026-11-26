#!/usr/bin/env python3

import argparse
import json
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

from hyprland_session import HyprlandSession, VirtualPointer, add_session_options, parse_options, rectangle
from preview import screenshot


def build_client(directory):
    protocols = Path(subprocess.check_output(
        ["pkg-config", "--variable=pkgdatadir", "wayland-protocols"], text=True,
    ).strip())
    generated_sources = []
    for name in ("xdg-shell", "viewporter"):
        xml = protocols / "stable" / name / f"{name}.xml"
        source = directory / f"{name}.c"
        subprocess.run(["wayland-scanner", "client-header", xml, directory / f"{name}.h"], check=True)
        subprocess.run(["wayland-scanner", "private-code", xml, source], check=True)
        generated_sources.append(source)
    flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "wayland-client"], text=True))
    client = directory / "subsurface"
    subprocess.run([
        *shlex.split(os.environ.get("CC", "cc")), "-O2", "-I", directory, "-o", client,
        Path(__file__).with_suffix(".c"), *generated_sources, *flags,
    ], check=True)
    return client


def verify_preview(session, title):
    parent_color = (32, 224, 32)
    for child_color in ((224, 32, 32), (32, 64, 240)):
        def sample():
            image = screenshot(session, session.clients()[title])
            points = [(0.3, 0.5), (0.55, 0.4), (0.70, 0.6), (0.8, 0.5)]
            actual = [image.getpixel((int(image.width * x), int(image.height * y))) for x, y in points]
            expected = [parent_color, child_color, child_color, parent_color]
            return all(abs(a - b) < 20 for pixel, desired in zip(actual, expected) for a, b in zip(pixel, desired))

        session.wait_for(f"subsurface color {child_color} in the scaled viewport", sample)


def test(session, pointer, client, plugin):
    session.open_terminal("A")
    assert session.ctl("plugin", "load", str(plugin)) == "ok"
    show_dialog = session.runtime / "show-dialog"
    session.spawn("subsurface", client, show_dialog)
    title = "Subsurface test"
    session.wait_for("subsurface client", lambda: session.clients().get(title))
    session.clear_maximized_windows()
    session.toggle()
    _, focus, stage = session.snapshot("Subsurface on stage")
    assert focus == title, focus

    client_log = session.runtime / "subsurface.log"
    stage_size = " ".join(str(value) for value in stage[title][2:])
    session.wait_for("full stage configure", lambda: client_log.read_text().splitlines()[-1] == stage_size)
    pointer.move_inside(session.clients()["A"])
    pointer.button(272, True)
    pointer.button(272, False)
    session.wait_for("client shelved", lambda: rectangle(session.clients()[title]) != stage[title])
    _, focus, card = session.snapshot("Subsurface in card")
    assert focus == "A" and card[title][0] < card["A"][0], card
    verify_preview(session, title)
    assert client_log.read_text().splitlines()[-1] == stage_size
    print(f"Subsurface placement, viewport cropping and live damage preserve {stage_size}", flush=True)

    show_dialog.touch()
    dialog_title = "Transient test"
    dialog = session.wait_for("transient dialog", lambda: session.clients().get(dialog_title))
    assert dialog["floating"], dialog
    address = json.dumps("address:" + dialog["address"])
    session.evaluate(f"hl.dispatch(hl.dsp.focus({{window = {address}}}))")
    session.wait_for("parent promoted", lambda: rectangle(session.clients()[title]) == stage[title])
    _, focus, _ = session.snapshot("Transient focus promotes its parent")
    assert focus == dialog_title, focus


if __name__ == "__main__":
    parser = argparse.ArgumentParser(
        description="Verify native wl_subsurface scaling, viewport cropping, damage and transient activation.",
        epilog="Requires wayland-scanner, wayland-protocols, a C compiler, Wayland client headers, grim and Pillow.",
    )
    add_session_options(parser)
    parser.add_argument("--plugin", required=True, type=Path, help="Path to the built native HyprShelf plugin")
    options = parse_options(parser)
    plugin = options.plugin.resolve()
    if not plugin.is_file():
        parser.error(f"Plugin does not exist: {plugin}")
    with tempfile.TemporaryDirectory(prefix="hyprshelf-client-") as directory:
        client = build_client(Path(directory))
        with HyprlandSession(options) as session, VirtualPointer(session) as pointer:
            test(session, pointer, client, plugin)
    print("PASS")
