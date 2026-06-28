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
BOOTSTRAP_ROM = SCRIPT_DIR / "bootstrap_rom.bin"
LIVE_INPUT = STAGE_DIR / "live_input.txt"
KEY_DIAG_LOG = STAGE_DIR / "key_matrix_diag.log"
IO_DIAG_LOG = STAGE_DIR / "io_diag.log"
STATUS_JS = STAGE_DIR / "live_vram_status.js"
UART_LOG = STAGE_DIR / "kernel_bin_live_vram_uart.log"
DEBUG_LOG = STAGE_DIR / "kernel_bin_live_vram_debug.log"
FULL_NAND_BOOT = True
tap_id = 0
key_id = 0
key6_id = 0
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
    "--force-lcdc-240x160-2bpp",
    "--force-9288t-tp-calibration-ok",
    "--run-peripherals",
    "--peripheral-quantum", "1000",
    "--live-vram-bmp", "tools\\nand\\stage\\live_vram_240x160_2bpp.bmp", "240", "160", "2", "0", "250000",
    "--live-status-js", "tools\\nand\\stage\\live_vram_status.js", "250000",
    "--live-input-file", "tools\\nand\\stage\\live_input.txt", "250000",
    "--debug-output", "tools\\nand\\stage\\kernel_bin_live_vram_debug.log",
    "--watch-mem", "0x0229e040:0x4",
    "--watch-mem", "0x02600000:0x100",
    "--watch-mem", "0x02700000:0x100",
    "--uart-log", "tools\\nand\\stage\\kernel_bin_live_vram_uart.log",
    "--uart-log-pc",
]

process = None
process_lock = threading.Lock()


def decode_uart_log(data):
    for encoding in ("gb18030", "gbk", "cp936", "utf-8"):
        try:
            text = data.decode(encoding)
        except UnicodeDecodeError:
            continue
        if "\ufffd" not in text:
            return text
    return data.decode("utf-8", "replace")


def read_uart_tail():
    try:
        data = UART_LOG.read_bytes()
    except OSError:
        return ""
    text = decode_uart_log(data)
    lines = text.rstrip().splitlines()
    return "\n".join(lines[-80:]) + ("\n" if lines else "")


def write_text_response(handler, status, text):
    body = text.encode("utf-8", "replace")
    handler.send_response(status)
    handler.send_header("Content-Type", "text/plain; charset=utf-8")
    handler.send_header("Cache-Control", "no-store")
    handler.send_header("Content-Length", str(len(body)))
    handler.end_headers()
    handler.wfile.write(body)


def mark_emulator_exited(pid, returncode):
    try:
        raw = STATUS_JS.read_text(encoding="utf-8")
    except OSError:
        raw = "window.C33EMU_STATUS = {\n  version: 1,\n  status: \"exited\",\n};\n"
    if 'status: "running"' in raw:
        raw = raw.replace('status: "running"', 'status: "exited"', 1)
    if "processExitCode" not in raw:
        insert = f'  processPid: {pid},\n  processExitCode: {returncode},\n'
        raw = raw.replace("  status:", insert + "  status:", 1)
    try:
        STATUS_JS.write_text(raw, encoding="utf-8")
    except OSError:
        pass


def monitor_emulator(proc):
    returncode = proc.wait()
    mark_emulator_exited(proc.pid, returncode)


def build_emu_args():
    args = list(EMU_BASE_ARGS)
    if FULL_NAND_BOOT:
        args = [
            arg for arg in args
            if arg not in {"--skip-wait-loops", "--compress-wait-skip-steps"}
        ]
        args.extend([
            "--nand-dump", str(NAND),
            str(BOOTSTRAP_ROM),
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
    if FULL_NAND_BOOT and not BOOTSTRAP_ROM.exists():
        raise FileNotFoundError(f"boot ROM not found: {BOOTSTRAP_ROM}")
    STAGE_DIR.mkdir(parents=True, exist_ok=True)
    for path in (STATUS_JS, LIVE_INPUT, KEY_DIAG_LOG, IO_DIAG_LOG, DEBUG_LOG, UART_LOG):
        try:
            path.unlink()
        except FileNotFoundError:
            pass
        except OSError:
            try:
                path.write_text("", encoding="utf-8")
            except OSError:
                pass
    stdout = open(STAGE_DIR / "kernel_bin_live_vram_stdout.json", "wb")
    stderr = open(STAGE_DIR / "kernel_bin_live_vram_stderr.log", "wb")
    flags = 0
    if os.name == "nt":
        flags = subprocess.CREATE_NO_WINDOW
    env = os.environ.copy()
    env["C33_KEY_DIAG_LOG"] = str(KEY_DIAG_LOG)
    env["C33_IO_DIAG_LOG"] = str(IO_DIAG_LOG)
    process = subprocess.Popen(
        [str(EMULATOR), *build_emu_args()],
        cwd=str(REPO_ROOT),
        env=env,
        stdout=stdout,
        stderr=stderr,
        creationflags=flags,
    )
    watcher = threading.Thread(target=monitor_emulator, args=(process,), daemon=True)
    watcher.start()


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
    def do_GET(self):
        parsed = urllib.parse.urlparse(self.path)
        if parsed.path in ("/uart", "/stage/kernel_bin_live_vram_uart.log"):
            try:
                write_text_response(self, 200, read_uart_tail())
            except Exception as exc:
                write_text_response(self, 503, f"UART log unavailable: {exc}\n")
            return
        super().do_GET()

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
            global key_id
            try:
                length = int(self.headers.get("Content-Length", "0"))
                fields = urllib.parse.parse_qs(self.rfile.read(length).decode("ascii", "ignore"))
                row = max(0, min(7, int(fields.get("row", ["0"])[0])))
                column = max(0, min(7, int(fields.get("column", ["0"])[0])))
                hold_ms = max(80, min(2000, int(fields.get("holdMs", ["300"])[0])))
                key_id += 1
                LIVE_INPUT.write_text(f"key:{key_id}:{row}:{column}:{hold_ms}\n", encoding="ascii")
                if input_release_timer is not None:
                    input_release_timer.cancel()
                input_release_timer = None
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
        if self.path == "/key6":
            global key6_id
            try:
                length = int(self.headers.get("Content-Length", "0"))
                fields = urllib.parse.parse_qs(self.rfile.read(length).decode("ascii", "ignore"))
                bit = max(0, min(7, int(fields.get("bit", ["3"])[0])))
                hold_ms = max(80, min(2000, int(fields.get("holdMs", ["300"])[0])))
                key6_id += 1
                LIVE_INPUT.write_text(f"key6:{key6_id}:{bit}:{hold_ms}\n", encoding="ascii")
                body = f'{{"ok":true,"bit":{bit},"holdMs":{hold_ms}}}\n'.encode("ascii")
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
