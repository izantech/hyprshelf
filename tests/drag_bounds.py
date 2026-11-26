#!/usr/bin/env python3

import argparse
from pathlib import Path

from hyprland_session import HyprlandSession, VirtualPointer, add_session_options, center, hold_modifier, parse_options
from visual import added_blue, frame, mask_for, open_marked_terminal, physical_box, present_frames


def border_mask(image, active):
    if active:
        return mask_for(image, lambda r, g, b: r > 205 and 60 < g < 245 and b < 80)
    return mask_for(image, lambda r, g, b: r >= 140 and 40 < g < 140 and b > 210)


def outer_edges(mask, crop):
    bounds = mask.getbbox()
    assert bounds, "No matching pixels around shell"
    return tuple(value + crop[index % 2] for index, value in enumerate(bounds))


def around(session, rectangle, padding):
    x, y, width, height = rectangle
    return physical_box(session, (x - padding, y - padding, width + padding * 2, height + padding * 2))


def compare_shell(session, held, after, rectangle, active, title):
    crop = around(session, rectangle, 22)
    first, second = held.crop(crop), after.crop(crop)
    guide = border_mask(first, active)
    actual = border_mask(second, active)
    guide_outer = outer_edges(guide, crop)
    actual_outer = outer_edges(actual, crop)
    print(f"{title} held decorated edges {guide_outer}, post-drop edges {actual_outer}", flush=True)
    assert all(abs(a - b) <= 2 for a, b in zip(guide_outer, actual_outer)), (title, guide_outer, actual_outer)

    left, top, right, bottom = actual.getbbox()
    corner = (left, top, left + 4, top + 4)
    assert (guide.crop(corner).getbbox() is None) == (actual.crop(corner).getbbox() is None), title
    for offset in (5, 10, 15):
        step = round(offset * session.monitor["scale"])
        for column in (left + step, right - 1 - step):
            g = guide.crop((column, top, column + 1, bottom)).getbbox()
            a = actual.crop((column, top, column + 1, bottom)).getbbox()
            assert a and g and abs(g[1] - a[1]) <= 3 and abs(g[3] - a[3]) <= 3, (title, column, g, a)

    # Test the left-to-right gradient along the straight top edge outside the corners.
    colors = []
    for fraction in (0.33, 0.67):
        point = (left + round((right - left) * fraction), top + 2)
        preview_pixel, actual_pixel = first.getpixel(point), second.getpixel(point)
        assert all(abs(a - b) <= 14 for a, b in zip(preview_pixel, actual_pixel)), (title, point, preview_pixel, actual_pixel)
        colors.append(actual_pixel)
    assert abs(colors[0][1] - colors[1][1]) >= 12, (title, colors)
    return actual_outer


def check_edges(session, held, after, joined, focus):
    scale = session.monitor["scale"]
    outer = {title: compare_shell(session, held, after, rect, title == focus, title) for title, rect in joined.items()}
    sizes = {title: physical_box(session, rect)[0] - outer[title][0] for title, rect in joined.items()}
    options = session.options
    if options.workspace:
        expected_x, expected_y, expected_border, expected_top, expected_right, expected_bottom = (
            (62, 40, 8, 68, 56, 47) if options.live else (41, 34, 6, 45, 36, 28)
        )
    else:
        expected_x, expected_y, expected_border, expected_top, expected_right, expected_bottom = (
            (51, 39, 7, 45, 39, 63) if options.live else (38, 26, 4, 17, 61, 39)
        )
    for title, size in sizes.items():
        assert abs(size - (9 if title == "B" else expected_border) * scale) <= 2, sizes
    assert abs(min(rect[1] for rect in outer.values()) - expected_top * scale) <= 2, outer
    assert abs(after.width - max(rect[2] for rect in outer.values()) - expected_right * scale) <= 2, outer
    assert abs(after.height - max(rect[3] for rect in outer.values()) - expected_bottom * scale) <= 2, outer

    observed_gaps = []
    for index, first in enumerate(outer.values()):
        for second in list(outer.values())[index + 1:]:
            x_overlap = min(first[2], second[2]) - max(first[0], second[0])
            y_overlap = min(first[3], second[3]) - max(first[1], second[1])
            if x_overlap > 10 and y_overlap < 0 and abs(-y_overlap - expected_y * scale) <= 2:
                observed_gaps.append(-y_overlap)
            if y_overlap > 10 and x_overlap < 0 and abs(-x_overlap - expected_x * scale) <= 2:
                observed_gaps.append(-x_overlap)
    assert len(observed_gaps) >= len(joined) - 1, (outer, observed_gaps)
    print(f"Committed gaps {observed_gaps} px; border widths {sizes} px", flush=True)
    ghost = mask_for(after, lambda r, g, b: g > 75 and b - r > 80 and g - r > 10)
    assert ghost.getbbox() is None, "Drag ghost remained after release"


