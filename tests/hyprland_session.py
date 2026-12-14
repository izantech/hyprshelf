from contextlib import contextmanager
import json
import math
import os
import socket
import struct
from pathlib import Path
import subprocess
import sys
import tempfile
import time


ROOT = Path(__file__).resolve().parents[1]


def add_session_options(parser):
    parser.add_argument("parent", type=Path, help="Path to a Wayland parent socket")
    parser.add_argument("--wlrctl", default="wlrctl", help="Path to the wlrctl executable")
    parser.add_argument("--wtype", default="wtype", help="Path to the wtype executable")
    parser.add_argument("--scale", type=float, default=1, help="Scale for the nested output")
    parser.add_argument("--packaged", action="store_true", help="Use the native plugin's bundled Lua")


def parse_options(parser):
    args = parser.parse_args()
    if not math.isfinite(args.scale) or args.scale <= 0:
        parser.error("Scale must be a positive finite number")
    args.parent = args.parent.resolve()
    if not args.parent.is_socket():
        parser.error(f"Wayland socket does not exist: {args.parent}")
    if args.packaged and not getattr(args, "plugin", None):
        parser.error("--packaged requires --plugin")
    return args


def stop(process):
    if process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()


def rectangle(client):
    return tuple(client["at"] + client["size"])


def center(rect):
    x, y, w, h = rect
    return x + w // 2, y + h // 2


def hold_modifier(session, name, keysym):
    return hold_key(session, keysym, name)


@contextmanager
def hold_key(session, keysym, modifier=None):
    session.evaluate("test_key_seen = false")
    args = ["-P", keysym, "-s", "1200", "-p", keysym]
    if modifier:
        args = ["-M", modifier, *args, "-m", modifier]
    process = session.spawn(f"key-{keysym}", session.options.wtype, *args)
    try:
        session.wait_for(f"{keysym} held", lambda: session.ctl("repl", "test_key_seen") == "true")
        yield
        assert process.wait(timeout=3) == 0
    finally:
        stop(process)


