#!/usr/bin/env python3
"""Standalone 9288T screen/input preview.

This is a lightweight GUI prototype that reuses the existing preview server
backend. It deliberately avoids browser APIs and third-party packages.
"""

import argparse
import base64
import json
import os
import re
import socket
import struct
import sys
import threading
import time
import urllib.parse
import urllib.request


DEFAULT_BASE_URL = "http://127.0.0.1:8766"
SCREEN_WIDTH = 240
SCREEN_HEIGHT = 160
KEY_RELEASE_DELAY_MS = 36
POINTER_MIN_HOLD_MS = 90
FRAME_RECONNECT_MS = 500

KEYSYM_TO_MATRIX = {
    "1": "1:0",
    "2": "2:0",
    "3": "3:0",
    "4": "4:0",
    "5": "5:0",
    "6": "6:0",
    "7": "7:0",
    "8": "0:6",
    "9": "1:6",
    "0": "2:6",
    "q": "1:1",
    "w": "2:1",
    "e": "3:1",
    "r": "4:1",
    "t": "5:1",
    "y": "6:1",
    "u": "7:1",
    "i": "4:6",
    "o": "5:6",
    "p": "6:6",
    "a": "2:2",
    "s": "3:2",
    "d": "4:2",
    "f": "5:2",
    "g": "6:2",
    "h": "7:2",
    "j": "0:5",
    "k": "1:5",
    "l": "2:5",
    "z": "3:3",
    "x": "4:3",
    "c": "5:3",
    "v": "6:3",
    "b": "7:3",
    "n": "4:5",
    "m": "5:5",
    "space": "0:2",
    "Return": "5:4",
    "KP_Enter": "5:4",
    "Escape": "4:4",
    "BackSpace": "1:4",
    "Delete": "1:4",
    "Insert": "2:4",
    "Home": "0:4",
    "End": "4:4",
    "Prior": "3:5",
    "Next": "7:5",
    "Up": "6:5",
    "KP_8": "6:5",
    "Down": "7:4",
    "KP_2": "7:4",
    "Left": "6:4",
    "KP_4": "6:4",
    "Right": "7:7",
    "KP_6": "7:7",
    "F1": "0:7",
    "F2": "0:1",
    "F3": "4:7",
    "F4": "1:7",
    "F5": "0:4",
    "F6": "3:6",
    "F7": "1:7",
    "F8": "2:4",
    "F9": "6:5",
    "F10": "0:0",
    "F11": "7:6",
    "F12": "2:3",
    "Pause": "3:7",
    "minus": "1:7",
    "equal": "1:4",
    "bracketleft": "2:7",
    "bracketright": "7:5",
    "grave": "0:0",
    "semicolon": "0:4",
    "apostrophe": "3:6",
    "slash": "3:4",
    "question": "3:4",
}

KEYSYM_TO_KEY6 = {
    "Shift_L": "4",
    "Shift_R": "4",
}

KEYBOARD_ROWS = [
    [
        ("Start", "0:7", 1), ("Translate", "1:7", 1), ("Longman", "2:7", 1),
        ("Exam", "3:7", 1), ("Power", "4:7", 1),
    ],
    [
        ("MP3", "0:0", 1), ("1", "1:0", 1), ("2", "2:0", 1), ("3", "3:0", 1),
        ("4", "4:0", 1), ("5", "5:0", 1), ("6", "6:0", 1), ("7", "7:0", 1),
        ("8", "0:6", 1), ("9", "1:6", 1), ("0", "2:6", 1), ("Speak", "3:6", 1),
    ],
    [
        ("Bright", "0:1", 1), ("Q", "1:1", 1), ("W", "2:1", 1), ("E", "3:1", 1),
        ("R", "4:1", 1), ("T", "5:1", 1), ("Y", "6:1", 1), ("U", "7:1", 1),
        ("I", "4:6", 1), ("O", "5:6", 1), ("P", "6:6", 1), ("Vol", "7:6", 1),
    ],
    [
        ("Space", "0:2", 2), ("A", "2:2", 1), ("S", "3:2", 1), ("D", "4:2", 1),
        ("F", "5:2", 1), ("G", "6:2", 1), ("H", "7:2", 1), ("J", "0:5", 1),
        ("K", "1:5", 1), ("L", "2:5", 1), ("PgUp", "3:5", 1),
    ],
    [
        ("Shift", "key6:4", 2), ("Font", "2:3", 1), ("Z", "3:3", 1), ("X", "4:3", 1),
        ("C", "5:3", 1), ("V", "6:3", 1), ("B", "7:3", 1), ("N", "4:5", 1),
        ("M", "5:5", 1), ("Up", "6:5", 1), ("PgDn", "7:5", 1),
    ],
    [
        ("Menu", "0:4", 1), ("Delete", "1:4", 1), ("IME", "2:4", 1), ("Help", "3:4", 1),
        ("Esc", "4:4", 2), ("Enter", "5:4", 3), ("Left", "6:4", 1),
        ("Down", "7:4", 1), ("Right", "7:7", 1),
    ],
]