def setup(session, workspace):
    session.evaluate("""
hl.config({
    misc={disable_hyprland_logo=true},
    decoration={ rounding=20, rounding_power=2, shadow={enabled=false} },
    general={
        gaps_in={top=7,right=13,bottom=19,left=25},
        gaps_out={top=17,right=61,bottom=39,left=37},
        border_size=4,
        col={
            active_border={colors={"rgba(ff5c00ff)", "rgba(ffe500ff)"},angle=45},
            inactive_border={colors={"rgba(c030f0ff)", "rgba(e07cf0ff)"},angle=25},
        }
    }
})
hl.window_rule({ match={initial_title="B"}, border_size=9, rounding=28, rounding_power=4 })
""")
    if workspace:
        session.evaluate("""
test_spacing_rule = hl.workspace_rule({
    workspace="1",
    gaps_in={top=8,right=29,bottom=26,left=12},
    gaps_out={top=45,right=36,bottom=28,left=53},
    border_size=6,
})
""")


def update_spacing(session, workspace):
    if workspace:
        session.evaluate("""
test_spacing_rule:set_enabled(false)
test_spacing_rule = hl.workspace_rule({
    workspace="1",
    gaps_in={top=9,right=48,bottom=31,left=14},
    gaps_out={top=68,right=56,bottom=47,left=63},
    border_size=8,
})
""")
    else:
        session.evaluate("""
hl.config({general={
    gaps_in={top=11,right=35,bottom=28,left=16},
    gaps_out={top=45,right=39,bottom=63,left=27},
    border_size=7,
}})
""")


def test(session, pointer):
    options = session.options
    assert session.ctl("plugin", "load", str(options.plugin.resolve())) == "ok"
    session.ctl("dismissnotify")
    setup(session, options.workspace)
    if options.offset or options.portrait:
        name = session.monitor["name"]
        x, y = (173, -71) if options.offset else (0, 0)
        transform = 1 if options.portrait else 0
        session.evaluate(f'hl.monitor({{output="{name}",mode="preferred",position="{x}x{y}",scale={options.scale},transform={transform}}})')
        session.monitor = session.wait_for("output updated", lambda: configured_monitor(session, x, y, transform))
    windows = [("B", "#777777"), ("A", "#999999")]
    if options.group:
        windows.append(("C", "#555555"))
    for title, color in windows:
        open_marked_terminal(session, title, color)
    session.clear_maximized_windows()
    pointer.move_inside(session.clients()["A"])
    pointer.click()
    session.toggle()
    if options.group:
        session.evaluate('hl.on("input.keyboard.key", function(_, _, state) if state == 1 then test_modifier_seen = true end end)')
        pointer.move_inside(session.clients()["C"])
        with hold_modifier(session, "ctrl", "Control_L"):
            pointer.click()
        session.wait_for("A and C joined", lambda: "hyprshelf-card" not in session.clients()["C"]["tags"])
        pointer.move_inside(session.clients()["B"])
        pointer.click()
        session.wait_for("A and C shelved together", lambda: all(
            "hyprshelf-card" in session.clients()[title]["tags"] for title in ("A", "C")
        ))
    _, _, original = session.snapshot("Shelf ready")
    source, stage = ("A", "B") if options.group else ("B", "A")
    pointer.move(*center(original[source]))
    resting = frame(session)
    pointer.button(272, True)
    x, y, width, height = original[stage]
    target = x + width * 3 // 4, y + height // 2
    pointer.move(*target)
    held = session.wait_for(
        "visible destination guide",
        lambda: changed_frame(session, resting),
    )
    if options.live:
        update_spacing(session, options.workspace)
        session.wait_for("live stage updated", lambda: session.positions()[stage] != original[stage])
        held = frame(session)
    assert "hyprshelf-card" in session.clients()[source]["tags"]
    pointer.button(272, False)
    session.wait_for("B joined stage", lambda: "hyprshelf-card" not in session.clients()[source]["tags"])
    _, focus, final = session.snapshot("Joined")
    after = frame(session)
    present_frames(options.frames, options.scale, pane_resting=resting, pane_guide=held, pane_joined=after)
    check_edges(session, held, after, final, focus)


def configured_monitor(session, x, y, transform):
    monitor = session.query("monitors")[0]
    if (monitor["x"], monitor["y"], monitor["transform"]) == (x, y, transform):
        return monitor


def changed_frame(session, previous):
    image = frame(session)
    if added_blue(previous, image) > 200:
        return image


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Compare drag guide edges against final client decorations.")
    add_session_options(parser)
    parser.add_argument("--plugin", type=Path, required=True, help="Path to the native HyprShelf plugin")
    parser.add_argument("--workspace", action="store_true", help="Override global spacing in the fixture workspace")
    parser.add_argument("--group", action="store_true", help="Drag a grouped card into a stage pane")
    parser.add_argument("--portrait", action="store_true", help="Rotate the output to test a vertical pane seam")
    parser.add_argument("--offset", action="store_true", help="Use a nonzero monitor origin")
    parser.add_argument("--live", action="store_true", help="Change spacing during the drag")
    parser.add_argument("--frames", type=Path, help="Save verification frames in this directory")
    with HyprlandSession(parse_options(parser)) as session, VirtualPointer(session) as pointer:
        test(session, pointer)
    print("PASS")
