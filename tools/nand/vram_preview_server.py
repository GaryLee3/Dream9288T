#!/usr/bin/env python3
import http.server
import os
import subprocess
import sys
import threading
import urllib.parse
from pathlib import Path


PORT = 8765
HOST = "127.0.0.1"

SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parent.parent
EMULATOR_CANDIDATES = [
    REPO_ROOT / "build-codex" / "Release" / "c33emu.exe",
    REPO_ROOT / "build-local" / "Release" / "c33emu.exe",
    REPO_ROOT / "build-codex" / "Debug" / "c33emu.exe",
    REPO_ROOT / "build-local" / "Debug" / "c33emu.exe",
]
EMULATOR = next((path for path in EMULATOR_CANDIDATES if path.exists()), EMULATOR_CANDIDATES[0])
NAND = REPO_ROOT.parent / "K9F2G08U0B-PCB0_20230524_215003.bin"
STAGE_DIR = SCRIPT_DIR / "stage"
KERNEL = STAGE_DIR / "9288T_kernel_nohdr.bin"
LIVE_INPUT = STAGE_DIR / "live_input.txt"
KEY_DIAG_LOG = STAGE_DIR / "key_matrix_diag.log"
FULL_NAND_BOOT = False
tap_id = 0
input_release_timer = None

EMU_BASE_ARGS = [
    "--steps", "200000000000",
    "--state-json",
    "--trace-tail", "64",
    "--max-unknown-accesses", "100000",
    "--ram-size", "0x00100000",
    "--sdram-size", "0x02000000",
    "--fast-forward-delay-loops",
    "--skip-wait-loops",
    "--compress-wait-skip-steps",
    "--emulate-loader-poweridle",
    "--force-lcdc-240x160-2bpp",
    "--force-9288t-tp-calibration-ok",
    "--run-peripherals",
    "--peripheral-quantum", "1000",
    "--wake-key1-on-halt",
    "--wake-key1-repeat",
    "--wake-key1-release-steps", "2000000",
    "--live-vram-bmp", "tools\\nand\\stage\\live_vram_240x160_2bpp.bmp", "240", "160", "2", "9600", "250000",
    "--live-status-js", "tools\\nand\\stage\\live_vram_status.js", "250000",
    "--live-input-file", "tools\\nand\\stage\\live_input.txt", "250000",
    "--debug-output", "tools\\nand\\stage\\kernel_bin_live_vram_debug.log",
    "--watch-mem", "0x0229e040:0x4",
    "--uart-log", "tools\\nand\\stage\\kernel_bin_live_vram_uart.log",
    "--uart-log-pc",
]

process = None
process_lock = threading.Lock()


def build_emu_args():
    args = list(EMU_BASE_ARGS)
    if FULL_NAND_BOOT:
        args.extend([
            "--entry", "0",
            "--load-nand-boot-page", "0", str(NAND), "0",
            "--nand-dump", str(NAND),
        ])
    else:
        args.extend([
            "--entry", "0x020f46d4",
            "--ttbr", "0x02000000",
            "--load-ram-slice", "0x02000000", str(KERNEL), "0", str(KERNEL.stat().st_size),
            "--nand-dump", str(NAND),
        ])
    return args


def start_emulator():
    global process
    if not EMULATOR.exists():
        raise FileNotFoundError(f"emulator not found: {EMULATOR}")
    if not FULL_NAND_BOOT and not KERNEL.exists():
        raise FileNotFoundError(f"kernel not found: {KERNEL}")
    if not NAND.exists():
        raise FileNotFoundError(f"NAND dump not found: {NAND}")
    STAGE_DIR.mkdir(parents=True, exist_ok=True)
    stdout = open(STAGE_DIR / "kernel_bin_live_vram_stdout.json", "wb")
    stderr = open(STAGE_DIR / "kernel_bin_live_vram_stderr.log", "wb")
    flags = 0
    if os.name == "nt":
        flags = subprocess.CREATE_NO_WINDOW
    env = os.environ.copy()
    env["C33_KEY_DIAG_LOG"] = str(KEY_DIAG_LOG)
    process = subprocess.Popen(
        [str(EMULATOR), *build_emu_args()],
        cwd=str(REPO_ROOT),
        env=env,
        stdout=stdout,
        stderr=stderr,
        creationflags=flags,
    )


