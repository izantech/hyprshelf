import csv
from io import BytesIO
import json
import subprocess

from PIL import Image


def physical_box(session, box):
    x, y, width, height = box
    monitor = session.monitor
    x -= monitor["x"]
    y -= monitor["y"]
    scale = monitor["scale"]
    return tuple(round(value * scale) for value in (x, y, x + width, y + height))


def screencopy(session, trace=False):
    env = {**session.env, "WAYLAND_DEBUG": "client"} if trace else session.env
    result = subprocess.run(
        ["grim", "-o", session.monitor["name"], "-t", "ppm", "-"],
        env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE if trace else None, check=True, timeout=5,
    )
    with Image.open(BytesIO(result.stdout)) as image:
        return image.convert("RGB"), result.stderr


def frame(session):
    return screencopy(session)[0]


def area(session, image, box):
    return image.crop(physical_box(session, box))


def added_blue(before, after):
    previous, current = before.tobytes(), after.tobytes()
    return sum(
        new_b - new_r > old_b - old_r + 18 and new_b > new_g + 10
        for old_r, old_b, new_r, new_g, new_b in zip(
            previous[::3], previous[2::3], current[::3], current[1::3], current[2::3]
        )
    )


def wait_for_blue(session, before, box, minimum, description="visible drag feedback"):
    def sample():
        current = frame(session)
        if added_blue(area(session, before, box), area(session, current, box)) >= minimum:
            return current

    return session.wait_for(description, sample)


def present_frames(path, scale, **images):
    if path:
        path.mkdir(parents=True, exist_ok=True)
        for capture, image in images.items():
            image.save(path / f"{capture.replace('_', '-')}-{scale:g}.png")


def mask_for(image, condition):
    pixels = image.tobytes()
    mask = bytes(255 if condition(r, g, b) else 0 for r, g, b in zip(pixels[::3], pixels[1::3], pixels[2::3]))
    return Image.frombytes("L", image.size, mask)


def render_samples(session, path):
    session.evaluate(f"hl.plugin.dragprobe.finish({json.dumps(str(path))})")
    with path.open() as rows:
        return [(int(row[0]), tuple(map(float, row[1:]))) for row in csv.reader(rows)]


def open_marked_terminal(session, title, color):
    colors = {"A": "248;220;48", "B": "248;72;185"}
    command = ["sleep", "60"]
    if title in colors:
        shape = rf"\033[48;2;{colors[title]}m    "
        if title == "B":
            shape = rf"\033[5;8H\033[48;2;{colors[title]}m      \033[6;8H      "
        command = ["sh", "-c", rf"printf '{shape}\033[0m'; exec sleep 60"]
    return session.open_terminal(
        title, app_id="hyprshelf-drag-test",
        options=("-o", f"background={color}", "-o", "font_size=20", "-o", "cursor_blink_interval=0"),
        command=command,
    )
