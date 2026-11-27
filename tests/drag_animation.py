#!/usr/bin/env python3

import argparse
from pathlib import Path
import re
import time

from PIL import ImageChops

from hyprland_session import HyprlandSession, VirtualPointer, add_session_options, center, hold_modifier, parse_options
from visual import added_blue, area, open_marked_terminal, present_frames, render_samples, screencopy


def capture(session):
    image, trace = screencopy(session, trace=True)
    match = re.search(
        rb"(?:zwlr_screencopy_frame_v1[#@]\d+\.ready|ext_image_copy_capture_frame_v1[#@]\d+\.presentation_time)"
        rb"\((\d+), (\d+), (\d+)\)",
        trace,
    )
    assert match, "Screencopy did not provide a frame timestamp"
    hi, lo, ns = map(int, match.groups())
    return ((hi << 32 | lo) * 1_000_000_000 + ns, image)


def marker_box(image, required=True):
    r, g, b = image.split()
    mask = ImageChops.multiply(r.point([0] * 211 + [255] * 45), g.point([0] * 171 + [255] * 85))
    mask = ImageChops.multiply(mask, b.point([255] * 100 + [0] * 156))
    bounds = mask.getbbox()
    if required:
        assert bounds, "Stage terminal marker disappeared from the projected image"
    return bounds


def marker_width(image):
    left, _, right, _ = marker_box(image)
    return right - left


def marker_left(image):
    return marker_box(image)[0]


def timeline(session, zone, change, repeat=None, measure=marker_width):
    started = time.monotonic_ns()
    change()
    samples = []
    while time.monotonic_ns() - started < 450_000_000:
        if repeat:
            repeat(len(samples))
        timestamp, image = capture(session)
        if timestamp >= started:
            samples.append(((timestamp - started) / 1_000_000, measure(area(session, image, zone)), image))
    assert len(samples) >= 4, f"Only received {len(samples)} rendered frames during the transition"
    return samples


