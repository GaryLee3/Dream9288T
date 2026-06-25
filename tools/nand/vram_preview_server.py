#!/usr/bin/env python3
import http.server
import os
import subprocess
import sys
import threading
from pathlib import Path


PORT = 8765
HOST = "127.0.0.1"

SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parent.parent
RELEASE_EMULATOR = REPO_ROOT / "build-local" / "Release" / "c33emu.exe"
DEBUG_EMULATOR = REPO_ROOT / "build-local" / "Debug" / "c33emu.exe"
EMULATOR = RELEASE_EMULATOR if RELEASE_EMULATOR.exists() else DEBUG_EMULATOR
NAND = REPO_ROOT.parent / "K9F2G08U0B-PCB0_20230524_215003.bin"
STAGE_DIR = SCRIPT_DIR / "stage"
KERNEL = STAGE_DIR / "9288T_kernel_nohdr.bin"

EMU_ARGS = [
    "--steps", "2000000000",
    "--state-json",
    "--trace-tail", "64",
    "--max-unknown-accesses", "100000",
    "--ram-size", "0x00100000",
    "--sdram-size", "0x02000000",
    "--entry", "0x020f46d4",
    "--ttbr", "0x02000000",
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
    "--debug-output", "tools\\nand\\stage\\kernel_bin_live_vram_debug.log",
    "--watch-mem", "0x0229e040:0x4",
    "--uart-log", "tools\\nand\\stage\\kernel_bin_live_vram_uart.log",
    "--uart-log-pc",
    "--load-ram-slice", "0x02000000", str(KERNEL), "0", str(KERNEL.stat().st_size),
    "--nand-dump", str(NAND),
    "--nand-dump-base-offset", "0x00000000",
    "--nand-dump-base-start", "0x00000000",
    "--nand-dump-base-end", "0x00000000",
]

process = None
process_lock = threading.Lock()


def start_emulator():
    global process
    if not EMULATOR.exists():
        raise FileNotFoundError(f"emulator not found: {EMULATOR}")
    if not KERNEL.exists():
        raise FileNotFoundError(f"kernel not found: {KERNEL}")
    if not NAND.exists():
        raise FileNotFoundError(f"NAND dump not found: {NAND}")
    STAGE_DIR.mkdir(parents=True, exist_ok=True)
    stdout = open(STAGE_DIR / "kernel_bin_live_vram_stdout.json", "wb")
    stderr = open(STAGE_DIR / "kernel_bin_live_vram_stderr.log", "wb")
    flags = 0
    if os.name == "nt":
        flags = subprocess.CREATE_NO_WINDOW
    process = subprocess.Popen(
        [str(EMULATOR), *EMU_ARGS],
        cwd=str(REPO_ROOT),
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