def stop_emulator():
    global process
    if process is None:
        return
    if process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=3)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(timeout=3)
    process = None


def reset_emulator():
    with process_lock:
        stop_emulator()
        start_emulator()
        return process.pid


class Handler(http.server.SimpleHTTPRequestHandler):
    def do_POST(self):
        global input_release_timer, tap_id
        if self.path == "/reset":
            try:
                pid = reset_emulator()
                body = f'{{"ok":true,"pid":{pid}}}\n'.encode("ascii")
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
            except Exception as exc:
                body = (f'{{"ok":false,"error":{str(exc)!r}}}\n').encode("utf-8")
                self.send_response(500)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
            return
        if self.path == "/tap":
            try:
                length = int(self.headers.get("Content-Length", "0"))
                fields = urllib.parse.parse_qs(self.rfile.read(length).decode("ascii", "ignore"))
                x = max(0, min(239, int(fields.get("x", ["0"])[0])))
                y = max(0, min(159, int(fields.get("y", ["0"])[0])))
                tap_id += 1
                LIVE_INPUT.write_text(f"tap:{tap_id}:{x}:{y}:240:160\n", encoding="ascii")
                body = f'{{"ok":true,"tap":{tap_id},"x":{x},"y":{y}}}\n'.encode("ascii")
                self.send_response(200)
            except Exception as exc:
                body = (f'{{"ok":false,"error":{str(exc)!r}}}\n').encode("utf-8")
                self.send_response(500)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        if self.path == "/key":
            try:
                length = int(self.headers.get("Content-Length", "0"))
                fields = urllib.parse.parse_qs(self.rfile.read(length).decode("ascii", "ignore"))
                row = max(0, min(7, int(fields.get("row", ["0"])[0])))
                column = max(0, min(7, int(fields.get("column", ["0"])[0])))
                hold_ms = max(200, min(3000, int(fields.get("holdMs", ["900"])[0])))
                LIVE_INPUT.write_text(f"{row}:{column}\n", encoding="ascii")
                if input_release_timer is not None:
                    input_release_timer.cancel()
                input_release_timer = threading.Timer(
                    hold_ms / 1000.0,
                    lambda: LIVE_INPUT.write_text("", encoding="ascii"),
                )
                input_release_timer.daemon = True
                input_release_timer.start()
                body = f'{{"ok":true,"row":{row},"column":{column},"holdMs":{hold_ms}}}\n'.encode("ascii")
                self.send_response(200)
            except Exception as exc:
                body = (f'{{"ok":false,"error":{str(exc)!r}}}\n').encode("utf-8")
                self.send_response(500)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        self.send_error(404, "unknown endpoint")

    def log_message(self, fmt, *args):
        # The preview page polls status and BMP files frequently; logging every
        # request makes Codex persist thousands of TRACE outputDelta records.
        if self.command == "GET":
            return
        sys.stderr.write("[%s] %s\n" % (self.log_date_time_string(), fmt % args))


class QuietThreadingHTTPServer(http.server.ThreadingHTTPServer):
    def handle_error(self, request, client_address):
        exc = sys.exc_info()[1]
        if isinstance(exc, (BrokenPipeError, ConnectionAbortedError, ConnectionResetError)):
            return
        super().handle_error(request, client_address)


def main():
    os.chdir(SCRIPT_DIR)
    reset_emulator()
    try:
        httpd = QuietThreadingHTTPServer((HOST, PORT), Handler)
        print(f"VRAM preview server listening at http://{HOST}:{PORT}/vram_preview.html", flush=True)
        httpd.serve_forever()
    finally:
        stop_emulator()


if __name__ == "__main__":
    main()
