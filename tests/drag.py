#!/usr/bin/env python3

import argparse
import math
from pathlib import Path
import statistics
import time

from hyprland_session import HyprlandSession, VirtualPointer, add_session_options, center, hold_modifier, parse_options, stop
from visual import added_blue, area, frame, mask_for, open_marked_terminal, present_frames, render_samples, wait_for_blue


def brightness(image):
    colors = image.convert("L").histogram()
    return sum(level * count for level, count in enumerate(colors)) / (image.width * image.height)


def marker(image, title):
    if title == "A":
        return mask_for(image, lambda r, g, b: r > 210 and g > 170 and b < 100).getbbox()
    return mask_for(image, lambda r, g, b: r > 210 and g < 130 and 115 < b < 230).getbbox()


def scaling(before, after):
    assert before and after, (before, after)
    scale_x = (after[2] - after[0]) / (before[2] - before[0])
    scale_y = (after[3] - after[1]) / (before[3] - before[1])
    assert 0.10 < scale_x < 0.85 and abs(scale_x - scale_y) <= 0.035, (scale_x, scale_y, before, after)
    return scale_x, scale_y


def check_window_corner(session, image, box, rounded):
    x, y, width, height = box
    inset = min(width // 2, height // 2, 55)
    corner = brightness(area(session, image, (x + 1, y + 1, 3, 3)))
    inside = brightness(area(session, image, (x + inset, y + inset, 3, 3)))
    assert (corner < inside * 0.65 if rounded else corner >= inside * 0.75), (box, rounded, corner, inside)


def check_outline_corner(image, rounded, label):
    if label == "ghost":
        outline = mask_for(image, lambda r, g, b: b > 160 and g > 85 and b - r > 28 and b - g > 15)
    else:
        outline = mask_for(image, lambda r, g, b: r > 205 and 60 < g < 180 and b < 80)
    bounds = outline.getbbox()
    assert bounds, f"Missing {label} outline"
    x, y, right, bottom = bounds
    assert right - x > 40 and bottom - y > 40, (label, bounds)
    corner = outline.crop((x, y, x + 4, y + 4))
    lit = corner.histogram()[255]
    assert (lit <= 1 if rounded else lit >= 4), (label, rounded, bounds, lit)


def check_idle_card(session, full_marker):
    windows = session.positions()
    image = frame(session)
    live_marker = marker(area(session, image, windows["B"]), "B")
    scale_x, scale_y = scaling(full_marker, live_marker)
    card_radius = session.options.card_rounding
    if card_radius is None:
        card_radius = session.options.rounding
    check_window_corner(session, image, windows["B"], card_radius > 0)
    check_window_corner(session, image, windows["A"], session.options.rounding > 0)
    print(f"Idle live card marker scale {scale_x:.3f} × {scale_y:.3f}; corners match windows", flush=True)


def check_card_feedback(session, pointer, last_card=False):
    options = session.options
    initial = session.positions()
    start_x, start_y = center(initial["B"])
    stage_x, stage_y, stage_width, stage_height = initial["A"]
    target = stage_x + stage_width * 3 // 4, stage_y + stage_height // 2
    cursor_box = target[0] - 70, target[1] - 70, 140, 140
    destination_box = stage_x + stage_width - 35, stage_y - 5, 40, stage_height + 10
    pointer.move(start_x, start_y)
    before = frame(session)
    pointer.button(272, True)
    pointer.move(start_x + 2, start_y)
    below_threshold = frame(session)
    assert added_blue(before, below_threshold) < 50, "Drag visuals appeared below the movement threshold"
    pointer.move(*target)
    try:
        during = frame(session) if options.baseline else wait_for_blue(session, before, cursor_box, 100)
    except RuntimeError:
        session.snapshot("Missing cursor feedback")
        present_frames(options.frames, options.scale, failed_before=before, failed_during=frame(session))
        raise
    if options.baseline:
        assert added_blue(area(session, before, cursor_box), area(session, during, cursor_box)) < 50
    if not options.baseline:
        during = wait_for_blue(session, before, destination_box, 50)
        marker_box = session.monitor["x"], stage_y, stage_x + stage_width // 2, stage_height
        original_marker = marker(area(session, before, marker_box), "A")
        projected_marker = marker(area(session, during, marker_box), "A")
        scale_x, scale_y = scaling(original_marker, projected_marker)
        if last_card:
            assert abs(projected_marker[0] - original_marker[0]) <= 12, (original_marker, projected_marker)
        card_radius = options.rounding if options.card_rounding is None else options.card_rounding
        ghost = target[0] - 125, target[1] - 95, 250, 190
        target_box = stage_x + stage_width // 2 - 25, stage_y - 8, stage_width // 2 + 35, stage_height + 16
        check_outline_corner(area(session, during, ghost), card_radius > 0, "ghost")
        check_outline_corner(area(session, during, target_box), card_radius > 0, "destination")
        print(f"Projected stage marker scale {scale_x:.3f} × {scale_y:.3f}", flush=True)
        landing_box = stage_x + stage_width * 3 // 4, stage_y + stage_height * 3 // 4, 35, 35
        assert brightness(area(session, before, landing_box)) - brightness(area(session, during, landing_box)) > 45
    assert session.positions() == initial, "Window state changed during drag"
    pointer.button(272, False)
    session.wait_for("B joined A", lambda: "hyprshelf-card" not in session.clients()["B"]["tags"])
    # Moving away from the old cursor position leaves no drag ghost.
    pointer.move(stage_x + 5, stage_y + 5)
    dropped = frame(session)
    if last_card and not options.baseline:
        assert session.positions()["A"][0] == stage_x, (initial, session.positions())
        assert all("hyprshelf-card" not in client["tags"] for client in session.clients().values())
        strip_sample = start_x - 10, start_y - 10, 20, 20
        assert brightness(area(session, dropped, strip_sample)) < 45
    name = "last_card" if last_card else "card"
    present_frames(
        options.frames, options.scale,
        **{f"{name}_before": before, f"{name}_during": during, f"{name}_dropped": dropped},
    )
    print(f"{name.replace('_', ' ')} joined the stage", flush=True)


def check_stage_feedback(session, pointer, strip_target=None):
    options = session.options
    initial = session.positions()
    source = initial["B"]
    target = strip_target or center(initial["C"])
    source_x, source_y, width, height = source
    source_box = source_x + width // 8, source_y + height // 4, width // 8, height // 2
    cursor_box = target[0] - 45, target[1] - 45, 90, 90
    with hold_modifier(session, "logo", "Super_L"):
        pointer.move(*center(source))
        before = frame(session)
        pointer.button(272, True)
        invalid_x, invalid_y = center(initial["A"])
        pointer.move(invalid_x, invalid_y)
        if not options.baseline:
            invalid = wait_for_blue(session, before, (invalid_x - 45, invalid_y - 45, 90, 90), 40)
            delta = brightness(area(session, before, source_box)) - brightness(area(session, invalid, source_box))
            assert delta >= 10, f"Invalid drop did not leave a dark vacancy: {delta:.1f}"
        pointer.move(*target)
        during = frame(session) if options.baseline else wait_for_blue(session, before, cursor_box, 40)
        delta = brightness(area(session, during, source_box)) - brightness(area(session, before, source_box))
        assert (abs(delta) < 10 if options.baseline else delta >= 20), f"Projected neighbor brightness changed by {delta:.1f}"
        assert session.positions() == initial, "Window state changed during drag"
        pointer.button(272, False)
    session.wait_for("B shelved", lambda: "hyprshelf-card" in session.clients()["B"]["tags"])
    assert session.positions()["B"][0] < session.positions()["A"][0]
    dropped = frame(session)
    name = "empty_strip" if strip_target else "stage"
    present_frames(
        options.frames, options.scale,
        **{f"{name}_before": before, f"{name}_during": during, f"{name}_dropped": dropped},
    )
    print("Stage drag projected its neighbor into the old pane and committed on release", flush=True)


def check_cancelled_drag(session, pointer):
    initial = session.positions()
    first_card = min(("B", "C"), key=lambda title: initial[title][1])
    source = center(initial[first_card])
    pointer.move(*source)
    before = frame(session)
    pointer.button(272, True)
    target = center(initial["A"])
    pointer.move(*target)
    if not session.options.baseline:
        wait_for_blue(session, before, (target[0] - 45, target[1] - 45, 90, 90), 40)
    pointer.move(*source)
    pointer.button(272, False)
    after = frame(session)
    assert session.positions() == initial
    assert added_blue(before, after) < 50, "Drag feedback persisted after a no-op drop"
    print("Returning a drag to its starting slot removed the preview without changing layout", flush=True)


def profile_reordering(session, pointer):
    samples = []
    for _ in range(session.options.samples + 1):
        current = session.positions()
        top, bottom = sorted(("B", "C"), key=lambda title: current[title][1])
        start = center(current[bottom])
        x, y, width, height = current[top]
        target = x + width // 2, y + min(4, height // 2)
        pointer.move(*start)
        pointer.button(272, True)
        pointer.move(*target)
        start_time = time.perf_counter_ns()
        pointer.button(272, False)
        sync_time = time.perf_counter_ns()
        deadline = start_time + 500_000_000
        while time.perf_counter_ns() < deadline:
            current = session.positions()
            if current[bottom][1] < current[top][1]:
                end_time = time.perf_counter_ns()
                break
        else:
            raise RuntimeError(f"Drop failed to reorder {bottom} before {top}")
        samples.append(((sync_time - start_time) / 1e6, (end_time - start_time) / 1e6))
    acknowledgement, geometry = zip(*samples[1:])
    print_timings("Reorder release acknowledgement", acknowledgement)
    print_timings("Reorder release to committed geometry", geometry)


def print_timings(label, times):
    if not times:
        print(f"{label}: no samples", flush=True)
        return
    p95 = sorted(times)[math.ceil(len(times) * 0.95) - 1]
    print(
        f"{label}, {len(times)} samples: median {statistics.median(times):.2f} ms,"
        f" p95 {p95:.2f} ms, max {max(times):.2f} ms",
        flush=True,
    )


def profile_stage_joins(session, pointer):
    enable_animations = """
hl.config({animations = {enabled = true}})
hl.curve("test-spring", {type="spring", mass=1, stiffness=500, dampening=35})
hl.animation({leaf="windows", enabled=true, speed=3, spring="test-spring", style="slide"})
"""
    session.evaluate(enable_animations)
    acknowledgement, geometry, visible, settled, intervals = [], [], [], [], []
    path = session.runtime / "render-timing.csv"
    for index in range(session.options.samples + 1):
        before = session.positions()
        pointer.move(*center(before["B"]))
        session.evaluate('hl.plugin.dragprobe.begin("B")')
        pointer.button(272, True)
        pointer.move(*center(before["A"]))
        time.sleep(0.03)
        released = time.monotonic_ns()
        pointer.button(272, False)
        acknowledged = time.monotonic_ns()
        deadline = released + 500_000_000
        while time.monotonic_ns() < deadline:
            joined = session.positions()
            if joined["B"][0] >= before["A"][0]:
                committed = time.monotonic_ns()
                break
        else:
            raise RuntimeError("B did not join A after dropping on stage")
        assert abs(joined["A"][2] - joined["B"][2]) <= before["A"][2] * 0.02, joined

        time.sleep(0.45)
        data = render_samples(session, path)
        changed = next(
            t for t, box in data
            if t >= released and any(abs(a - b) >= 2 for a, b in zip(box, before["B"]))
        )
        final_frame = next(t for t, box in data if t >= released and all(abs(a - b) <= 2 for a, b in zip(box, joined["B"])))
        post_release = [t for t, _ in data if released <= t <= released + 200_000_000]
        if index:
            acknowledgement.append((acknowledged - released) / 1e6)
            geometry.append((committed - released) / 1e6)
            visible.append((changed - released) / 1e6)
            settled.append((final_frame - released) / 1e6)
            intervals.extend((t1 - t0) / 1e6 for t0, t1 in zip(post_release, post_release[1:]))
        session.evaluate("package.loaded.hyprshelf.shelve()")
        session.wait_for("B returned to the strip", lambda: "hyprshelf-card" in session.clients()["B"]["tags"])
        time.sleep(0.45)

    print_timings("50/50 join release acknowledgement", acknowledgement)
    print_timings("50/50 join release to committed geometry", geometry)
    print_timings("50/50 join release to first moving render", visible)
    print_timings("50/50 join release to rendered final geometry", settled)
    print_timings("50/50 join post-render frame interval in first 200 ms", intervals)
    session.evaluate("hl.config({animations = {enabled = false}})")

def test(session, pointer):
    if session.options.probe:
        result = session.ctl("plugin", "load", str(session.options.probe.resolve()))
        assert result == "ok", result
    result = session.ctl("plugin", "load", str(session.options.plugin.resolve()))
    assert result == "ok", result
    session.ctl("dismissnotify")
    session.evaluate('hl.config({misc={disable_hyprland_logo=true}})')
    session.evaluate('hl.on("input.keyboard.key", function(_, _, state) if state == 1 then test_modifier_seen = true end end)')
    if not session.options.baseline:
        radius = session.options.rounding
        power = session.options.rounding_power
        session.evaluate(f"""
hl.config({{
    decoration={{rounding={radius},rounding_power={power}}},
    general={{col={{active_border="rgba(ff7e00ff)",inactive_border="rgba(ff7e00ff)"}}}},
}})
""")
        if session.options.card_rounding is not None:
            radius = session.options.card_rounding
            session.evaluate(f'hl.window_rule({{match={{initial_title="B"}},rounding={radius}}})')
    second = open_marked_terminal(session, "B", "#777777")
    third = open_marked_terminal(session, "C", "#555555")
    open_marked_terminal(session, "A", "#999999")
    session.clear_maximized_windows()
    full_marker = None
    if not session.options.baseline:
        full_marker = session.wait_for(
            "B terminal marker",
            lambda: marker(area(session, frame(session), session.positions()["B"]), "B"),
        )
    pointer.move_inside(session.clients()["A"])
    pointer.click()
    session.toggle()
    _, _, ready = session.snapshot("Shelf ready")
    if full_marker:
        check_idle_card(session, full_marker)
    profile_reordering(session, pointer)
    if session.options.probe:
        profile_stage_joins(session, pointer)
    check_cancelled_drag(session, pointer)
    check_card_feedback(session, pointer)
    check_stage_feedback(session, pointer)
    stop(third)
    session.wait_for("C closed", lambda: "C" not in session.clients())
    strip_target = center(session.positions()["B"])
    check_card_feedback(session, pointer, last_card=True)
    expected = {"A", "B"}
    if not session.options.baseline:
        check_stage_feedback(session, pointer, strip_target)
        stop(second)
        session.wait_for("B closed", lambda: "B" not in session.clients())
        assert session.positions()["A"] == ready["A"], (ready, session.positions())
        expected = {"A"}
    session.toggle()
    layout, _, windows = session.snapshot("Shelf disabled")
    assert layout == "dwindle" and windows.keys() == expected
    if not session.options.baseline:
        assert windows["A"][0] < ready["A"][0] and windows["A"][2] > ready["A"][2]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Verify drag visuals and measure release-to-layout latency.")
    add_session_options(parser)
    parser.add_argument("--plugin", type=Path, required=True, help="Path to the native HyprShelf plugin")
    parser.add_argument("--probe", type=Path, help="Render timing plugin compiled from drag_probe.cpp")
    parser.add_argument("--baseline", action="store_true", help="Expect no drag visuals from the pre-feedback plugin")
    parser.add_argument("--samples", type=int, default=30, help="Number of reorder drops to profile")
    parser.add_argument("--rounding", type=int, default=24, help="Fixture window corner radius")
    parser.add_argument("--rounding-power", type=float, default=4, help="Fixture window rounding power")
    parser.add_argument("--card-rounding", type=int, help="Override the dragged card's effective corner radius")
    parser.add_argument("--frames", type=Path, help="Save drag screenshots in this directory")
    options = parse_options(parser)
    if options.samples < 1:
        parser.error("Samples must be positive")
    with HyprlandSession(options) as session, VirtualPointer(session) as pointer:
        test(session, pointer)
    print("PASS")