class HyprlandSession:
    def __init__(self, options, *, compositor_env=None):
        self.options = options
        self.compositor_env = compositor_env
        self.children = []
        self.process = None

    def start(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="hyprshelf-")
        self.runtime = Path(self.temporary.name)
        config = self.runtime / "hyprland.lua"
        source = json.dumps(str(ROOT / "hyprshelf.lua"), ensure_ascii=False)
        shelf_setup = (
            'hl.bind("CTRL + ALT + S", function() hl.plugin.hyprshelf.toggle() end)'
            if self.options.packaged else f"require({source})"
        )
        config.write_text(
            f"""
{shelf_setup}
hl.on("input.keyboard.key", function(_, _, state) if state == 1 then test_key_seen = true end end)
hl.monitor({{ output = "", mode = "preferred", position = "0x0", scale = {self.options.scale} }})
hl.config({{
    general = {{ layout = "dwindle" }},
    animations = {{ enabled = false }},
    xwayland = {{ enabled = false }},
    misc = {{ initial_workspace_tracking = 0, disable_autoreload = true }},
    debug = {{ disable_scale_checks = true }},
    input = {{ follow_mouse = 1, resolve_binds_by_sym = true }},
}})
"""
        )
        self.env = os.environ.copy()
        for key in ("WAYLAND_SOCKET", "DISPLAY", "HYPRLAND_INSTANCE_SIGNATURE", "DBUS_SESSION_BUS_ADDRESS"):
            self.env.pop(key, None)
        self.env.update(
            XDG_RUNTIME_DIR=str(self.runtime),
            XDG_CACHE_HOME=str(self.runtime / "cache"),
            XDG_CONFIG_HOME=str(self.runtime / "config"),
            XDG_DATA_HOME=str(self.runtime / "data"),
            XDG_STATE_HOME=str(self.runtime / "state"),
            WAYLAND_DISPLAY=str(self.options.parent),
            LIBSEAT_BACKEND="seatd",
            SEATD_SOCK=str(self.runtime / "unused-seatd.sock"),
            NO_AT_BRIDGE="1",
        )
        self.process = self.spawn(
            "hyprland", "Hyprland", "--config", str(config),
            cwd=self.runtime if self.options.packaged else None,
        )
        isolated = self.wait_for("isolated Hyprland socket", self.instance)
        self.env["HYPRLAND_INSTANCE_SIGNATURE"] = isolated["instance"]
        self.env["WAYLAND_DISPLAY"] = isolated["wl_socket"]

        self.monitor = self.wait_for("Wayland monitor", lambda: self.query("monitors"))[0]
        print(self.ctl("version").splitlines()[0], flush=True)
        print(
            f"Output {self.monitor['name']}: {self.monitor['width']}x{self.monitor['height']}"
            f" at scale {self.monitor['scale']}",
            flush=True,
        )
        assert self.monitor["hardwareDetails"]["backend"] == "wayland", self.monitor
        assert self.monitor["scale"] == self.options.scale, self.monitor
        errors = self.ctl("configerrors")
        assert not errors, errors

        self.spawn("wtype", self.options.wtype, "-s", "60000", "-k", "Return")
        self.wait_for("virtual keyboard", lambda: self.query("devices")["keyboards"])

    def instance(self):
        if not any((self.runtime / "hypr").glob("*/.socket.sock")):
            return None
        instances = self.run("hyprctl", "instances", "-j")
        if not instances.startswith("["):
            return None
        return next((item for item in json.loads(instances) if item["pid"] == self.process.pid), None)

    def wait_for(self, description, probe):
        deadline = time.monotonic() + 8
        while time.monotonic() < deadline and self.process.poll() is None:
            if result := probe():
                return result
            time.sleep(0.05)
        raise RuntimeError(f"Timed out waiting for {description}")

    def spawn(self, label, *args, cwd=None):
        env = self.env
        if label == "hyprland" and self.compositor_env:
            env = env | self.compositor_env
        with (self.runtime / f"{label}.log").open("w") as log:
            process = subprocess.Popen(args, cwd=cwd, env=env, stdout=log, stderr=subprocess.STDOUT)
        self.children.append(process)
        return process

    def run(self, *args):
        return subprocess.check_output(
            args, env=self.env, text=True, stderr=subprocess.STDOUT, timeout=5
        ).strip()

    def ctl(self, *args):
        return self.run("hyprctl", "--instance", self.env["HYPRLAND_INSTANCE_SIGNATURE"], *args)

    def query(self, command):
        return json.loads(self.ctl(command, "-j"))

    def clients(self):
        return {client["initialTitle"]: client for client in self.query("clients") if client["mapped"]}

    def evaluate(self, code):
        result = self.ctl("eval", code)
        assert result == "ok", (code, result)

    def positions(self):
        return {title: rectangle(client) for title, client in self.clients().items()}

    def card_titles(self):
        return {title for title, client in self.clients().items() if "hyprshelf-card" in client["tags"]}

    def focus(self):
        return self.query("activewindow").get("initialTitle")

    def focus_window(self, title):
        selector = json.dumps("address:" + self.clients()[title]["address"])
        self.evaluate(f"hl.dispatch(hl.dsp.focus({{window={selector}}}))")
        self.wait_for(f"{title} focused", lambda: self.focus() == title)

    def move_pointer(self, x, y):
        pos = self.query("cursorpos")
        self.run(self.options.wlrctl, "pointer", "move", str(x - pos["x"]), str(y - pos["y"]))
        moved = self.query("cursorpos")
        assert (moved["x"], moved["y"]) == (x, y), moved

    def move_inside(self, client):
        self.move_pointer(*center(rectangle(client)))

    def click(self):
        self.run(self.options.wlrctl, "pointer", "click", "left")

    def toggle(self):
        self.evaluate(f"{self.shelf}.toggle()")

    @property
    def shelf(self):
        return "hl.plugin.hyprshelf" if self.options.packaged else "package.loaded.hyprshelf"

    def snapshot(self, description):
        geometry = self.positions()
        layout = self.query("activeworkspace")["tiledLayout"]
        focus = self.focus()
        print(f"{description}: layout={layout}, focus={focus}, windows={geometry}", flush=True)
        return layout, focus, geometry

    def open_terminal(self, title, *, app_id="hyprshelf-test", options=(), command=None):
        if command is None:
            command = (
                "sh", "-c", 'IFS= read -r line && printf "%s" "$line" > "$1"; exec sleep 60',
                "sh", str(self.runtime / f"keyboard-{title}.txt"),
            )
        process = self.spawn(
            f"kitty-{title}",
            "kitty", "--config", "NONE", "--class", app_id, "--title", title,
            "-o", "linux_display_server=wayland", *options, *command,
        )
        self.wait_for(f"window {title}", lambda: self.clients().get(title))
        return process

    def clear_maximized_windows(self):
        for client in self.clients().values():
            if client["fullscreen"]:
                selector = json.dumps(f"address:{client['address']}")
                self.evaluate(f"hl.dispatch(hl.dsp.focus({{window={selector}}}))")
                self.evaluate('hl.dispatch(hl.dsp.window.fullscreen({mode="maximized", action="unset"}))')

    def __enter__(self):
        try:
            self.start()
        except BaseException:
            self.__exit__(*sys.exc_info())
            raise
        return self

    def __exit__(self, exc_type, exc_value, traceback):
        if exc_type is not None:
            for pattern in ("*.log", "hypr/*/hyprland.log", "cache/hyprland/hyprlandCrashReport*.txt"):
                for log in sorted(self.runtime.glob(pattern)):
                    print(f"{log.relative_to(self.runtime)}: {log.read_text(errors='replace')}", file=sys.stderr)
        for child in reversed(self.children):
            stop(child)
        self.temporary.cleanup()