KEYBOARD_MATRIX_COUNT = len({
    matrix for row in KEYBOARD_ROWS for _label, matrix, _span in row if re.fullmatch(r"[0-7]:[0-7]", matrix)
})
KEYBOARD_KEY6_COUNT = len({
    token for row in KEYBOARD_ROWS for _label, token, _span in row if token.startswith("key6:")
})
PHYSICAL_MATRIX_COUNT = len(set(KEYSYM_TO_MATRIX.values()))


def source_tracked_input_contract():
    aliases_by_matrix = {}
    for keysym, matrix in KEYSYM_TO_MATRIX.items():
        aliases_by_matrix.setdefault(matrix, []).append(f"key:{keysym}")
    alias_sources = next((sources for sources in aliases_by_matrix.values() if len(sources) >= 2), None)
    if alias_sources is None:
        return False
    matrix = KEYSYM_TO_MATRIX[alias_sources[0].split(":", 1)[1]]
    active_inputs = {alias_sources[0]: matrix, alias_sources[1]: matrix}
    pressed = set(active_inputs.values())
    del active_inputs[alias_sources[0]]
    if pressed != set(active_inputs.values()) or matrix not in pressed:
        return False
    del active_inputs[alias_sources[1]]
    return not set(active_inputs.values())


def now_us():
    return time.time_ns() // 1000


def url_join(base_url, path):
    return urllib.parse.urljoin(base_url.rstrip("/") + "/", path.lstrip("/"))


def ws_target(base_url, endpoint):
    parsed = urllib.parse.urlparse(base_url)
    if parsed.scheme not in ("http", "ws"):
        raise ValueError(f"unsupported base URL scheme {parsed.scheme!r}")
    host = parsed.hostname or "127.0.0.1"
    port = parsed.port or 80
    path_prefix = parsed.path.rstrip("/")
    path = f"{path_prefix}{endpoint}" if path_prefix else endpoint
    return host, port, path