def check_transition(label, samples, start, final, animated, direction, quantity="widths"):
    widths = [width for _, width, _ in samples]
    assert abs(widths[-1] - final) <= 2, (label, start, final, widths)
    lower, upper = sorted((start, final))
    intermediate = [width for width in widths if lower + 3 < width < upper - 3]
    if animated:
        assert len(set(intermediate)) >= 2, (label, widths)
        assert all(direction * (right - left) >= -2 for left, right in zip(widths, widths[1:])), (label, widths)
    else:
        assert not intermediate, (label, widths)
        assert abs(widths[0] - final) <= 2, (label, widths)
    first_final = next(t for t, width, _ in samples if abs(width - final) <= 2)
    if animated:
        assert 180 < first_final < 430, (label, first_final)
    print(
        f"{label}: marker {start}→{widths[-1]} px, first final frame {first_final:.1f} ms,"
        f" {len(set(intermediate))} distinct intermediate {quantity}",
        flush=True,
    )
    return samples[len(samples) // 3][2]


def set_animations(session, enabled):
    if not enabled:
        session.evaluate("hl.config({animations={enabled=false}})")
        return
    session.evaluate("""
hl.config({animations={enabled=true}})
hl.curve("test-drag-linear", {type="bezier",points={{0,0},{1,1}}})
hl.animation({leaf="windowsMove",enabled=true,speed=3,bezier="test-drag-linear"})
hl.animation({leaf="fadeIn",enabled=true,speed=2,bezier="test-drag-linear"})
hl.animation({leaf="fadeOut",enabled=true,speed=2,bezier="test-drag-linear"})
""")


def check_cleanup(session, initial, stage=None):
    if stage:
        initial = area(session, initial, stage)
    deadline = time.monotonic() + 0.15
    while time.monotonic() < deadline:
        _, image = capture(session)
        if stage:
            image = area(session, image, stage)
        if added_blue(initial, image) < 50:
            return
    raise AssertionError("Drag colors remained on screen after release")


def verify_held_preview(session, pointer, animated, final_width=None):
    set_animations(session, animated)
    before = session.positions()
    source = center(before["B"])
    stage_x, stage_y, stage_width, stage_height = before["A"]
    target = stage_x + stage_width * 3 // 4, stage_y + stage_height // 2
    zone = stage_x - 5, stage_y, stage_width, stage_height
    pointer.move(*source)
    _, initial = capture(session)
    start_width = marker_width(area(session, initial, zone))
    pointer.button(272, True)
    shrinking = timeline(
        session,
        zone,
        lambda: pointer.move(*target),
        repeat=lambda index: pointer.move(target[0] + index % 2 * 4, target[1]),
    )
    assert session.positions() == before
    held_width = shrinking[-1][1]
    assert 0.35 < held_width / start_width < 0.7, (held_width, start_width)
    if final_width is None:
        final_width = held_width
    shrink_mid = check_transition("Held shrink", shrinking, start_width, final_width, animated, -1)

    growing = timeline(session, zone, lambda: pointer.move(*source))
    assert session.positions() == before
    grow_mid = check_transition("Held return", growing, held_width, start_width, animated, 1)
    pointer.button(272, False)
    assert session.positions() == before
    check_cleanup(session, initial)
    if session.options.frames:
        directory = session.options.frames / ("animated" if animated else "disabled")
        present_frames(
            directory, session.options.scale, drag_start=initial, shrink_intermediate=shrink_mid,
            shrink_final=shrinking[-1][2], grow_intermediate=grow_mid, grow_final=growing[-1][2],
        )
    return held_width



def verify_short_return(session, pointer):
    set_animations(session, True)
    before = session.positions()
    x, y, width, height = before["A"]
    source = center(before["B"])
    target = x + width * 3 // 4, y + height // 2
    path = session.runtime / "short-return.csv"
    pointer.move(*source)
    _, initial = capture(session)
    pointer.button(272, True)
    pointer.move(*target)
    time.sleep(0.42)
    session.evaluate('hl.plugin.dragprobe.begin("A")')
    pointer.move(*source)
    released = time.monotonic_ns()
    pointer.button(272, False)
    assert session.positions() == before, "Returning to the starting slot changed the committed geometry"
    check_cleanup(session, initial)
    time.sleep(0.35)
    data = [(timestamp, box[2]) for timestamp, box in render_samples(session, path)]
    intermediate = [(t, w) for t, w in data if t >= released and w < width - 3]
    assert intermediate and intermediate[0][1] < width * 0.7, (width, data)
    assert len({round(value) for _, value in intermediate}) >= 2, intermediate
    final = next(t for t, w in data if t > intermediate[-1][0] and abs(w - width) <= 2)
    print(
        f"Short return: original geometry remained committed, {len(intermediate)} intermediate rendered widths,"
        f" restored after {(final - released) / 1_000_000:.1f} ms",
        flush=True,
    )

def verify_short_release(session, pointer):
    set_animations(session, True)
    before = session.positions()
    x, y, width, height = before["A"]
    path = session.runtime / "short-release.csv"
    pointer.move(*center(before["B"]))
    _, initial = capture(session)
    session.evaluate('hl.plugin.dragprobe.begin("A")')
    pointer.button(272, True)
    pointer.move(x + width * 3 // 4, y + height // 2)
    released = time.monotonic_ns()
    pointer.button(272, False)
    final = session.wait_for("B joined after short drag", lambda: joined(session, before))
    check_cleanup(session, initial, before["A"])
    time.sleep(0.45)
    data = [(timestamp, box[2]) for timestamp, box in render_samples(session, path)]
    after_release = [(timestamp, current) for timestamp, current in data if timestamp >= released]
    intermediate = [(timestamp, current) for timestamp, current in after_release if final + 3 < current < width - 3]
    assert len(intermediate) >= 2, (width, final, after_release)
    first_final = next(timestamp for timestamp, current in after_release if abs(current - final) <= 2)
    assert after_release[-1][1] <= final + 2
    print(
        f"Short release: committed {final} px stage pane, {len(intermediate)} intermediate rendered widths,"
        f" first final frame {(first_final - released) / 1_000_000:.1f} ms after release",
        flush=True,
    )



def verify_stage_to_strip(session, pointer):
    before = session.positions()
    source = center(before["B"])
    x, y, width, height = before["A"]
    target = center(before["C"])[0], y + height - 20
    zone = x - 5, y, width + before["B"][2] + 35, height
    pointer.move(*source)
    _, initial = capture(session)
    start_x = marker_left(area(session, initial, zone))
    with hold_modifier(session, "logo", "Super_L"):
        pointer.button(272, True)
        moving = timeline(session, zone, lambda: pointer.move(*target), measure=marker_left)
        assert session.positions() == before
        final_x = moving[-1][1]
        assert final_x > start_x + 10, (start_x, final_x)
        mid = check_transition("Held strip drop projection", moving, start_x, final_x, True, 1, "positions")
        pointer.button(272, False)
        check_cleanup(session, initial, before["A"])
    session.wait_for("B shelved and stage expanded", lambda: session.positions()["A"][2] > width * 1.6)
    if session.options.frames:
        present_frames(
            session.options.frames / "animated",
            session.options.scale,
            strip_before=initial,
            strip_intermediate=mid,
            strip_final=moving[-1][2],
        )


def verify_settled_release(session, pointer):
    before = session.positions()
    x, y, width, height = before["A"]
    path = session.runtime / "settled-release.csv"
    source = center(before["B"])
    target = x + width * 3 // 4, y + height // 2
    pointer.move(*source)
    _, initial = capture(session)
    pointer.button(272, True)
    pointer.move(*target)
    time.sleep(0.45)
    session.evaluate('hl.plugin.dragprobe.begin("A")')
    released = time.monotonic_ns()
    pointer.button(272, False)
    final = session.wait_for("B joined from settled preview", lambda: joined(session, before))
    check_cleanup(session, initial, before["A"])
    time.sleep(0.35)
    data = [(timestamp, box[2]) for timestamp, box in render_samples(session, path)]
    changed = [(timestamp, current) for timestamp, current in data if timestamp >= released and current < width - 3]
    assert changed and abs(changed[0][1] - final) <= 2, (final, changed)
    print(f"Settled release: first changed frame already at {final} px after {(changed[0][0] - released) / 1e6:.1f} ms", flush=True)

def joined(session, before):
    windows = session.positions()
    if windows["B"][0] >= before["A"][0] and windows["A"][2] < before["A"][2] * 0.7:
        return windows["A"][2]


def test(session, pointer):
    for plugin in (session.options.probe, session.options.plugin):
        if plugin:
            result = session.ctl("plugin", "load", str(plugin.resolve()))
            assert result == "ok", result
    session.ctl("dismissnotify")
    session.evaluate("hl.config({misc={disable_hyprland_logo=true}})")
    session.evaluate('hl.on("input.keyboard.key", function(_, _, state) if state == 1 then test_modifier_seen = true end end)')
    for title, color in (("B", "#777777"), ("C", "#555555"), ("A", "#999999")):
        open_marked_terminal(session, title, color)
    session.clear_maximized_windows()
    pointer.move_inside(session.clients()["A"])
    pointer.click()
    session.toggle()
    session.snapshot("Shelf ready")
    stage = session.positions()["A"]
    session.wait_for("stage marker", lambda: marker_box(area(session, capture(session)[1], stage), required=False))
    projected_width = verify_held_preview(session, pointer, True)
    verify_held_preview(session, pointer, False, projected_width)
    if session.options.probe:
        verify_short_return(session, pointer)
        verify_short_release(session, pointer)
        verify_stage_to_strip(session, pointer)
        verify_settled_release(session, pointer)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Verify drag preview interpolation in nested Hyprland.")
    add_session_options(parser)
    parser.add_argument("--plugin", type=Path, required=True, help="Path to the native HyprShelf plugin")
    parser.add_argument("--probe", type=Path, help="Path to the render timing plugin for the short-release test")
    parser.add_argument("--frames", type=Path, help="Save timed frames in this directory")
    with HyprlandSession(parse_options(parser)) as session, VirtualPointer(session) as pointer:
        test(session, pointer)
    print("PASS")