class VirtualPointer:
    def __init__(self, session):
        self.session = session

    def __enter__(self):
        self.connection = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        try:
            self.connection.settimeout(5)
            self.connection.connect(str(self.session.runtime / self.session.env["WAYLAND_DISPLAY"]))
            self.events = self.connection.makefile("rb")
            self.send(1, 1, 2)  # wl_display.get_registry
            self.send(1, 0, 3)  # wl_display.sync
            interface = b"zwlr_virtual_pointer_manager_v1\0"
            while True:
                object_id, opcode, payload = self.read_event()
                if object_id == 3:
                    raise RuntimeError("Nested compositor lacks the virtual pointer protocol")
                if object_id == 2 and opcode == 0 and payload[8:].startswith(interface):
                    name = struct.unpack_from("=I", payload)[0]
                    padded = interface + b"\0" * (-len(interface) % 4)
                    bind = struct.pack("=II", name, len(interface)) + padded + struct.pack("=II", 1, 4)
                    self.send_packet(2, 0, bind)
                    break
            self.send(4, 0, 0, 5)  # create_virtual_pointer
            self.callback = 6
            self.sync()
            return self
        except BaseException:
            self.close()
            raise

    def __exit__(self, exc_type, exc_value, traceback):
        self.close()

    def close(self):
        if hasattr(self, "events"):
            self.events.close()
        self.connection.close()

    def read_event(self):
        header = self.events.read(8)
        if len(header) != 8:
            raise RuntimeError("Nested compositor closed the Wayland connection")
        object_id, header = struct.unpack("=II", header)
        return object_id, header & 0xFFFF, self.events.read((header >> 16) - 8)

    def send_packet(self, object_id, opcode, payload):
        header = struct.pack("=II", object_id, (8 + len(payload)) << 16 | opcode)
        self.connection.sendall(header + payload)

    def send(self, object_id, opcode, *args):
        self.send_packet(object_id, opcode, struct.pack(f"={len(args)}I", *(arg & 0xFFFFFFFF for arg in args)))

    def sync(self):
        self.send(1, 0, self.callback)
        while self.read_event()[0] != self.callback:
            pass
        self.callback += 1

    def move(self, x, y):
        pos = self.session.query("cursorpos")
        now = time.monotonic_ns() // 1_000_000
        self.send(5, 0, now, (x - pos["x"]) * 256, (y - pos["y"]) * 256)
        self.send(5, 4)
        self.sync()
        moved = self.session.query("cursorpos")
        assert (moved["x"], moved["y"]) == (x, y), (moved, x, y)

    def move_inside(self, client):
        self.move(*center(rectangle(client)))

    def button(self, button, pressed):
        self.send(5, 2, time.monotonic_ns() // 1_000_000, button, int(pressed))
        self.send(5, 4)
        self.sync()

    def scroll(self, delta):
        self.send(5, 5, 0)
        self.send(5, 3, time.monotonic_ns() // 1_000_000, 0, round(delta * 256))
        self.send(5, 4)
        self.sync()

    def drag(self, start, end, button=272):
        self.move(*start)
        self.button(button, True)
        self.move(*end)
        self.button(button, False)

    def click(self):
        self.button(272, True)
        self.button(272, False)