def packed_2bpp_to_rgb(data, width, height):
    pixel_count = width * height
    if len(data) != (pixel_count + 3) // 4:
        raise ValueError("invalid packed 2bpp frame size")
    rgb = bytearray(pixel_count * 3)
    for pixel in range(pixel_count):
        gray = ((data[pixel // 4] >> (6 - (pixel & 3) * 2)) & 3) * 85
        offset = pixel * 3
        rgb[offset:offset + 3] = bytes((gray, gray, gray))
    return bytes(rgb)


def websocket_handshake(host, port, path, timeout=5.0):
    key = base64.b64encode(os.urandom(16)).decode("ascii")
    request = (
        f"GET {path} HTTP/1.1\r\n"
        f"Host: {host}:{port}\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        f"Sec-WebSocket-Key: {key}\r\n"
        "Sec-WebSocket-Version: 13\r\n"
        "\r\n"
    ).encode("ascii")
    sock = socket.create_connection((host, port), timeout=timeout)
    tune_low_latency_socket(sock)
    sock.settimeout(timeout)
    sock.sendall(request)
    response = read_until(sock, b"\r\n\r\n")
    header = response.decode("iso-8859-1", "replace").split("\r\n", 1)[0]
    if " 101 " not in header:
        sock.close()
        raise ConnectionError(f"websocket handshake failed: {header or 'empty'}")
    return sock


def tune_low_latency_socket(sock):
    try:
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    except (AttributeError, OSError):
        pass


def read_until(sock, marker, limit=65536):
    data = b""
    while marker not in data:
        chunk = sock.recv(1)
        if not chunk:
            break
        data += chunk
        if len(data) > limit:
            raise ConnectionError("websocket handshake response is too large")
    return data


def read_exact(sock, size):
    chunks = []
    remaining = size
    while remaining > 0:
        chunk = sock.recv(remaining)
        if not chunk:
            raise ConnectionError("websocket closed")
        chunks.append(chunk)
        remaining -= len(chunk)
    return b"".join(chunks)


def read_ws_frame(sock):
    first = read_exact(sock, 2)
    opcode = first[0] & 0x0f
    masked = bool(first[1] & 0x80)
    length = first[1] & 0x7f
    if length == 126:
        length = struct.unpack("!H", read_exact(sock, 2))[0]
    elif length == 127:
        length = struct.unpack("!Q", read_exact(sock, 8))[0]
    mask = read_exact(sock, 4) if masked else b""
    payload = read_exact(sock, length) if length else b""
    if masked and payload:
        payload = bytes(value ^ mask[index % 4] for index, value in enumerate(payload))
    return opcode, payload


def send_ws_text(sock, text):
    payload = text.encode("utf-8")
    mask = os.urandom(4)
    masked = bytes(value ^ mask[index % 4] for index, value in enumerate(payload))
    if len(payload) < 126:
        header = bytes((0x81, 0x80 | len(payload)))
    elif len(payload) <= 0xffff:
        header = bytes((0x81, 0x80 | 126)) + struct.pack("!H", len(payload))
    else:
        header = bytes((0x81, 0x80 | 127)) + struct.pack("!Q", len(payload))
    sock.sendall(header + mask + masked)


def read_json(base_url, path, timeout=5.0):
    request = urllib.request.Request(url_join(base_url, path), headers={"Cache-Control": "no-store"})
    with urllib.request.urlopen(request, timeout=timeout) as response:
        return json.loads(response.read().decode("utf-8"))


def post_input_http(base_url, body):
    request = urllib.request.Request(
        url_join(base_url, "/input"),
        data=body.encode("ascii"),
        method="POST",
        headers={
            "Content-Type": "text/plain",
            "X-Dream-Input-Client-Us": str(now_us()),
        },
    )
    with urllib.request.urlopen(request, timeout=3.0) as response:
        return json.loads(response.read().decode("utf-8"))


class InputClient:
    def __init__(self, base_url):
        self.base_url = base_url
        self.lock = threading.Lock()
        self.sock = None
        self.transport = "-"
        self.last_error = ""

    def close(self):
        with self.lock:
            if self.sock is not None:
                try:
                    self.sock.close()
                except OSError:
                    pass
                self.sock = None

    def _ensure_socket(self):
        if self.sock is not None:
            return self.sock
        host, port, path = ws_target(self.base_url, "/input.ws")
        self.sock = websocket_handshake(host, port, path)
        return self.sock

    def send(self, body):
        payload = json.dumps({"body": body, "clientUs": now_us(), "releaseOnClose": True}, separators=(",", ":"))
        with self.lock:
            try:
                send_ws_text(self._ensure_socket(), payload)
                self.transport = "ws"
                self.last_error = ""
                return True
            except Exception as exc:
                self.last_error = str(exc)
                if self.sock is not None:
                    try:
                        self.sock.close()
                    except OSError:
                        pass
                    self.sock = None
        try:
            post_input_http(self.base_url, body)
            self.transport = "http"
            return False
        except Exception as exc:
            self.transport = "error"
            self.last_error = str(exc)
            return False


class RawFrameClient(threading.Thread):
    def __init__(self, base_url):
        super().__init__(daemon=True)
        self.base_url = base_url
        self.lock = threading.Lock()
        self.stop_event = threading.Event()
        self.latest = None
        self.frame_count = 0
        self.drop_count = 0
        self.last_error = ""

    def stop(self):
        self.stop_event.set()

    def snapshot(self):
        with self.lock:
            return self.latest, self.frame_count, self.drop_count, self.last_error

    def run(self):
        while not self.stop_event.is_set():
            try:
                self._read_loop()
            except Exception as exc:
                with self.lock:
                    self.last_error = str(exc)
                self.stop_event.wait(FRAME_RECONNECT_MS / 1000.0)

    def _read_loop(self):
        host, port, path = ws_target(self.base_url, "/frame.ws")
        with websocket_handshake(host, port, path) as sock:
            while not self.stop_event.is_set():
                opcode, payload = read_ws_frame(sock)
                if opcode == 0x8:
                    return
                if opcode != 2:
                    continue
                if len(payload) < 20:
                    raise ValueError("short raw frame payload")
                width, height, frame, generation, payload_len = struct.unpack("<HHQII", payload[:20])
                data = payload[20:]
                if width != SCREEN_WIDTH or height != SCREEN_HEIGHT or payload_len != len(data):
                    raise ValueError(f"bad raw frame {width}x{height} {payload_len}/{len(data)}")
                if payload_len == (width * height + 3) // 4:
                    data = packed_2bpp_to_rgb(data, width, height)
                elif payload_len != width * height * 3:
                    raise ValueError(f"unsupported raw frame payload {payload_len}")
                with self.lock:
                    if self.latest is not None:
                        self.drop_count += 1
                    self.latest = (generation, frame, width, height, data)
                    self.frame_count += 1
                    self.last_error = ""


class StandalonePreview:
    def __init__(self, root, base_url, scale):
        self.root = root
        self.base_url = base_url
        self.scale = max(1, int(scale))
        self.input_client = InputClient(base_url)
        self.frame_client = RawFrameClient(base_url)
        self.pressed = set()
        self.active_inputs = {}
        self.release_timers = {}
        self.key_down_at = {}
        self.drawn_frame = None
        self.drawn_generation = None
        self.photo = None
        self.canvas_image = None
        self.last_frame_count = 0
        self.last_status_time = time.monotonic()
        self.key_widgets = {}

        root.title("Dream9288T Standalone Preview")
        root.configure(bg="#111")
        root.protocol("WM_DELETE_WINDOW", self.close)

        self.canvas = tk.Canvas(
            root,
            width=SCREEN_WIDTH * self.scale,
            height=SCREEN_HEIGHT * self.scale,
            bg="#fff",
            highlightthickness=0,
        )
        self.canvas.pack(padx=12, pady=(12, 6))

        self.status = tk.StringVar(value="connecting")
        tk.Label(root, textvariable=self.status, anchor="w", bg="#111", fg="#ddd").pack(fill="x", padx=12, pady=(0, 8))
        self.build_keyboard()

        for sequence in ("<KeyPress>", "<KeyRelease>"):
            root.bind_all(sequence, self.handle_key)
        root.bind("<FocusOut>", lambda _event: self.release_all())

        self.frame_client.start()
        self.root.after(16, self.draw_tick)
        self.root.after(200, self.status_tick)
        self.root.focus_set()

    def build_keyboard(self):
        panel = tk.Frame(self.root, bg="#20241d", padx=6, pady=6)
        panel.pack(fill="x", padx=12, pady=(0, 12))
        for row_index, row in enumerate(KEYBOARD_ROWS):
            column = 0
            for label, matrix, span in row:
                text = f"{label}\n{matrix}"
                widget = tk.Label(
                    panel,
                    text=text,
                    width=6,
                    height=2,
                    bd=1,
                    relief="raised",
                    bg="#e8ece3",
                    fg="#151713",
                    font=("Consolas", 9),
                    justify="center",
                )
                widget.grid(row=row_index, column=column, columnspan=span, sticky="nsew", padx=2, pady=2)
                widget.bind("<ButtonPress-1>", lambda event, value=matrix: self.pointer_press(event, value))
                widget.bind("<ButtonRelease-1>", lambda event, value=matrix: self.pointer_release(event, value))
                widget.bind("<Leave>", lambda event, value=matrix: self.pointer_leave(event, value))
                self.key_widgets[matrix] = widget
                column += span
            for grid_column in range(column):
                panel.grid_columnconfigure(grid_column, weight=1)
        self.update_keyboard_ui()

    def close(self):
        self.release_all()
        self.input_client.close()
        self.frame_client.stop()
        self.root.destroy()

    def matrix_for_event(self, event):
        key = event.keysym
        if len(key) == 1:
            key = key.lower()
        key6_bit = KEYSYM_TO_KEY6.get(key)
        if key6_bit is not None:
            return f"key6:{key6_bit}"
        return KEYSYM_TO_MATRIX.get(key)

    def handle_key(self, event):
        matrix = self.matrix_for_event(event)
        if matrix is None:
            return
        source = f"key:{event.keysym}"
        if event.type == tk.EventType.KeyPress:
            self.press_matrix(matrix, source)
        elif event.type == tk.EventType.KeyRelease:
            self.schedule_release(matrix, source, 0)
        return "break"

    def cancel_release_timer(self, source):
        timer = self.release_timers.pop(source, None)
        if timer is not None:
            self.root.after_cancel(timer)

    def sync_pressed_from_sources(self):
        before = set(self.pressed)
        self.pressed = set(self.active_inputs.values())
        return self.pressed != before

    def press_matrix(self, matrix, source=None):
        source = source or f"pointer:{matrix}"
        self.cancel_release_timer(source)
        if self.active_inputs.get(source) == matrix:
            return
        self.active_inputs[source] = matrix
        self.key_down_at[source] = time.monotonic()
        if self.sync_pressed_from_sources():
            self.update_keyboard_ui()
            self.send_pressed()

    def schedule_release(self, matrix, source=None, min_hold_ms=KEY_RELEASE_DELAY_MS):
        source = source or f"pointer:{matrix}"
        self.cancel_release_timer(source)
        if min_hold_ms <= 0:
            self.release_matrix(matrix, source)
            return
        started = self.key_down_at.get(source, time.monotonic())
        elapsed_ms = (time.monotonic() - started) * 1000.0
        delay_ms = max(0, int(round(min_hold_ms - elapsed_ms)))
        self.release_timers[source] = self.root.after(
            delay_ms,
            lambda: self.release_matrix(matrix, source),
        )

    def release_matrix(self, matrix, source=None):
        source = source or f"pointer:{matrix}"
        self.release_timers.pop(source, None)
        if source not in self.active_inputs:
            self.key_down_at.pop(source, None)
            return
        del self.active_inputs[source]
        self.key_down_at.pop(source, None)
        if self.sync_pressed_from_sources():
            self.update_keyboard_ui()
            self.send_pressed()

    def release_all(self):
        for timer in list(self.release_timers.values()):
            self.root.after_cancel(timer)
        self.release_timers.clear()
        self.active_inputs.clear()
        self.key_down_at.clear()
        if self.pressed:
            self.pressed.clear()
            self.update_keyboard_ui()
            self.send_pressed()

    def pointer_press(self, _event, matrix):
        self.press_matrix(matrix, f"pointer:{matrix}")
        self.root.focus_set()
        return "break"

    def pointer_release(self, _event, matrix):
        self.schedule_release(matrix, f"pointer:{matrix}", POINTER_MIN_HOLD_MS)
        self.root.focus_set()
        return "break"

    def pointer_leave(self, event, matrix):
        if event.state & 0x0100:
            self.schedule_release(matrix, f"pointer:{matrix}", POINTER_MIN_HOLD_MS)
        return "break"

    def update_keyboard_ui(self):
        for matrix, widget in self.key_widgets.items():
            if matrix in self.pressed:
                widget.configure(bg="#d9ece0", fg="#0e5d2d", relief="sunken")
            else:
                widget.configure(bg="#e8ece3", fg="#151713", relief="raised")

    def send_pressed(self):
        body = " ".join(sorted(self.pressed))
        self.input_client.send(body)

    def draw_tick(self):
        latest, _frame_count, _drop_count, _error = self.frame_client.snapshot()
        if latest is not None:
            generation, frame, width, height, data = latest
            if generation != self.drawn_generation or frame != self.drawn_frame:
                ppm = b"P6\n%d %d\n255\n" % (width, height) + data
                image = tk.PhotoImage(data=ppm, format="PPM")
                if self.scale != 1:
                    image = image.zoom(self.scale, self.scale)
                if self.canvas_image is None:
                    self.canvas_image = self.canvas.create_image(0, 0, image=image, anchor="nw")
                else:
                    self.canvas.itemconfigure(self.canvas_image, image=image)
                self.photo = image
                self.drawn_generation = generation
                self.drawn_frame = frame
                with self.frame_client.lock:
                    if (
                        self.frame_client.latest
                        and self.frame_client.latest[0] == generation
                        and self.frame_client.latest[1] == frame
                    ):
                        self.frame_client.latest = None
        self.root.after(16, self.draw_tick)

    def status_tick(self):
        _latest, frame_count, drop_count, frame_error = self.frame_client.snapshot()
        now = time.monotonic()
        elapsed = max(0.001, now - self.last_status_time)
        rx_rate = (frame_count - self.last_frame_count) / elapsed
        self.last_frame_count = frame_count
        self.last_status_time = now
        pressed = " ".join(sorted(self.pressed)) or "-"
        error = f" frameErr={frame_error}" if frame_error else ""
        input_error = f" inputErr={self.input_client.last_error}" if self.input_client.last_error else ""
        self.status.set(
            f"frame={self.drawn_frame or 0} rx={frame_count} {rx_rate:.1f}fps drop={drop_count} "
            f"input={self.input_client.transport} pressed={pressed}{error}{input_error}"
        )
        self.root.after(200, self.status_tick)


def run_check(base_url):
    metrics = read_json(base_url, "/metrics")
    raw = metrics.get("frame", {}).get("raw", {})
    input_ws = metrics.get("input", {}).get("webSocket", {})
    if not raw.get("enabled"):
        raise RuntimeError("raw frame output is not enabled")
    if not raw.get("webSocket", {}).get("enabled"):
        raise RuntimeError("raw frame websocket is not enabled")
    if not input_ws.get("enabled"):
        raise RuntimeError("input websocket is not enabled")
    host, port, path = ws_target(base_url, "/frame.ws")
    with websocket_handshake(host, port, path) as sock:
        opcode, payload = read_ws_frame(sock)
    if opcode != 2 or len(payload) < 20:
        raise RuntimeError("frame websocket did not return a binary raw frame")
    width, height, frame, generation, payload_len = struct.unpack("<HHQII", payload[:20])
    expected_sizes = {
        SCREEN_WIDTH * SCREEN_HEIGHT * 3,
        (SCREEN_WIDTH * SCREEN_HEIGHT + 3) // 4,
    }
    if width != SCREEN_WIDTH or height != SCREEN_HEIGHT or payload_len not in expected_sizes:
        raise RuntimeError(f"bad frame {width}x{height} {payload_len}")
    client = InputClient(base_url)
    try:
        client.send("")
    finally:
        client.close()
    print(json.dumps({
        "ok": True,
        "baseUrl": base_url,
        "frame": frame,
        "generation": generation,
        "transport": client.transport,
        "keyboardMatrixKeys": KEYBOARD_MATRIX_COUNT,
        "keyboardKey6Keys": KEYBOARD_KEY6_COUNT,
        "physicalMatrixKeys": PHYSICAL_MATRIX_COUNT,
        "sourceTrackedInputs": source_tracked_input_contract(),
        "rawWs": raw.get("webSocket", {}),
    }, ensure_ascii=False, indent=2))


def parse_args():
    parser = argparse.ArgumentParser(description="Dream9288T standalone GUI preview prototype")
    parser.add_argument("--base-url", default=DEFAULT_BASE_URL)
    parser.add_argument("--scale", type=int, default=3)
    parser.add_argument("--check", action="store_true", help="verify backend connectivity without opening a GUI")
    return parser.parse_args()


def main():
    global tk
    args = parse_args()
    if args.check:
        run_check(args.base_url)
        return 0
    import tkinter as tk
    root = tk.Tk()
    StandalonePreview(root, args.base_url, args.scale)
    root.mainloop()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
