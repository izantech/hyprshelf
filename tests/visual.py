from io import BytesIO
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
