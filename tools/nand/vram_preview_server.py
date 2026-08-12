#!/usr/bin/env python3
import argparse
import base64
import hashlib
import http.server
import json
import os
import re
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time
import traceback
import urllib.parse
import webbrowser
from pathlib import Path

try:
    from .fat16_nand import (
        DEFAULT_BOOT_OFFSET,
        Fat16Volume,
        FatError,
        SamsungFtlNand,
        inspect_mp3_payload,
    )
except ImportError:
    script_dir = str(Path(__file__).resolve().parent)
    if script_dir not in sys.path:
        sys.path.insert(0, script_dir)
    from fat16_nand import DEFAULT_BOOT_OFFSET, Fat16Volume, FatError, SamsungFtlNand, inspect_mp3_payload

try:
    import winsound
except ImportError:
    winsound = None


# Frame ingestion and WebSocket forwarding share the interpreter with HTTP,
# FAT16 and input handlers. A short switch interval keeps those auxiliary
# requests from monopolizing the GIL while the emulator's small stdout pipe is
# waiting to be drained.
sys.setswitchinterval(0.001)


def set_current_thread_priority(priority):
    if os.name != "nt":
        return
    try:
        import ctypes
        kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
        kernel32.SetThreadPriority(kernel32.GetCurrentThread(), int(priority))
    except (AttributeError, OSError, ValueError):
        pass


PORT = int(os.environ.get("DREAM9288T_PREVIEW_PORT", "8765"))
HOST = "127.0.0.1"
MODE = os.environ.get("DREAM9288T_PREVIEW_MODE", "interactive").strip().lower()
if MODE not in {"interactive", "diagnostic"}:
    MODE = "interactive"
DEVICE_PROFILE = os.environ.get("DREAM9288T_DEVICE_PROFILE", "9288T").strip() or "9288T"
DEVICE_PROFILES = {
    "9288T": {
        "keyboard": True,
        "touch": False,
    },
}

FROZEN = bool(getattr(sys, "frozen", False))
BUNDLE_DIR = Path(getattr(sys, "_MEIPASS", Path(__file__).resolve().parent)).resolve()
RUNTIME_DIR = Path(sys.executable).resolve().parent if FROZEN else Path(__file__).resolve().parent.parent.parent
SCRIPT_DIR = BUNDLE_DIR if FROZEN else Path(__file__).resolve().parent
REPO_ROOT = RUNTIME_DIR
SOURCE_STAGE_DIR = (BUNDLE_DIR / "data") if FROZEN else (SCRIPT_DIR / "stage")
if os.name == "nt":
    APP_DATA_ROOT = Path(os.environ.get("LOCALAPPDATA", str(Path.home() / "AppData" / "Local"))) / "Dream9288T"
elif sys.platform == "darwin":
    APP_DATA_ROOT = Path.home() / "Library" / "Application Support" / "Dream9288T"
else:
    APP_DATA_ROOT = Path(os.environ.get("XDG_DATA_HOME", str(Path.home() / ".local" / "share"))) / "Dream9288T"
DEFAULT_STAGE_DIR = (APP_DATA_ROOT / "data") if FROZEN else (SCRIPT_DIR / "stage_runtime")
STAGE_DIR = Path(os.environ.get("DREAM9288T_PREVIEW_STAGE_DIR", str(DEFAULT_STAGE_DIR))).resolve()
EMULATOR_CANDIDATES = [
    BUNDLE_DIR / ("c33emu.exe" if os.name == "nt" else "c33emu"),
    RUNTIME_DIR / "c33emu.exe",
    RUNTIME_DIR / "c33emu",
    REPO_ROOT / "build-zig" / "c33emu.exe",
    REPO_ROOT / "build-run" / "c33emu.exe",
    REPO_ROOT / "build-codex" / "Release" / "c33emu.exe",
    REPO_ROOT / "build-local" / "Release" / "c33emu.exe",
    REPO_ROOT / "build-codex" / "Debug" / "c33emu.exe",
    REPO_ROOT / "build-local" / "Debug" / "c33emu.exe",
]
EMULATOR_OVERRIDE = os.environ.get("DREAM9288T_EMULATOR", "").strip()
EMULATOR = (
    Path(EMULATOR_OVERRIDE).resolve()
    if EMULATOR_OVERRIDE
    else next((path for path in EMULATOR_CANDIDATES if path.exists()), EMULATOR_CANDIDATES[0])
)
NAND_CANDIDATES = [
    STAGE_DIR / "9288t_no_music_try_zero50.bin",
    STAGE_DIR / "real_nand_data_only.bin",
    STAGE_DIR / "9288S_filesystem_nand.bin",
    SOURCE_STAGE_DIR / "9288t_no_music_try_zero50.bin",
    SOURCE_STAGE_DIR / "real_nand_data_only.bin",
    SOURCE_STAGE_DIR / "9288S_filesystem_nand.bin",
]
NAND_OVERRIDE = os.environ.get("DREAM9288T_NAND", "").strip()
SOURCE_NAND = (
    Path(NAND_OVERRIDE).resolve()
    if NAND_OVERRIDE
    else next((path for path in NAND_CANDIDATES if path.exists()), NAND_CANDIDATES[0])
)
NAND = SOURCE_NAND
KERNEL = STAGE_DIR / "9288T_kernel_nohdr.bin"
if not KERNEL.exists():
    KERNEL = SOURCE_STAGE_DIR / "9288T_kernel_nohdr.bin"
BOOTSTRAP_ROM = SCRIPT_DIR / "bootstrap_rom.bin"
LIVE_INPUT = STAGE_DIR / "live_input.txt"
KEY_DIAG_LOG = STAGE_DIR / "key_matrix_diag.log"
IO_DIAG_LOG = STAGE_DIR / "io_diag.log"
STATUS_JS = STAGE_DIR / "live_status.js"
UART_LOG = STAGE_DIR / "uart.log"
DEBUG_LOG = STAGE_DIR / "kernel_bin_live_vram_debug.log"
LIVE_LCDC_BMP = STAGE_DIR / "live_lcdc.bmp"
FULL_NAND_BOOT = True
FALSE_ENV_VALUES = {
    "none",
    "0",
    "false",
    "no",
    "off",
}
TRUE_ENV_VALUES = {
    "1",
    "true",
    "yes",
    "on",
}
NAND_READ_ONLY = (
    os.environ.get("DREAM9288T_NAND_READ_ONLY", "0").strip().lower() not in FALSE_ENV_VALUES
)
RESET_RUNTIME_NAND = (
    os.environ.get("DREAM9288T_RESET_RUNTIME_NAND", "0").strip().lower() in TRUE_ENV_VALUES
)
SUPPRESS_9288T_BOOT_DIALOGS = (
    os.environ.get("DREAM9288T_SUPPRESS_9288T_BOOT_DIALOGS", "0").strip().lower() in TRUE_ENV_VALUES
)
NAND_RUNTIME_REUSED = False
NAND_RUNTIME_RESET_REASON = ""


def prepare_preview_nand():
    global NAND, NAND_RUNTIME_REUSED, NAND_RUNTIME_RESET_REASON
    if NAND_READ_ONLY:
        NAND = SOURCE_NAND
        NAND_RUNTIME_REUSED = False
        NAND_RUNTIME_RESET_REASON = "read-only source"
        return
    if not SOURCE_NAND.exists():
        raise FileNotFoundError(f"NAND dump not found: {SOURCE_NAND}")
    STAGE_DIR.mkdir(parents=True, exist_ok=True)
    runtime_nand = STAGE_DIR / "preview_runtime_nand.bin"
    source_size = SOURCE_NAND.stat().st_size
    runtime_usable = runtime_nand.exists() and runtime_nand.stat().st_size == source_size
    if RESET_RUNTIME_NAND or not runtime_usable:
        reset_reason = "requested" if RESET_RUNTIME_NAND else "missing or wrong size"
        temporary_nand = runtime_nand.with_suffix(runtime_nand.suffix + ".tmp")
        shutil.copyfile(SOURCE_NAND, temporary_nand)
        os.replace(temporary_nand, runtime_nand)
        NAND_RUNTIME_REUSED = False
        NAND_RUNTIME_RESET_REASON = reset_reason
    else:
        NAND_RUNTIME_REUSED = True
        NAND_RUNTIME_RESET_REASON = ""
    NAND = runtime_nand


def parse_env_int(name):
    raw = os.environ.get(name, "").strip()
    if not raw:
        return None
    try:
        return int(raw, 0)
    except ValueError:
        return None


DEFAULT_FULL_NAND_WAIT_SKIP_KINDS = ",".join([
    "lcd-bitbang",
    "word-copy",
    "byte-fill",
    "halfword-fill",
    "halfword-table-copy",
    "div1",
    "odd-word-table-scan",
    "fixed-source-byte-copy",
    # Generic byte-copy changes interrupt boundaries inside the 9288T task
    # loader. That can corrupt large application code/bitmap transfers (for
    # example 伏魔记), while saving only a negligible number of host steps.
    # The fixed-source and framed-port variants below are address-specific and
    # remain safe to accelerate.
    "framed-port-byte-copy",
    "poll",
    "memory-countdown",
    "delayed-memory-countdown",
    "memory-increment",
    "register-increment",
    "keyboard-interrupt-delay",
    "register-decrement-delay",
    "nested-delay",
    "fast-delay",
])
WAIT_SKIP_KINDS_RAW = os.environ.get("DREAM9288T_WAIT_SKIP_KINDS", "").strip()
WAIT_SKIP_KINDS_DISABLED = WAIT_SKIP_KINDS_RAW.lower() in FALSE_ENV_VALUES
WAIT_SKIP_KINDS = "" if WAIT_SKIP_KINDS_DISABLED else WAIT_SKIP_KINDS_RAW
WAIT_SKIP_KINDS_ENABLED = bool(WAIT_SKIP_KINDS)
FULL_NAND_WAIT_SKIP_RAW = os.environ.get("DREAM9288T_FULL_NAND_WAIT_SKIP", "").strip().lower()
FULL_NAND_WAIT_SKIP_DISABLED = WAIT_SKIP_KINDS_DISABLED or FULL_NAND_WAIT_SKIP_RAW in FALSE_ENV_VALUES
FULL_NAND_WAIT_SKIP = WAIT_SKIP_KINDS_ENABLED or FULL_NAND_WAIT_SKIP_RAW in TRUE_ENV_VALUES
if FULL_NAND_BOOT and not FULL_NAND_WAIT_SKIP and not FULL_NAND_WAIT_SKIP_DISABLED:
    WAIT_SKIP_KINDS = DEFAULT_FULL_NAND_WAIT_SKIP_KINDS
    WAIT_SKIP_KINDS_ENABLED = True
    FULL_NAND_WAIT_SKIP = True
COMPRESS_WAIT_SKIP_STEPS = os.environ.get("DREAM9288T_COMPRESS_WAIT_SKIP_STEPS", "").strip().lower() in {
    "1",
    "true",
    "yes",
    "on",
}
EXTRA_WATCH_MEM = [
    item.strip()
    for item in os.environ.get("DREAM9288T_PREVIEW_WATCH_MEM", "").replace(";", ",").split(",")
    if item.strip()
]
PREVIEW_TRACE_TAIL = parse_env_int("DREAM9288T_PREVIEW_TRACE_TAIL")
PREVIEW_DEBUG_OUTPUT = (
    os.environ.get("DREAM9288T_PREVIEW_DEBUG_OUTPUT", "").strip().lower() in TRUE_ENV_VALUES
)
# Keep the firmware's 4bpp/8bpp LUT output intact. The compact 2bpp stream is
# still available as a compatibility fallback, but it visibly posterizes the
# 16-level grayscale used by third-party applications.
RAW_RGB_FRAME_ENABLED = (
    os.environ.get("DREAM9288T_RAW_RGB_FRAMES", "1").strip().lower() in TRUE_ENV_VALUES
)
PREVIEW_NAND_TRACE_LOG = os.environ.get("DREAM9288T_NAND_TRACE_LOG", "").strip()
JIT_ENABLED = os.environ.get("DREAM9288T_JIT", "1").strip().lower() not in FALSE_ENV_VALUES
BROWSER_VS1003_AUDIO_ENABLED = (
    os.environ.get("DREAM9288T_BROWSER_VS1003_AUDIO", "1" if FROZEN else "").strip().lower() in TRUE_ENV_VALUES
)
HOST_VS1003_STREAM_PLAYBACK_ENABLED = (
    os.environ.get("DREAM9288T_HOST_VS1003_STREAM_PLAYBACK", "").strip().lower() in TRUE_ENV_VALUES
)
VS1003_AUDIO_STDOUT_ENABLED = (
    os.environ.get("DREAM9288T_VS1003_AUDIO_STDOUT", "").strip().lower() in TRUE_ENV_VALUES
    or BROWSER_VS1003_AUDIO_ENABLED
    or HOST_VS1003_STREAM_PLAYBACK_ENABLED
)
AUTO_CLEAR_9288T_BOOT_PROMPT = (
    os.environ.get("DREAM9288T_AUTO_CLEAR_BOOT_PROMPT", "0").strip().lower() in TRUE_ENV_VALUES
)
FILTER_PLACEHOLDER_VS1003_WAV = (
    os.environ.get("DREAM9288T_FILTER_PLACEHOLDER_VS1003_WAV", "1").strip().lower() not in FALSE_ENV_VALUES
)
VS1003_AUDIO_CAPTURE_DIR = os.environ.get("DREAM9288T_VS1003_AUDIO_CAPTURE_DIR", "").strip()
tap_id = 0
key_id = 0
key6_id = 0
input_release_timer = None
input_event_count = 0
user_input_event_count = 0
last_input_time = 0.0
last_input_body = ""
last_input_client_us = 0
last_input_server_us = 0
query_tracker_lock = threading.Lock()
query_buffer = ""
last_submitted_query = ""
last_speech_query = ""
query_tracker_mode = "menu"
query_tracker_pending_index_char = ""
query_tracker_active_matrices = set()
stdin_input_write_count = 0
last_stdin_input_error = ""
input_write_lock = threading.Lock()
status_js_cache = b""
frame_cache_lock = threading.Lock()
frame_cache = {
    "mtime_ns": 0,
    "size": 0,
    "data": b"",
}
FRAME_GAP_JANK_US = 25000
RAW_FRAME_WS_SEND_TIMEOUT_S = 0.12
RAW_FRAME_WS_SLOW_SEND_US = int(RAW_FRAME_WS_SEND_TIMEOUT_S * 1_000_000)
raw_frame_cache_lock = threading.Lock()
raw_frame_condition = threading.Condition(raw_frame_cache_lock)
raw_frame_cache = {
    "format": "rgb24",
    "width": 0,
    "height": 0,
    "frame": 0,
    "generation": 0,
    "received_us": 0,
    "receive_gap_count": 0,
    "last_receive_gap_us": 0,
    "avg_receive_gap_us": 0.0,
    "max_receive_gap_us": 0,
    "late_receive_count": 0,
    "data": b"",
    "websocket_message": b"",
    "count": 0,
    "last_error": "",
}
raw_frame_ws_metrics = {
    "enabled": False,
    "clients": 0,
    "sendCount": 0,
    "skipCount": 0,
    "lastFrame": 0,
    "lastCount": 0,
    "lastSendUs": 0,
    "lastFrameSendUs": 0,
    "sendGapCount": 0,
    "lastSendGapUs": 0,
    "avgSendGapUs": 0.0,
    "maxSendGapUs": 0,
    "lateSendCount": 0,
    "slowClientCloseCount": 0,
    "lastSlowClientCloseUs": 0,
    "lastError": "",
}
PREVIEW_SESSION_LEASE_US = 6_000_000
preview_session_lock = threading.Lock()
preview_session_id = ""
preview_session_last_seen_us = 0
audio_ws_metrics = {
    "enabled": False,
    "clients": 0,
    "sendCount": 0,
    "skipCount": 0,
    "lastGeneration": 0,
    "lastKind": 0,
    "lastBytes": 0,
    "totalBytes": 0,
    "lastSendUs": 0,
    "lastError": "",
}
audio_stream_condition = threading.Condition()
audio_stream_cache = {
    "generation": 0,
    "kind": 0,
    "bytes": 0,
    "total_bytes": 0,
    "received_us": 0,
    "data": b"",
    "websocket_message": b"",
    "count": 0,
    "last_error": "",
}
audio_capture_lock = threading.Lock()
audio_capture_count = 0
audio_browser_filter_lock = threading.Lock()
audio_browser_filter_generation = 0
audio_browser_filter_kind = 0
audio_browser_filter_decision = "pass"
audio_browser_filter_buffer = bytearray()
audio_host_playback_lock = threading.Lock()
audio_host_playback_timer = None
audio_host_playback_generation = 0
audio_host_playback_kind = 0
audio_host_playback_token = 0
audio_host_playback_buffer = bytearray()
audio_host_playback_metrics = {
    "enabled": HOST_VS1003_STREAM_PLAYBACK_ENABLED and (winsound is not None or os.name == "nt"),
    "generation": 0,
    "kind": 0,
    "pendingBytes": 0,
    "lastBytes": 0,
    "playCount": 0,
    "lastPlayUs": 0,
    "requestCount": 0,
    "lastRequestUs": 0,
    "lastRequestQuery": "",
    "lastRequestSource": "",
    "placeholderSuppressCount": 0,
    "lastPlaceholderSuppressUs": 0,
    "lastPlaceholderQuery": "",
    "headHex": "",
    "riffOffset": -1,
    "waveOffset": -1,
    "lastError": (
        "" if HOST_VS1003_STREAM_PLAYBACK_ENABLED and (winsound is not None or os.name == "nt")
        else "VS1003 stream host playback disabled"
    ),
}
input_ws_metrics = {
    "enabled": False,
    "clients": 0,
    "receiveCount": 0,
    "lastReceiveUs": 0,
    "releaseOnCloseCount": 0,
    "lastReleaseOnCloseUs": 0,
    "lastError": "",
}
input_ws_lock = threading.Lock()
MODE_CONFIG = {
    "interactive": {
        "input_interval": 5000,
        "status_interval": 25000,
        "lcdc_interval": 25000,
        "vram_interval": None,
        "stdin_input": True,
        "file_input": False,
        "raw_frame_stdout": True,
        "realtime_peripherals": True,
        "trace_tail": None,
        "watch_mem": [],
        "debug_output": None,
        "uart_log_pc": False,
    },
    "diagnostic": {
        "input_interval": 250000,
        "status_interval": 250000,
        "lcdc_interval": 250000,
        "vram_interval": 250000,
        "stdin_input": False,
        "file_input": True,
        "raw_frame_stdout": False,
        "realtime_peripherals": False,
        "trace_tail": 64,
        "watch_mem": ["0x0229e040:0x4", "0x02600000:0x100", "0x02700000:0x100"],
        "debug_output": "tools\\nand\\stage\\kernel_bin_live_vram_debug.log",
        "uart_log_pc": True,
    },
}

process = None
process_lock = threading.Lock()
app_window_process = None
app_mutex_handle = None
app_lock_file = None
active_httpd = None
FILES_ONLY = False
fat16_lock = threading.Lock()
trash_index_lock = threading.Lock()
TRASH_DIRECTORY = "/回收站"
TRASH_INDEX = STAGE_DIR / "fat16_trash_index.json"
device_state_lock = threading.Lock()
device_state = {
    "powered": True,
    "lightOn": True,
    "brightness": 100,
    "batteryPercent": 100,
    "charging": False,
    "externalPower": False,
    "updatedUs": 0,
}
fat16_cache = {
    "signature": None,
    "volume": None,
}
FAT16_MAX_UPLOAD_BYTES = int(os.environ.get("DREAM9288T_FAT16_MAX_UPLOAD_BYTES", str(128 * 1024 * 1024)))
FAT16_MAX_BATCH_FILES = 256
boot_prompt_auto_clear_lock = threading.Lock()
boot_prompt_auto_clear_metrics = {
    "enabled": False,
    "generation": 0,
    "attempts": 0,
    "cleared": False,
    "lastActionUs": 0,
    "lastScore": 0.0,
    "lastError": "",
}


def current_device_profile():
    return DEVICE_PROFILES.get(DEVICE_PROFILE, DEVICE_PROFILES["9288T"])


def device_state_payload():
    with device_state_lock:
        return {"ok": True, "profile": DEVICE_PROFILE, **device_state}


def update_device_state(fields):
    def parse_bool(name, default):
        values = fields.get(name)
        if not values:
            return default
        return values[0].strip().lower() in TRUE_ENV_VALUES

    with device_state_lock:
        if "powered" in fields:
            device_state["powered"] = parse_bool("powered", device_state["powered"])
        if "lightOn" in fields:
            device_state["lightOn"] = parse_bool("lightOn", device_state["lightOn"])
        if "charging" in fields:
            device_state["charging"] = parse_bool("charging", device_state["charging"])
        if "externalPower" in fields:
            device_state["externalPower"] = parse_bool("externalPower", device_state["externalPower"])
        if "brightness" in fields:
            device_state["brightness"] = max(10, min(150, int(fields["brightness"][0])))
        if "batteryPercent" in fields:
            device_state["batteryPercent"] = max(0, min(100, int(fields["batteryPercent"][0])))
        device_state["updatedUs"] = time.time_ns() // 1000
        return {"ok": True, "profile": DEVICE_PROFILE, **device_state}


def boot_prompt_auto_clear_enabled():
    profile = current_device_profile()
    return (
        AUTO_CLEAR_9288T_BOOT_PROMPT
        and MODE == "interactive"
        and DEVICE_PROFILE == "9288T"
        and bool(profile["keyboard"])
        and not bool(profile["touch"])
    )


def reset_boot_prompt_auto_clear_metrics(generation):
    with boot_prompt_auto_clear_lock:
        boot_prompt_auto_clear_metrics["enabled"] = boot_prompt_auto_clear_enabled()
        boot_prompt_auto_clear_metrics["generation"] = int(generation)
        boot_prompt_auto_clear_metrics["attempts"] = 0
        boot_prompt_auto_clear_metrics["cleared"] = False
        boot_prompt_auto_clear_metrics["lastActionUs"] = 0
        boot_prompt_auto_clear_metrics["lastScore"] = 0.0
        boot_prompt_auto_clear_metrics["lastError"] = ""


def boot_prompt_auto_clear_snapshot():
    with boot_prompt_auto_clear_lock:
        return dict(boot_prompt_auto_clear_metrics)


def note_boot_prompt_auto_clear(score=None, error=None, cleared=None, attempts=None):
    with boot_prompt_auto_clear_lock:
        if score is not None:
            boot_prompt_auto_clear_metrics["lastScore"] = round(float(score), 3)
        if error is not None:
            boot_prompt_auto_clear_metrics["lastError"] = str(error)
        if cleared is not None:
            boot_prompt_auto_clear_metrics["cleared"] = bool(cleared)
        if attempts is not None:
            boot_prompt_auto_clear_metrics["attempts"] = int(attempts)
        boot_prompt_auto_clear_metrics["lastActionUs"] = time.time_ns() // 1000


def claim_boot_prompt_auto_clear_attempt():
    with boot_prompt_auto_clear_lock:
        if not boot_prompt_auto_clear_metrics["enabled"]:
            return 0
        if boot_prompt_auto_clear_metrics["cleared"]:
            return 0
        if int(boot_prompt_auto_clear_metrics["attempts"]) >= 4:
            return 0
        attempts = int(boot_prompt_auto_clear_metrics["attempts"]) + 1
        boot_prompt_auto_clear_metrics["attempts"] = attempts
        boot_prompt_auto_clear_metrics["lastActionUs"] = time.time_ns() // 1000
        return attempts


def luminance_region_stats(data, width, height, x0, y0, x1, y1):
    x0 = max(0, min(width, int(x0)))
    x1 = max(0, min(width, int(x1)))
    y0 = max(0, min(height, int(y0)))
    y1 = max(0, min(height, int(y1)))
    if x1 <= x0 or y1 <= y0:
        return {"avg": 0.0, "dark": 0.0, "gray": 0.0, "white": 0.0}
    total = 0
    dark = 0
    gray = 0
    white = 0
    count = 0
    stride = width * 3
    for y in range(y0, y1):
        base = y * stride
        for x in range(x0, x1):
            offset = base + x * 3
            if offset + 2 >= len(data):
                continue
            value = (data[offset] + data[offset + 1] + data[offset + 2]) // 3
            total += value
            count += 1
            if value < 40:
                dark += 1
            elif value > 220:
                white += 1
            elif 80 <= value <= 190:
                gray += 1
    if count <= 0:
        return {"avg": 0.0, "dark": 0.0, "gray": 0.0, "white": 0.0}
    return {
        "avg": total / count,
        "dark": dark / count,
        "gray": gray / count,
        "white": white / count,
    }


def frame_looks_like_9288t_boot_prompt(frame):
    width = int(frame.get("width") or 0)
    height = int(frame.get("height") or 0)
    data = frame.get("data") or b""
    if width != 240 or height != 160 or len(data) < width * height * 3:
        return False, 0.0

    title = luminance_region_stats(data, width, height, 26, 36, 230, 58)
    modal = luminance_region_stats(data, width, height, 28, 36, 228, 127)
    content = luminance_region_stats(data, width, height, 34, 60, 214, 94)
    ok_button = luminance_region_stats(data, width, height, 92, 96, 146, 124)
    close_box = luminance_region_stats(data, width, height, 210, 37, 229, 56)

    score = 0.0
    score += 1.5 if title["dark"] > 0.45 else 0.0
    score += 1.0 if 0.15 <= title["gray"] <= 0.45 and title["white"] < 0.25 else 0.0
    score += 1.0 if modal["gray"] > 0.45 and modal["dark"] > 0.12 else 0.0
    score += 1.0 if content["gray"] > 0.55 and content["white"] < 0.25 else 0.0
    score += 1.5 if ok_button["dark"] > 0.35 and ok_button["gray"] > 0.25 else 0.0
    score += 0.8 if close_box["dark"] > 0.18 and close_box["white"] > 0.30 else 0.0
    # The icon-heavy desktop can accumulate a high heuristic score, but its
    # center is predominantly white.  A real firmware modal has a broad gray
    # body and gray content region; require those structural signals before
    # any automatic key is sent.
    modal_body_present = (
        modal["gray"] > 0.45
        and modal["white"] < 0.35
        and content["gray"] > 0.55
        and content["white"] < 0.25
    )
    return score >= 5.0 and modal_body_present, score


def send_auto_matrix_key(row, column, hold_ms=140):
    global key_id
    key_id += 1
    body_text = f"key:{key_id}:{int(row)}:{int(column)}:{int(hold_ms)}"
    payload = build_input_payload(body_text, client_us=0, server_us=time.time_ns() // 1000, internal=True)
    return send_input_payload(payload)


def raw_frame_snapshot():
    with raw_frame_condition:
        if not raw_frame_cache["data"]:
            return None
        frame = {
            "format": raw_frame_cache.get("format", "rgb24"),
            "width": raw_frame_cache["width"],
            "height": raw_frame_cache["height"],
            "count": raw_frame_cache["count"],
            "generation": raw_frame_cache["generation"],
            "data": raw_frame_cache["data"],
        }
    return raw_frame_as_rgb(frame)


def wait_for_9288t_boot_prompt_to_clear(timeout=1.2):
    deadline = time.monotonic() + timeout
    last_score = 0.0
    while time.monotonic() < deadline:
        time.sleep(0.12)
        frame = raw_frame_snapshot()
        if frame is None:
            continue
        matched, last_score = frame_looks_like_9288t_boot_prompt(frame)
        note_boot_prompt_auto_clear(score=last_score)
        if not matched:
            return True, last_score
    return False, last_score


def auto_clear_9288t_boot_prompt_once(score, attempts):
    ok = True
    clear_keys = (
        # The first short confirmation advances the deferred Time.exe lookup;
        # once that lookup is suppressed, Exit dismisses the legacy date dialog
        # without accepting its reboot action.
        (5, 4, 260, 3.0) if attempts == 1 else (4, 4, 260, 3.0),
    )
    for row, column, hold_ms, wait_s in clear_keys:
        ok = send_auto_matrix_key(row, column, hold_ms) and ok
        cleared, next_score = wait_for_9288t_boot_prompt_to_clear(wait_s)
        note_boot_prompt_auto_clear(score=next_score)
        if cleared:
            # A second firmware modal can appear shortly after the first one
            # disappears (notably the date/time prompt).  The worker owns the
            # final settled state and keeps watching before declaring success.
            note_boot_prompt_auto_clear(score=next_score, attempts=attempts, error="")
            return True
    note_boot_prompt_auto_clear(
        score=score,
        cleared=False,
        attempts=attempts,
        error="boot prompt still visible after auto-clear keys" if ok else "stdin unavailable",
    )
    return False


def auto_clear_9288t_boot_prompt_worker(proc):
    if not boot_prompt_auto_clear_enabled():
        return
    # The date-change dialog is painted several seconds before its owner task
    # starts accepting debounced keyboard input. Sending keys during that gap
    # can enter the legacy reboot path, so wait for boot autostart processing
    # to settle before the first automatic confirmation.
    boot_settle_deadline = time.monotonic() + 25.0
    while time.monotonic() < boot_settle_deadline:
        try:
            status_text = STATUS_JS.read_text(encoding="utf-8", errors="ignore")
            match = re.search(r"executedSteps:\s*(\d+)", status_text)
            if match and int(match.group(1)) >= 26_000_000:
                break
        except OSError:
            pass
        time.sleep(0.1)
    if process is not proc or proc.poll() is not None:
        return
    deadline = time.monotonic() + 45.0
    last_count = -1
    consecutive_matches = 0
    settle_deadline = time.monotonic() + 3.0
    while time.monotonic() < deadline:
        with raw_frame_condition:
            raw_frame_condition.wait(timeout=0.5)
            if process is not proc or proc.poll() is not None:
                return
            if raw_frame_cache["count"] <= last_count or not raw_frame_cache["data"]:
                continue
            frame = {
                "format": raw_frame_cache.get("format", "rgb24"),
                "width": raw_frame_cache["width"],
                "height": raw_frame_cache["height"],
                "count": raw_frame_cache["count"],
                "generation": raw_frame_cache["generation"],
                "data": raw_frame_cache["data"],
            }
            last_count = raw_frame_cache["count"]
        frame = raw_frame_as_rgb(frame)
        matched, score = frame_looks_like_9288t_boot_prompt(frame)
        note_boot_prompt_auto_clear(score=score)
        if not matched:
            consecutive_matches = 0
            if settle_deadline and time.monotonic() >= settle_deadline:
                note_boot_prompt_auto_clear(score=score, cleared=True, error="")
                return
            continue
        settle_deadline = 0.0
        consecutive_matches = consecutive_matches + 1 if matched else 0
        if consecutive_matches < 2:
            continue
        if user_input_event_count > 0:
            note_boot_prompt_auto_clear(
                score=score,
                cleared=False,
                error="skipped because user input already started",
            )
            return
        attempts = claim_boot_prompt_auto_clear_attempt()
        if attempts <= 0:
            note_boot_prompt_auto_clear(
                score=score,
                cleared=False,
                error="boot prompt remained after maximum auto-clear attempts",
            )
            return
        if auto_clear_9288t_boot_prompt_once(score, attempts):
            consecutive_matches = 0
            # Program autostart warnings can arrive several seconds after the
            # first boot modal.  Keep watching long enough to clear the later
            # warning instead of declaring the desktop ready during the quiet
            # gap between them.
            settle_deadline = time.monotonic() + 12.0
            continue
        # A key can replace one boot modal with the next modal without ever
        # producing a long enough clear frame. Re-enter detection and spend a
        # fresh bounded attempt on the newly visible dialog.
        consecutive_matches = 0
        if attempts < 4:
            note_boot_prompt_auto_clear(error="")
            time.sleep(0.25)
            continue
        # The last confirmation can dismiss the final modal slightly after
        # the per-attempt wait expires. Observe one final settled window so a
        # visible desktop is reported as ready and later user keys are never
        # treated as another boot prompt.
        cleared, final_score = wait_for_9288t_boot_prompt_to_clear(6.0)
        if cleared:
            note_boot_prompt_auto_clear(score=final_score, cleared=True, error="")
        else:
            note_boot_prompt_auto_clear(
                score=final_score,
                cleared=False,
                error="boot prompt remained after maximum auto-clear attempts",
            )
        return
    # The bounded worker deadline can expire during the final quiet settling
    # window even though the modal has already disappeared. Re-sample the
    # latest frame before reporting failure so a visible desktop wins over an
    # expired timer.
    final_frame = raw_frame_snapshot()
    if final_frame is not None:
        final_matched, final_score = frame_looks_like_9288t_boot_prompt(final_frame)
        if not final_matched:
            note_boot_prompt_auto_clear(score=final_score, cleared=True, error="")
            return
    note_boot_prompt_auto_clear(error="boot prompt not detected before timeout")


def maybe_clear_9288t_boot_prompt_before_user_input(text):
    if not boot_prompt_auto_clear_enabled():
        return
    # Once startup has settled, normal application screens must never be
    # classified as boot prompts or receive an unsolicited Exit/Enter key.
    if boot_prompt_auto_clear_snapshot().get("cleared"):
        return
    frame = raw_frame_snapshot()
    if frame is None:
        return
    matched, score = frame_looks_like_9288t_boot_prompt(frame)
    note_boot_prompt_auto_clear(score=score)
    if not matched:
        return
    attempts = claim_boot_prompt_auto_clear_attempt()
    if attempts <= 0:
        return
    auto_clear_9288t_boot_prompt_once(score, attempts)


def wav_payload_bounds(data):
    offset = data.find(b"RIFF")
    while offset >= 0:
        if offset + 12 <= len(data) and data[offset + 8 : offset + 12] == b"WAVE":
            declared = struct.unpack_from("<I", data, offset + 4)[0]
            if declared == 0:
                return offset, 0
            size = declared + 8
            if 12 <= size <= 16 * 1024 * 1024:
                return offset, size
        offset = data.find(b"RIFF", offset + 1)
    return -1, 0


def wav_expected_size(data):
    offset, size = wav_payload_bounds(data)
    if offset < 0 or size <= 0:
        return 0
    return offset + size


def playable_wav_bytes(data):
    offset, declared_size = wav_payload_bounds(data)
    if offset < 0:
        return b""
    if declared_size and len(data) >= offset + declared_size:
        wav = bytearray(data[offset : offset + declared_size])
    elif len(data) >= offset + 44:
        wav = bytearray(data[offset:])
    else:
        return b""
    if len(wav) < 44:
        return b""
    struct.pack_into("<I", wav, 4, max(0, len(wav) - 8))
    data_offset = wav.find(b"data", 12)
    if data_offset >= 0 and data_offset + 8 <= len(wav):
        struct.pack_into("<I", wav, data_offset + 4, max(0, len(wav) - data_offset - 8))
    return bytes(wav)


def wav_pcm_samples(wav_data, max_samples=2048):
    data_offset = wav_data.find(b"data", 12)
    if data_offset < 0 or data_offset + 8 > len(wav_data):
        return []
    fmt_offset = wav_data.find(b"fmt ", 12)
    if fmt_offset < 0 or fmt_offset + 24 > len(wav_data):
        return []
    audio_format = struct.unpack_from("<H", wav_data, fmt_offset + 8)[0]
    bits_per_sample = struct.unpack_from("<H", wav_data, fmt_offset + 22)[0]
    if audio_format != 1 or bits_per_sample != 16:
        return []
    payload = wav_data[data_offset + 8 :]
    count = min(len(payload) // 2, max_samples)
    if count <= 0:
        return []
    return list(struct.unpack_from("<" + "h" * count, payload, 0))


def looks_like_placeholder_beep_wav(wav_data):
    samples = wav_pcm_samples(wav_data)
    if len(samples) < 128:
        return False
    near_rails = sum(1 for value in samples if abs(value) >= 30000)
    if near_rails < len(samples) * 0.85:
        return False

    # The known fallback tone is a rail-to-rail waveform with an almost exact
    # short period (22 samples in current 8 kHz captures).  Real BBK voice data
    # may also use rail-valued 1-bit samples, so amplitude/unique-value checks
    # alone would incorrectly silence genuine pronunciation.
    signs = [value >= 0 for value in samples]
    max_period = min(512, len(signs) // 3)
    for period in range(8, max_period + 1):
        compared = len(signs) - period
        allowed_mismatches = max(2, compared // 100)
        mismatches = 0
        for index in range(period, len(signs)):
            if signs[index] != signs[index - period]:
                mismatches += 1
                if mismatches > allowed_mismatches:
                    break
        if mismatches <= allowed_mismatches:
            return True
    return False


def reset_audio_browser_filter():
    global audio_browser_filter_generation, audio_browser_filter_kind, audio_browser_filter_decision
    global audio_browser_filter_buffer
    with audio_browser_filter_lock:
        audio_browser_filter_generation = 0
        audio_browser_filter_kind = 0
        audio_browser_filter_decision = "pass"
        audio_browser_filter_buffer = bytearray()


def browser_audio_payloads_to_publish(generation, kind, payload):
    global audio_browser_filter_generation, audio_browser_filter_kind, audio_browser_filter_decision
    global audio_browser_filter_buffer
    if payload_is_small_all_zero_audio_control(payload):
        record_audio_control_chunk_suppressed(generation, kind, len(payload))
        if kind == 0:
            reset_audio_browser_filter()
            return [(generation, kind, payload)]
        return []
    if not FILTER_PLACEHOLDER_VS1003_WAV:
        return [(generation, kind, payload)]
    if kind != 2:
        if kind == 0:
            reset_audio_browser_filter()
        return [(generation, kind, payload)]

    with audio_browser_filter_lock:
        if generation != audio_browser_filter_generation or kind != audio_browser_filter_kind:
            audio_browser_filter_generation = int(generation)
            audio_browser_filter_kind = int(kind)
            audio_browser_filter_decision = "pending"
            audio_browser_filter_buffer = bytearray()
        if audio_browser_filter_decision == "suppress":
            return []
        if audio_browser_filter_decision == "pass":
            return [(generation, kind, payload)]

        audio_browser_filter_buffer.extend(payload)
        buffered = bytes(audio_browser_filter_buffer)
        wav_data = playable_wav_bytes(buffered)
        expected = wav_expected_size(buffered)
        enough_for_decision = (
            len(wav_data) >= 2048
            or (expected > 0 and len(buffered) >= expected)
            or (not wav_data and len(buffered) >= 8192)
        )
        if not enough_for_decision:
            return []
        if wav_data and looks_like_placeholder_beep_wav(wav_data):
            audio_browser_filter_decision = "suppress"
            audio_browser_filter_buffer = bytearray()
            record_placeholder_wav_suppressed(current_speech_query(), generation, kind)
            return []

        audio_browser_filter_decision = "pass"
        audio_browser_filter_buffer = bytearray()
        return [(generation, kind, buffered)]


def current_speech_query():
    with query_tracker_lock:
        return last_speech_query or last_submitted_query or query_buffer


def payload_is_small_all_zero_audio_control(payload):
    return 0 < len(payload) <= 64 and all(value == 0 for value in payload)


KEY_MATRIX_QUERY_CHARS = {
    (2, 2): "A",
    (7, 3): "B",
    (5, 3): "C",
    (4, 2): "D",
    (3, 1): "E",
    (5, 2): "F",
    (6, 2): "G",
    (7, 2): "H",
    (4, 6): "I",
    (0, 5): "J",
    (1, 5): "K",
    (2, 5): "L",
    (5, 5): "M",
    (4, 5): "N",
    (5, 6): "O",
    (6, 6): "P",
    (1, 1): "Q",
    (4, 1): "R",
    (3, 2): "S",
    (5, 1): "T",
    (7, 1): "U",
    (6, 3): "V",
    (2, 1): "W",
    (4, 3): "X",
    (6, 1): "Y",
    (3, 3): "Z",
}


KEY_MATRIX_DICTIONARY_LAUNCHERS = {
    (2, 2),
    (2, 7),
}


def current_frame_looks_like_dictionary_input():
    frame = raw_frame_snapshot()
    width = int((frame or {}).get("width") or 0)
    height = int((frame or {}).get("height") or 0)
    data = bytes((frame or {}).get("data") or b"")
    if width != 240 or height != 160 or len(data) < width * height * 3:
        return False

    black = 0
    white = 0
    total = 0
    # The 2-bpp LCD preserves the firmware's two intermediate gray levels.
    # Restrict this probe to the white edit field itself; the older, wider
    # black/white heuristic included the gray title/index bars and therefore
    # misclassified a valid input screen as the alphabet index screen.
    for y in range(20, 36):
        row_offset = y * width * 3
        for x in range(40, 200):
            offset = row_offset + x * 3
            lum = (data[offset] + data[offset + 1] + data[offset + 2]) // 3
            total += 1
            if lum < 32:
                black += 1
            elif lum > 224:
                white += 1
    if total == 0:
        return False
    return black / total < 0.25 and white / total > 0.65


def current_frame_looks_like_dictionary_index_list():
    frame = raw_frame_snapshot()
    width = int((frame or {}).get("width") or 0)
    height = int((frame or {}).get("height") or 0)
    data = bytes((frame or {}).get("data") or b"")
    if width != 240 or height != 160 or len(data) < width * height * 3:
        return False

    gray = 0
    total = 0
    for y in range(38, 46):
        row_offset = y * width * 3
        for x in range(0, 240):
            offset = row_offset + x * 3
            lum = (data[offset] + data[offset + 1] + data[offset + 2]) // 3
            total += 1
            if 80 <= lum <= 190:
                gray += 1
    return total > 0 and gray / total > 0.85


def update_query_tracker_key_locked(row, column):
    global query_buffer, last_submitted_query, last_speech_query, query_tracker_mode
    global query_tracker_pending_index_char
    if (row, column) == (2, 7):
        query_buffer = ""
        last_submitted_query = ""
        last_speech_query = ""
        query_tracker_pending_index_char = ""
        query_tracker_mode = "menu"
        return False
    if (row, column) == (1, 4):
        if current_frame_looks_like_dictionary_input():
            query_buffer = query_buffer[:-1]
            query_tracker_pending_index_char = ""
            query_tracker_mode = "input"
        return False
    if (row, column) == (5, 4):
        if query_buffer and current_frame_looks_like_dictionary_input():
            last_submitted_query = query_buffer
            query_tracker_pending_index_char = ""
            query_tracker_mode = "result"
        elif not query_buffer:
            query_tracker_mode = "input"
        return False
    if (row, column) == (3, 6):
        last_speech_query = last_submitted_query or query_buffer
        return True
    char = KEY_MATRIX_QUERY_CHARS.get((row, column))
    input_screen = bool(char) and current_frame_looks_like_dictionary_input()
    if char and not input_screen and current_frame_looks_like_dictionary_index_list():
        # The first letter also wakes the dictionary task.  Defer accounting
        # until a later key sees the edit field; retries of that wake key must
        # not manufacture a submitted one-letter query in diagnostics.
        query_tracker_pending_index_char = char
        query_tracker_mode = "index"
        return False
    if (
        char
        and not input_screen
        and (row, column) in KEY_MATRIX_DICTIONARY_LAUNCHERS
    ):
        query_tracker_mode = "menu"
        return False
    if char and len(query_buffer) < 32:
        if not input_screen:
            return False
        query_tracker_mode = "input"
        if query_tracker_pending_index_char and not query_buffer:
            query_buffer += query_tracker_pending_index_char
        query_tracker_pending_index_char = ""
        query_buffer += char
        last_submitted_query = ""
        last_speech_query = ""
    return False


def update_query_tracker_from_key(row, column):
    with query_tracker_lock:
        return update_query_tracker_key_locked(row, column)


def parse_matrix_token(token):
    parts = str(token or "").split(":")
    if len(parts) != 2:
        return None
    try:
        row = int(parts[0])
        column = int(parts[1])
    except ValueError:
        return None
    if 0 <= row <= 7 and 0 <= column <= 7:
        return row, column
    return None


def update_query_tracker_from_input_text(text):
    global query_tracker_active_matrices
    text = str(text or "")
    raw_matrices = set()
    saw_raw_matrix = False
    edge_keys = []
    for token in str(text or "").split():
        if not token.startswith("key:"):
            matrix = parse_matrix_token(token)
            if matrix is not None:
                saw_raw_matrix = True
                raw_matrices.add(matrix)
            continue
        parts = token.split(":")
        if len(parts) < 5:
            continue
        try:
            row = int(parts[2])
            column = int(parts[3])
        except ValueError:
            continue
        if 0 <= row <= 7 and 0 <= column <= 7:
            edge_keys.append((row, column))
    speech_triggered = False
    with query_tracker_lock:
        for row, column in edge_keys:
            speech_triggered = update_query_tracker_key_locked(row, column) or speech_triggered
        if saw_raw_matrix:
            # Browser key presses contain both a scan-confirmed edge token and
            # the currently held matrix level.  Count that physical transition
            # once; otherwise diagnostics duplicate every typed character.
            edge_key_set = set(edge_keys)
            for row, column in sorted(raw_matrices - query_tracker_active_matrices - edge_key_set):
                speech_triggered = update_query_tracker_key_locked(row, column) or speech_triggered
            query_tracker_active_matrices = raw_matrices
        elif not text.strip():
            query_tracker_active_matrices = set()
    return speech_triggered


def record_speech_key_audio_requested():
    query = current_speech_query()
    now_us = time.time_ns() // 1000
    with audio_host_playback_lock:
        audio_host_playback_metrics["requestCount"] += 1
        audio_host_playback_metrics["lastRequestQuery"] = query
        audio_host_playback_metrics["lastRequestSource"] = "speech-key-vs1003-requested"
        audio_host_playback_metrics["lastRequestUs"] = now_us
        audio_host_playback_metrics["lastError"] = ""


def record_placeholder_wav_suppressed(query, generation, kind):
    with audio_host_playback_lock:
        audio_host_playback_metrics["generation"] = int(generation)
        audio_host_playback_metrics["kind"] = int(kind)
        audio_host_playback_metrics["placeholderSuppressCount"] += 1
        audio_host_playback_metrics["lastPlaceholderSuppressUs"] = time.time_ns() // 1000
        audio_host_playback_metrics["lastPlaceholderQuery"] = query
        audio_host_playback_metrics["lastError"] = "placeholder WAV suppressed"


def record_audio_control_chunk_suppressed(generation, kind, payload_len):
    with audio_host_playback_lock:
        audio_host_playback_metrics["generation"] = int(generation)
        audio_host_playback_metrics["kind"] = int(kind)
        audio_host_playback_metrics["headHex"] = "00" if payload_len == 1 else ""
        audio_host_playback_metrics["lastError"] = f"silent {payload_len}B VS1003 control chunk suppressed"


def note_audio_host_playback_error(error):
    with audio_host_playback_lock:
        audio_host_playback_metrics["lastError"] = str(error)


def play_audio_host_snapshot(token):
    global audio_host_playback_buffer
    with audio_host_playback_lock:
        if token != audio_host_playback_token:
            return
        generation = int(audio_host_playback_generation)
        kind = int(audio_host_playback_kind)
        data = bytes(audio_host_playback_buffer)
        audio_host_playback_buffer = bytearray()
        audio_host_playback_metrics["generation"] = generation
        audio_host_playback_metrics["kind"] = kind
        audio_host_playback_metrics["pendingBytes"] = 0
        audio_host_playback_metrics["headHex"] = data[:64].hex(" ")
        audio_host_playback_metrics["riffOffset"] = data.find(b"RIFF")
        audio_host_playback_metrics["waveOffset"] = data.find(b"WAVE")
    if kind != 2:
        return
    wav_data = playable_wav_bytes(data)
    if not wav_data:
        note_audio_host_playback_error("host playback skipped non-WAV stream")
        return
    if looks_like_placeholder_beep_wav(wav_data):
        query = current_speech_query()
        record_placeholder_wav_suppressed(query, generation, kind)
        return
    if winsound is None:
        note_audio_host_playback_error("winsound unavailable")
        return

    def worker():
        try:
            winsound.PlaySound(wav_data, winsound.SND_MEMORY)
        except Exception as exc:
            note_audio_host_playback_error(exc)
            return
        with audio_host_playback_lock:
            audio_host_playback_metrics["generation"] = generation
            audio_host_playback_metrics["kind"] = kind
            audio_host_playback_metrics["lastBytes"] = len(wav_data)
            audio_host_playback_metrics["playCount"] += 1
            audio_host_playback_metrics["lastPlayUs"] = time.time_ns() // 1000
            audio_host_playback_metrics["lastError"] = ""

    thread = threading.Thread(target=worker, name="vs1003-wav-playback", daemon=True)
    thread.start()


def schedule_audio_host_playback(generation, kind, payload):
    global audio_host_playback_timer
    global audio_host_playback_generation, audio_host_playback_kind, audio_host_playback_token
    global audio_host_playback_buffer
    if payload_is_small_all_zero_audio_control(payload):
        record_audio_control_chunk_suppressed(generation, kind, len(payload))
        return
    if not HOST_VS1003_STREAM_PLAYBACK_ENABLED:
        with audio_host_playback_lock:
            audio_host_playback_metrics["enabled"] = False
            audio_host_playback_metrics["generation"] = int(generation)
            audio_host_playback_metrics["kind"] = int(kind)
            audio_host_playback_metrics["pendingBytes"] = 0
            audio_host_playback_metrics["headHex"] = bytes(payload[:64]).hex(" ")
            audio_host_playback_metrics["riffOffset"] = payload.find(b"RIFF")
            audio_host_playback_metrics["waveOffset"] = payload.find(b"WAVE")
            audio_host_playback_metrics["lastError"] = "VS1003 stream host playback disabled"
        return
    if winsound is None and os.name != "nt":
        return
    with audio_host_playback_lock:
        if generation != audio_host_playback_generation:
            audio_host_playback_buffer = bytearray()
            audio_host_playback_generation = int(generation)
            audio_host_playback_kind = 0
        if kind:
            audio_host_playback_kind = int(kind)
        audio_host_playback_buffer.extend(payload)
        audio_host_playback_token += 1
        token = audio_host_playback_token
        pending = len(audio_host_playback_buffer)
        audio_host_playback_metrics["enabled"] = True
        audio_host_playback_metrics["generation"] = int(generation)
        audio_host_playback_metrics["kind"] = int(audio_host_playback_kind)
        audio_host_playback_metrics["pendingBytes"] = pending
        audio_host_playback_metrics["headHex"] = audio_host_playback_buffer[:64].hex(" ")
        audio_host_playback_metrics["riffOffset"] = audio_host_playback_buffer.find(b"RIFF")
        audio_host_playback_metrics["waveOffset"] = audio_host_playback_buffer.find(b"WAVE")
        audio_host_playback_metrics["lastError"] = ""
        if audio_host_playback_timer is not None:
            audio_host_playback_timer.cancel()
        expected = wav_expected_size(audio_host_playback_buffer)
        delay = 0.03 if audio_host_playback_kind == 2 and expected and pending >= expected else 0.75
        audio_host_playback_timer = threading.Timer(delay, play_audio_host_snapshot, args=(token,))
        audio_host_playback_timer.daemon = True
        audio_host_playback_timer.start()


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


def write_json_response(handler, status, payload):
    body = (json.dumps(payload, ensure_ascii=False, separators=(",", ":")) + "\n").encode("utf-8")
    handler.send_response(status)
    handler.send_header("Content-Type", "application/json; charset=utf-8")
    handler.send_header("Cache-Control", "no-store")
    handler.send_header("Content-Length", str(len(body)))
    handler.end_headers()
    handler.wfile.write(body)


def write_redirect_response(handler, location):
    handler.send_response(302)
    handler.send_header("Location", location)
    handler.send_header("Content-Type", "text/plain; charset=utf-8")
    handler.send_header("Cache-Control", "no-store")
    handler.send_header("Content-Length", "0")
    handler.end_headers()


def update_preview_session(session_id, action):
    global preview_session_id, preview_session_last_seen_us
    session_id = str(session_id or "").strip()
    if not re.fullmatch(r"[A-Za-z0-9_-]{8,96}", session_id):
        return 400, {"ok": False, "error": "invalid preview session id"}
    now_us = time.time_ns() // 1000
    with preview_session_lock:
        if preview_session_id and now_us - preview_session_last_seen_us > PREVIEW_SESSION_LEASE_US:
            preview_session_id = ""
            preview_session_last_seen_us = 0
        if action == "claim":
            if preview_session_id and preview_session_id != session_id:
                return 409, {"ok": False, "busy": True, "error": "another preview page is already active"}
            preview_session_id = session_id
            preview_session_last_seen_us = now_us
            return 200, {"ok": True, "leaseMs": PREVIEW_SESSION_LEASE_US // 1000}
        if action == "heartbeat":
            if preview_session_id != session_id:
                return 409, {"ok": False, "busy": True, "error": "preview session is no longer active"}
            preview_session_last_seen_us = now_us
            return 200, {"ok": True, "leaseMs": PREVIEW_SESSION_LEASE_US // 1000}
        if action == "release":
            if preview_session_id == session_id:
                preview_session_id = ""
                preview_session_last_seen_us = 0
            return 200, {"ok": True}
    return 400, {"ok": False, "error": "unsupported preview session action"}


def normalize_fat16_path(path):
    parts = []
    for part in str(path or "/").replace("\\", "/").split("/"):
        if not part or part == ".":
            continue
        if part == "..":
            if parts:
                parts.pop()
            continue
        if "\x00" in part:
            raise FatError("path contains a null byte")
        parts.append(part)
    return "/" + "/".join(parts)


def fat16_volume(force=False):
    signature = (NAND.stat().st_mtime_ns, NAND.stat().st_size)
    if not force and fat16_cache["signature"] == signature and fat16_cache["volume"] is not None:
        return fat16_cache["volume"]
    volume = Fat16Volume(SamsungFtlNand(NAND), DEFAULT_BOOT_OFFSET)
    fat16_cache["signature"] = signature
    fat16_cache["volume"] = volume
    return volume


def invalidate_fat16_cache():
    fat16_cache["signature"] = None
    fat16_cache["volume"] = None


def fat16_list_payload(path):
    path = normalize_fat16_path(path)
    with fat16_lock:
        volume = fat16_volume()
        entries = volume.list_directory(path)
        info = volume.info()
    if path.casefold() == TRASH_DIRECTORY.casefold():
        trash_index = load_trash_index()
        for entry in entries:
            metadata = trash_index.get(normalize_fat16_path(entry["path"]).casefold())
            if metadata:
                entry["originalPath"] = metadata.get("originalPath", "")
                entry["deletedUs"] = metadata.get("deletedUs", 0)
    return {
        "ok": True,
        "path": path,
        "entries": entries,
        "capacity": {
            "bytes": info["clusters"] * info["clusterBytes"],
            "freeBytes": info["freeBytes"],
            "usedBytes": info["clusters"] * info["clusterBytes"] - info["freeBytes"],
            "clusterBytes": info["clusterBytes"],
        },
        "writable": not NAND_READ_ONLY,
    }


def fat16_read_file(path):
    path = normalize_fat16_path(path)
    with fat16_lock:
        payload = fat16_volume().read_file(path)
    return path, payload


def load_trash_index():
    with trash_index_lock:
        try:
            payload = json.loads(TRASH_INDEX.read_text(encoding="utf-8"))
            return payload if isinstance(payload, dict) else {}
        except (OSError, UnicodeError, json.JSONDecodeError):
            return {}


def save_trash_index(index):
    with trash_index_lock:
        TRASH_INDEX.parent.mkdir(parents=True, exist_ok=True)
        temporary = TRASH_INDEX.with_suffix(".tmp")
        temporary.write_text(json.dumps(index, ensure_ascii=False, indent=2), encoding="utf-8")
        os.replace(temporary, TRASH_INDEX)


def unique_fat16_destination(volume, directory, name):
    stem, extension = os.path.splitext(name)
    candidate = name
    counter = 1
    while True:
        try:
            volume.resolve_record(f"{directory}/{candidate}")
        except FatError:
            return normalize_fat16_path(f"{directory}/{candidate}")
        candidate = f"{stem} ({counter}){extension}"
        counter += 1


def move_to_trash(path):
    path = normalize_fat16_path(path)
    if path == "/" or path.casefold() == TRASH_DIRECTORY.casefold():
        raise FatError("this path cannot be moved to the recycle bin")

    def operation(volume):
        try:
            volume.resolve_directory(TRASH_DIRECTORY)
        except FatError:
            volume.create_directory(TRASH_DIRECTORY)
        name = path.rsplit("/", 1)[-1]
        destination = unique_fat16_destination(volume, TRASH_DIRECTORY, name)
        result = volume.move(path, destination)
        return {**result, "trashed": True, "originalPath": path}

    payload = mutate_fat16(operation)
    destination = payload["result"]["destination"]
    index = load_trash_index()
    index[destination.casefold()] = {
        "trashPath": destination,
        "originalPath": path,
        "deletedUs": time.time_ns() // 1000,
    }
    save_trash_index(index)
    return payload


def restore_from_trash(path):
    path = normalize_fat16_path(path)
    index = load_trash_index()
    record = index.get(path.casefold())
    if not record:
        raise FatError("recycle-bin origin metadata was not found")
    original = normalize_fat16_path(record["originalPath"])
    payload = mutate_fat16(lambda volume: volume.move(path, original))
    index.pop(path.casefold(), None)
    save_trash_index(index)
    payload["result"]["restored"] = True
    return payload


def mutate_fat16(operation):
    if NAND_READ_ONLY:
        raise FatError("runtime NAND is read-only")
    started = time.monotonic()
    restarted = False
    pid = None
    transaction_id = f"{time.time_ns():x}"
    backup_path = STAGE_DIR / f"fat16-transaction-{transaction_id}.bak"
    with fat16_lock:
        with process_lock:
            was_running = process is not None and process.poll() is None
            if was_running:
                stop_emulator()
            try:
                shutil.copyfile(NAND, backup_path)
                volume = fat16_volume(force=True)
                result = operation(volume)
                invalidate_fat16_cache()
                backup_path.unlink(missing_ok=True)
            except Exception:
                invalidate_fat16_cache()
                if backup_path.exists():
                    os.replace(backup_path, NAND)
                raise
            finally:
                backup_path.unlink(missing_ok=True)
                if was_running:
                    start_emulator()
                    restarted = True
                    pid = process.pid
    return {
        "ok": True,
        "result": result,
        "restarted": restarted,
        "pid": pid,
        "transactionId": transaction_id,
        "rolledBack": False,
        "elapsedMs": round((time.monotonic() - started) * 1000.0, 3),
    }


def read_request_body(handler, maximum):
    try:
        length = int(handler.headers.get("Content-Length", "0"))
    except ValueError as exc:
        raise FatError("invalid Content-Length") from exc
    if length < 0 or length > maximum:
        raise FatError(f"request body exceeds {maximum} bytes")
    payload = handler.rfile.read(length)
    if len(payload) != length:
        raise FatError("request body ended early")
    return payload


def read_form_fields(handler, maximum=64 * 1024):
    payload = read_request_body(handler, maximum)
    return urllib.parse.parse_qs(payload.decode("utf-8", "strict"), keep_blank_values=True)


def read_batch_upload(handler):
    payload = read_request_body(handler, FAT16_MAX_UPLOAD_BYTES + 1024 * 1024)
    if len(payload) < 4:
        raise FatError("batch upload header is missing")
    header_size = struct.unpack_from("<I", payload, 0)[0]
    if header_size == 0 or header_size > 1024 * 1024 or 4 + header_size > len(payload):
        raise FatError("batch upload header is invalid")
    try:
        header = json.loads(payload[4:4 + header_size].decode("utf-8", "strict"))
    except (UnicodeError, json.JSONDecodeError) as exc:
        raise FatError("batch upload manifest is invalid") from exc
    files = header.get("files") if isinstance(header, dict) else None
    directory = normalize_fat16_path(header.get("directory", "/")) if isinstance(header, dict) else "/"
    if not isinstance(files, list) or not files or len(files) > FAT16_MAX_BATCH_FILES:
        raise FatError(f"batch upload requires 1 to {FAT16_MAX_BATCH_FILES} files")
    position = 4 + header_size
    result = []
    for item in files:
        if not isinstance(item, dict):
            raise FatError("batch upload file entry is invalid")
        name = str(item.get("name", "")).strip()
        size = int(item.get("size", -1))
        if not name or any(ch in name for ch in "/\\") or size < 0 or position + size > len(payload):
            raise FatError("batch upload filename or size is invalid")
        result.append((name, payload[position:position + size]))
        position += size
    if position != len(payload):
        raise FatError("batch upload contains trailing bytes")
    return directory, result


def write_fat16_error(handler, exc):
    status = 409 if NAND_READ_ONLY else 400
    if isinstance(exc, FileNotFoundError):
        status = 404
    write_json_response(handler, status, {"ok": False, "error": str(exc)})


def status_js_is_complete(data):
    stripped = data.strip()
    return data.startswith(b"window.C33EMU_STATUS =") and stripped.endswith(b"};")


def read_status_js_stable():
    global status_js_cache
    last_exc = None
    for _ in range(5):
        try:
            data = STATUS_JS.read_bytes()
        except OSError as exc:
            last_exc = exc
            time.sleep(0.005)
            continue
        if status_js_is_complete(data):
            status_js_cache = data
            return data
        time.sleep(0.005)
    if status_js_cache:
        return status_js_cache
    if last_exc is not None:
        raise last_exc
    raise OSError("status file is incomplete")


def bmp_is_complete(data):
    if len(data) < 54 or data[:2] != b"BM":
        return False
    declared_size = int.from_bytes(data[2:6], "little")
    pixel_offset = int.from_bytes(data[10:14], "little")
    if pixel_offset < 54 or pixel_offset > len(data):
        return False
    return declared_size == 0 or len(data) >= declared_size


def read_lcdc_frame_cached():
    global frame_cache
    last_exc = None
    for _ in range(5):
        try:
            stat = LIVE_LCDC_BMP.stat()
            with frame_cache_lock:
                if (
                    frame_cache["data"]
                    and frame_cache["mtime_ns"] == stat.st_mtime_ns
                    and frame_cache["size"] == stat.st_size
                ):
                    return frame_cache["data"], True
            data = LIVE_LCDC_BMP.read_bytes()
        except OSError as exc:
            last_exc = exc
            time.sleep(0.005)
            continue
        if bmp_is_complete(data):
            with frame_cache_lock:
                frame_cache = {
                    "mtime_ns": stat.st_mtime_ns,
                    "size": stat.st_size,
                    "data": data,
                }
            return data, False
        time.sleep(0.005)
    with frame_cache_lock:
        if frame_cache["data"]:
            return frame_cache["data"], True
    if last_exc is not None:
        raise last_exc
    raise OSError("LCDC frame is incomplete")


def read_exact(stream, size):
    chunks = []
    remaining = size
    while remaining > 0:
        chunk = stream.read(remaining)
        if not chunk:
            return None
        chunks.append(chunk)
        remaining -= len(chunk)
    return b"".join(chunks)


STDOUT_STREAM_MAGICS = (b"C3RF", b"C3P2", b"C3AU")


def read_stdout_stream_magic(stream):
    magic = read_exact(stream, 4)
    if magic is None:
        return None
    if magic in STDOUT_STREAM_MAGICS:
        return magic

    window = bytearray(magic)
    skipped = len(window)
    while True:
        byte = stream.read(1)
        if not byte:
            return None
        skipped += 1
        del window[0]
        window.extend(byte)
        current = bytes(window)
        if current in STDOUT_STREAM_MAGICS:
            message = f"resynced stdout stream after {skipped} stray bytes"
            with raw_frame_cache_lock:
                raw_frame_cache["last_error"] = message
            with audio_stream_condition:
                audio_stream_cache["last_error"] = message
                audio_stream_condition.notify_all()
            return current


def stdout_stream_reader(proc):
    global raw_frame_cache, audio_stream_cache, audio_capture_count
    stream = proc.stdout
    if stream is None:
        return
    while True:
        magic = read_stdout_stream_magic(stream)
        if magic is None:
            return
        header_rest = read_exact(stream, 16)
        if header_rest is None:
            return
        if magic in (b"C3RF", b"C3P2"):
            width, height, frame, payload_len = struct.unpack("<HHQI", header_rest)
            frame_format = "gray2" if magic == b"C3P2" else "rgb24"
            expected_len = (width * height + 3) // 4 if frame_format == "gray2" else width * height * 3
            if width == 0 or height == 0 or payload_len != expected_len or payload_len > 8 * 1024 * 1024:
                with raw_frame_cache_lock:
                    raw_frame_cache["last_error"] = "bad raw frame size"
                return
            payload = read_exact(stream, payload_len)
            if payload is None:
                return
            with raw_frame_condition:
                generation = int(raw_frame_cache.get("generation") or 0)
                websocket_payload = struct.pack("<HHQII", width, height, frame, generation, len(payload)) + payload
                websocket_message = websocket_binary_message(websocket_payload)
                received_us = time.time_ns() // 1000
                previous_received_us = int(raw_frame_cache.get("received_us") or 0)
                gap_us = received_us - previous_received_us if previous_received_us else 0
                gap_count = int(raw_frame_cache.get("receive_gap_count") or 0)
                avg_gap_us = float(raw_frame_cache.get("avg_receive_gap_us") or 0.0)
                max_gap_us = int(raw_frame_cache.get("max_receive_gap_us") or 0)
                late_count = int(raw_frame_cache.get("late_receive_count") or 0)
                if gap_us > 0:
                    gap_count += 1
                    avg_gap_us += (gap_us - avg_gap_us) / gap_count
                    max_gap_us = max(max_gap_us, gap_us)
                    if gap_us > FRAME_GAP_JANK_US:
                        late_count += 1
                raw_frame_cache = {
                    "format": frame_format,
                    "width": width,
                    "height": height,
                    "frame": frame,
                    "generation": generation,
                    "received_us": received_us,
                    "receive_gap_count": gap_count,
                    "last_receive_gap_us": gap_us,
                    "avg_receive_gap_us": avg_gap_us,
                    "max_receive_gap_us": max_gap_us,
                    "late_receive_count": late_count,
                    "data": payload,
                    "websocket_message": websocket_message,
                    "count": raw_frame_cache["count"] + 1,
                    "last_error": "",
                }
                raw_frame_condition.notify_all()
            continue
        if magic == b"C3AU":
            generation, kind, payload_len = struct.unpack("<QII", header_rest)
            if payload_len == 0 or payload_len > 1024 * 1024:
                with audio_stream_condition:
                    audio_stream_cache["last_error"] = "bad VS1003 audio chunk size"
                    audio_stream_condition.notify_all()
                return
            payload = read_exact(stream, payload_len)
            if payload is None:
                return
            if VS1003_AUDIO_CAPTURE_DIR:
                try:
                    capture_dir = Path(VS1003_AUDIO_CAPTURE_DIR)
                    capture_dir.mkdir(parents=True, exist_ok=True)
                    with audio_capture_lock:
                        audio_capture_count += 1
                        capture_index = audio_capture_count
                    capture_path = capture_dir / (
                        f"{capture_index:05d}_gen{int(generation)}_kind{int(kind)}_{int(payload_len)}.bin"
                    )
                    capture_path.write_bytes(payload)
                except OSError:
                    pass
            publish_payloads = browser_audio_payloads_to_publish(generation, kind, payload)
            for publish_generation, publish_kind, publish_payload in publish_payloads:
                with audio_stream_condition:
                    total_bytes = int(audio_stream_cache.get("total_bytes") or 0) + len(publish_payload)
                    websocket_payload = (
                        struct.pack("<QII", publish_generation, publish_kind, len(publish_payload)) + publish_payload
                    )
                    websocket_message = websocket_binary_message(websocket_payload)
                    audio_stream_cache = {
                        "generation": publish_generation,
                        "kind": publish_kind,
                        "bytes": len(publish_payload),
                        "total_bytes": total_bytes,
                        "received_us": time.time_ns() // 1000,
                        "data": publish_payload,
                        "websocket_message": websocket_message,
                        "count": audio_stream_cache["count"] + 1,
                        "last_error": "",
                    }
                    audio_stream_condition.notify_all()
                schedule_audio_host_playback(publish_generation, publish_kind, publish_payload)
            continue
        with raw_frame_cache_lock:
            raw_frame_cache["last_error"] = "bad stdout stream magic"
        with audio_stream_condition:
            audio_stream_cache["last_error"] = "bad stdout stream magic"
            audio_stream_condition.notify_all()
        return


def raw_frame_reader(proc):
    # The emulator runs above-normal to maintain real-time peripheral clocks;
    # give its pipe consumer matching scheduling weight so a busy desktop
    # cannot turn a 4 KiB Windows pipe into a feedback stall.
    set_current_thread_priority(2)  # THREAD_PRIORITY_HIGHEST
    stdout_stream_reader(proc)


def reset_preview_runtime_state():
    global frame_cache, raw_frame_cache, audio_stream_cache, status_js_cache
    global input_event_count, user_input_event_count, last_input_time, last_input_body, last_input_client_us, last_input_server_us
    global stdin_input_write_count, last_stdin_input_error
    with frame_cache_lock:
        frame_cache = {
            "mtime_ns": 0,
            "size": 0,
            "data": b"",
        }
    with raw_frame_condition:
        next_generation = int(raw_frame_cache.get("generation") or 0) + 1
        raw_frame_cache = {
            "format": "rgb24",
            "width": 0,
            "height": 0,
            "frame": 0,
            "generation": next_generation,
            "received_us": 0,
            "receive_gap_count": 0,
            "last_receive_gap_us": 0,
            "avg_receive_gap_us": 0.0,
            "max_receive_gap_us": 0,
            "late_receive_count": 0,
            "data": b"",
            "websocket_message": b"",
            "count": 0,
            "last_error": "",
        }
        raw_frame_ws_metrics["sendCount"] = 0
        raw_frame_ws_metrics["skipCount"] = 0
        raw_frame_ws_metrics["lastFrame"] = 0
        raw_frame_ws_metrics["lastCount"] = 0
        raw_frame_ws_metrics["lastSendUs"] = 0
        raw_frame_ws_metrics["lastFrameSendUs"] = 0
        raw_frame_ws_metrics["sendGapCount"] = 0
        raw_frame_ws_metrics["lastSendGapUs"] = 0
        raw_frame_ws_metrics["avgSendGapUs"] = 0.0
        raw_frame_ws_metrics["maxSendGapUs"] = 0
        raw_frame_ws_metrics["lateSendCount"] = 0
        raw_frame_ws_metrics["slowClientCloseCount"] = 0
        raw_frame_ws_metrics["lastSlowClientCloseUs"] = 0
        raw_frame_ws_metrics["lastError"] = ""
        raw_frame_condition.notify_all()
    with audio_stream_condition:
        audio_stream_cache = {
            "generation": 0,
            "kind": 0,
            "bytes": 0,
            "total_bytes": 0,
            "received_us": 0,
            "data": b"",
            "websocket_message": b"",
            "count": 0,
            "last_error": "",
        }
        audio_ws_metrics["sendCount"] = 0
        audio_ws_metrics["skipCount"] = 0
        audio_ws_metrics["lastGeneration"] = 0
        audio_ws_metrics["lastKind"] = 0
        audio_ws_metrics["lastBytes"] = 0
        audio_ws_metrics["totalBytes"] = 0
        audio_ws_metrics["lastSendUs"] = 0
        audio_ws_metrics["lastError"] = ""
        audio_stream_condition.notify_all()
    reset_audio_browser_filter()
    global audio_host_playback_timer, audio_host_playback_generation, audio_host_playback_kind
    global audio_host_playback_token, audio_host_playback_buffer
    with audio_host_playback_lock:
        if audio_host_playback_timer is not None:
            audio_host_playback_timer.cancel()
            audio_host_playback_timer = None
        audio_host_playback_generation = 0
        audio_host_playback_kind = 0
        audio_host_playback_token += 1
        audio_host_playback_buffer = bytearray()
        audio_host_playback_metrics["enabled"] = HOST_VS1003_STREAM_PLAYBACK_ENABLED and (
            winsound is not None or os.name == "nt"
        )
        audio_host_playback_metrics["generation"] = 0
        audio_host_playback_metrics["kind"] = 0
        audio_host_playback_metrics["pendingBytes"] = 0
        audio_host_playback_metrics["lastBytes"] = 0
        audio_host_playback_metrics["playCount"] = 0
        audio_host_playback_metrics["lastPlayUs"] = 0
        audio_host_playback_metrics["requestCount"] = 0
        audio_host_playback_metrics["lastRequestUs"] = 0
        audio_host_playback_metrics["lastRequestQuery"] = ""
        audio_host_playback_metrics["lastRequestSource"] = ""
        audio_host_playback_metrics["placeholderSuppressCount"] = 0
        audio_host_playback_metrics["lastPlaceholderSuppressUs"] = 0
        audio_host_playback_metrics["lastPlaceholderQuery"] = ""
        audio_host_playback_metrics["headHex"] = ""
        audio_host_playback_metrics["riffOffset"] = -1
        audio_host_playback_metrics["waveOffset"] = -1
        audio_host_playback_metrics["lastError"] = (
            "" if HOST_VS1003_STREAM_PLAYBACK_ENABLED and (winsound is not None or os.name == "nt")
            else "VS1003 stream host playback disabled"
        )
    global query_buffer, last_submitted_query, last_speech_query, query_tracker_mode
    global query_tracker_pending_index_char, query_tracker_active_matrices
    with query_tracker_lock:
        query_buffer = ""
        last_submitted_query = ""
        last_speech_query = ""
        query_tracker_mode = "menu"
        query_tracker_pending_index_char = ""
        query_tracker_active_matrices = set()
    with input_ws_lock:
        input_ws_metrics["receiveCount"] = 0
        input_ws_metrics["lastReceiveUs"] = 0
        input_ws_metrics["releaseOnCloseCount"] = 0
        input_ws_metrics["lastReleaseOnCloseUs"] = 0
        input_ws_metrics["lastError"] = ""
    status_js_cache = b""
    input_event_count = 0
    user_input_event_count = 0
    last_input_time = 0.0
    last_input_body = ""
    last_input_client_us = 0
    last_input_server_us = 0
    stdin_input_write_count = 0
    last_stdin_input_error = ""
    reset_boot_prompt_auto_clear_metrics(next_generation)


def read_raw_frame_cached():
    with raw_frame_cache_lock:
        data = raw_frame_cache["data"]
        if not data:
            error = raw_frame_cache["last_error"] or "raw frame unavailable"
            raise OSError(error)
        return {
            "format": raw_frame_cache.get("format", "rgb24"),
            "width": raw_frame_cache["width"],
            "height": raw_frame_cache["height"],
            "frame": raw_frame_cache["frame"],
            "generation": raw_frame_cache["generation"],
            "received_us": raw_frame_cache["received_us"],
            "count": raw_frame_cache["count"],
            "data": data,
        }


PACKED_2BPP_RGB_LUT = tuple(
    bytes(
        channel
        for shift in (6, 4, 2, 0)
        for channel in (((value >> shift) & 0x03) * 85,) * 3
    )
    for value in range(256)
)


def packed_2bpp_to_rgb(data, width, height):
    pixel_count = int(width) * int(height)
    expected = (pixel_count + 3) // 4
    if len(data) != expected:
        raise OSError("packed 2bpp frame has an invalid size")
    # Convert one packed byte (four pixels) at a time through immutable lookup
    # blocks. The former per-pixel Python loop held the GIL for roughly 15 ms
    # per HTTP probe, starving the stdout reader and feeding visible frame
    # jitter back into an otherwise 60 Hz emulator.
    rgb = b"".join(PACKED_2BPP_RGB_LUT[value] for value in data)
    return rgb[:pixel_count * 3]


def raw_frame_as_rgb(frame):
    if frame.get("format") == "gray2":
        converted = dict(frame)
        converted["format"] = "rgb24"
        converted["data"] = packed_2bpp_to_rgb(frame["data"], frame["width"], frame["height"])
        return converted
    return frame


def websocket_accept_key(client_key):
    guid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
    digest = hashlib.sha1((client_key + guid).encode("ascii")).digest()
    return base64.b64encode(digest).decode("ascii")


def websocket_binary_message(payload):
    length = len(payload)
    if length < 126:
        header = bytes((0x82, length))
    elif length <= 0xffff:
        header = bytes((0x82, 126)) + struct.pack("!H", length)
    else:
        header = bytes((0x82, 127)) + struct.pack("!Q", length)
    return header + payload


def tune_low_latency_socket(sock):
    try:
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    except (AttributeError, OSError):
        pass


def write_websocket_control(sock, opcode, payload=b""):
    payload = bytes(payload[:125])
    sock.sendall(bytes((0x80 | (opcode & 0x0f), len(payload))) + payload)


def read_socket_exact(sock, length):
    chunks = []
    remaining = length
    while remaining > 0:
        chunk = sock.recv(remaining)
        if not chunk:
            raise ConnectionError("websocket closed")
        chunks.append(chunk)
        remaining -= len(chunk)
    return b"".join(chunks)


def read_websocket_frame(sock, max_payload=4096):
    header = read_socket_exact(sock, 2)
    first, second = header[0], header[1]
    opcode = first & 0x0f
    masked = bool(second & 0x80)
    length = second & 0x7f
    if length == 126:
        length = struct.unpack("!H", read_socket_exact(sock, 2))[0]
    elif length == 127:
        length = struct.unpack("!Q", read_socket_exact(sock, 8))[0]
    if length > max_payload:
        raise ValueError("websocket payload is too large")
    mask = read_socket_exact(sock, 4) if masked else b""
    payload = read_socket_exact(sock, length) if length else b""
    if masked and payload:
        payload = bytes(value ^ mask[index % 4] for index, value in enumerate(payload))
    return opcode, payload


def note_raw_frame_ws_client(delta):
    with raw_frame_condition:
        previous_clients = int(raw_frame_ws_metrics.get("clients") or 0)
        raw_frame_ws_metrics["clients"] = max(0, previous_clients + delta)
        if delta > 0 and previous_clients == 0:
            raw_frame_ws_metrics["lastFrameSendUs"] = 0


def note_raw_frame_ws_send(frame=0, count=0, skipped=0, error=""):
    with raw_frame_condition:
        if error:
            raw_frame_ws_metrics["lastError"] = error
            return
        now_us = time.time_ns() // 1000
        frame_count = int(count)
        previous_count = int(raw_frame_ws_metrics.get("lastCount") or 0)
        previous_frame_send_us = int(raw_frame_ws_metrics.get("lastFrameSendUs") or 0)
        if frame_count > previous_count:
            gap_us = now_us - previous_frame_send_us if previous_frame_send_us else 0
            if gap_us > 0:
                gap_count = int(raw_frame_ws_metrics.get("sendGapCount") or 0) + 1
                avg_gap_us = float(raw_frame_ws_metrics.get("avgSendGapUs") or 0.0)
                avg_gap_us += (gap_us - avg_gap_us) / gap_count
                raw_frame_ws_metrics["sendGapCount"] = gap_count
                raw_frame_ws_metrics["lastSendGapUs"] = gap_us
                raw_frame_ws_metrics["avgSendGapUs"] = avg_gap_us
                raw_frame_ws_metrics["maxSendGapUs"] = max(int(raw_frame_ws_metrics.get("maxSendGapUs") or 0), gap_us)
                if gap_us > FRAME_GAP_JANK_US:
                    raw_frame_ws_metrics["lateSendCount"] += 1
            raw_frame_ws_metrics["lastFrameSendUs"] = now_us
        raw_frame_ws_metrics["sendCount"] += 1
        raw_frame_ws_metrics["skipCount"] += max(0, int(skipped))
        raw_frame_ws_metrics["lastFrame"] = int(frame)
        raw_frame_ws_metrics["lastCount"] = max(previous_count, frame_count)
        raw_frame_ws_metrics["lastSendUs"] = now_us
        raw_frame_ws_metrics["lastError"] = ""


def note_raw_frame_ws_slow_client(error="slow raw frame websocket client"):
    with raw_frame_condition:
        raw_frame_ws_metrics["slowClientCloseCount"] += 1
        raw_frame_ws_metrics["lastSlowClientCloseUs"] = time.time_ns() // 1000
        raw_frame_ws_metrics["lastError"] = error


def note_audio_ws_client(delta):
    with audio_stream_condition:
        audio_ws_metrics["clients"] = max(0, audio_ws_metrics["clients"] + delta)


def note_audio_ws_send(generation=0, kind=0, byte_count=0, skipped=0, error=""):
    with audio_stream_condition:
        if error:
            audio_ws_metrics["lastError"] = error
            return
        audio_ws_metrics["sendCount"] += 1
        audio_ws_metrics["skipCount"] += max(0, int(skipped))
        audio_ws_metrics["lastGeneration"] = int(generation)
        audio_ws_metrics["lastKind"] = int(kind)
        audio_ws_metrics["lastBytes"] = int(byte_count)
        audio_ws_metrics["totalBytes"] += int(byte_count)
        audio_ws_metrics["lastSendUs"] = time.time_ns() // 1000
        audio_ws_metrics["lastError"] = ""


def note_input_ws_client(delta):
    with input_ws_lock:
        input_ws_metrics["clients"] = max(0, input_ws_metrics["clients"] + delta)


def note_input_ws_receive(error=""):
    with input_ws_lock:
        if error:
            input_ws_metrics["lastError"] = error
            return
        input_ws_metrics["receiveCount"] += 1
        input_ws_metrics["lastReceiveUs"] = time.time_ns() // 1000
        input_ws_metrics["lastError"] = ""


def note_input_ws_release_on_close():
    with input_ws_lock:
        input_ws_metrics["releaseOnCloseCount"] += 1
        input_ws_metrics["lastReleaseOnCloseUs"] = time.time_ns() // 1000
        input_ws_metrics["lastError"] = ""


def websocket_handshake(handler, note_error=None):
    if handler.headers.get("Upgrade", "").lower() != "websocket":
        write_text_response(handler, 400, "websocket upgrade required\n")
        return False
    client_key = handler.headers.get("Sec-WebSocket-Key", "")
    if not client_key:
        write_text_response(handler, 400, "missing Sec-WebSocket-Key\n")
        return False
    response = (
        "HTTP/1.1 101 Switching Protocols\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        f"Sec-WebSocket-Accept: {websocket_accept_key(client_key)}\r\n"
        "Cache-Control: no-store\r\n"
        "\r\n"
    ).encode("ascii")
    handler.close_connection = True
    try:
        tune_low_latency_socket(handler.request)
        handler.request.sendall(response)
        handler.request.settimeout(10.0)
        return True
    except OSError as exc:
        if note_error is not None:
            note_error(str(exc))
        return False


def serve_raw_frame_websocket(handler):
    set_current_thread_priority(1)  # THREAD_PRIORITY_ABOVE_NORMAL
    cfg = MODE_CONFIG[MODE]
    if not cfg["raw_frame_stdout"]:
        write_text_response(handler, 503, "raw frame websocket is disabled in this mode\n")
        return
    if not websocket_handshake(handler, note_raw_frame_ws_send):
        return

    note_raw_frame_ws_client(1)
    handler.request.settimeout(RAW_FRAME_WS_SEND_TIMEOUT_S)
    last_count = 0
    last_generation = 0
    first_send = True
    try:
        while True:
            with raw_frame_condition:
                raw_frame_condition.wait_for(
                    lambda: (
                        raw_frame_cache["generation"] != last_generation
                        or raw_frame_cache["count"] > last_count
                        or bool(raw_frame_cache["last_error"])
                    ),
                    timeout=5.0,
                )
                if raw_frame_cache["last_error"]:
                    raise OSError(raw_frame_cache["last_error"])
                if raw_frame_cache["generation"] != last_generation:
                    last_generation = raw_frame_cache["generation"]
                    last_count = 0
                    first_send = True
                if not raw_frame_cache["data"] or raw_frame_cache["count"] <= last_count:
                    continue
                frame = {
                    "width": raw_frame_cache["width"],
                    "height": raw_frame_cache["height"],
                    "frame": raw_frame_cache["frame"],
                    "generation": raw_frame_cache["generation"],
                    "count": raw_frame_cache["count"],
                    "websocket_message": raw_frame_cache["websocket_message"],
                }
                skipped = 0 if first_send else max(0, raw_frame_cache["count"] - last_count - 1)
                last_count = raw_frame_cache["count"]
                first_send = False
            send_started_us = time.time_ns() // 1000
            handler.request.sendall(frame["websocket_message"])
            send_duration_us = time.time_ns() // 1000 - send_started_us
            note_raw_frame_ws_send(frame=frame["frame"], count=frame["count"], skipped=skipped)
            if send_duration_us > RAW_FRAME_WS_SLOW_SEND_US:
                note_raw_frame_ws_slow_client(f"slow send {send_duration_us}us")
                break
    except socket.timeout:
        note_raw_frame_ws_slow_client("send timeout")
    except (OSError, TimeoutError):
        pass
    finally:
        note_raw_frame_ws_client(-1)


def browser_audio_websocket_requested(path):
    parsed = urllib.parse.urlparse(path)
    values = urllib.parse.parse_qs(parsed.query).get("browserAudio", [])
    return any(str(value).strip().lower() in TRUE_ENV_VALUES for value in values)


def serve_audio_websocket(handler):
    cfg = MODE_CONFIG[MODE]
    if not cfg["raw_frame_stdout"]:
        write_text_response(handler, 503, "audio websocket is disabled in this mode\n")
        return
    if not VS1003_AUDIO_STDOUT_ENABLED:
        note_audio_ws_send(error="VS1003 audio stdout disabled")
        write_text_response(handler, 403, "VS1003 audio stdout is disabled by default\n")
        return
    if not (BROWSER_VS1003_AUDIO_ENABLED or browser_audio_websocket_requested(handler.path)):
        note_audio_ws_send(error="browser VS1003 audio disabled")
        write_text_response(handler, 403, "browser VS1003 audio is disabled by default\n")
        return
    if not websocket_handshake(handler, lambda error: note_audio_ws_send(error=error)):
        return

    note_audio_ws_client(1)
    handler.request.settimeout(RAW_FRAME_WS_SEND_TIMEOUT_S)
    reset_generation = time.time_ns() // 1000
    reset_payload = struct.pack("<QII", reset_generation, 0, 1) + b"\x00"
    try:
        handler.request.sendall(websocket_binary_message(reset_payload))
        note_audio_ws_send(reset_generation, 0, 1)
    except OSError:
        note_audio_ws_client(-1)
        return
    with audio_stream_condition:
        last_count = int(audio_stream_cache.get("count") or 0)
    first_send = True
    try:
        while True:
            with audio_stream_condition:
                has_update = audio_stream_condition.wait_for(
                    lambda: audio_stream_cache["count"] != last_count or bool(audio_stream_cache["last_error"]),
                    timeout=5.0,
                )
                if not has_update:
                    continue
                if audio_stream_cache["last_error"]:
                    raise OSError(audio_stream_cache["last_error"])
                if not audio_stream_cache["data"]:
                    if audio_stream_cache["count"] < last_count:
                        last_count = audio_stream_cache["count"]
                        first_send = True
                    continue
                chunk = {
                    "generation": audio_stream_cache["generation"],
                    "kind": audio_stream_cache["kind"],
                    "bytes": audio_stream_cache["bytes"],
                    "count": audio_stream_cache["count"],
                    "websocket_message": audio_stream_cache["websocket_message"],
                }
                skipped = 0 if first_send or audio_stream_cache["count"] < last_count else max(
                    0, audio_stream_cache["count"] - last_count - 1
                )
                last_count = audio_stream_cache["count"]
                first_send = False
                if not chunk["websocket_message"]:
                    continue
            handler.request.sendall(chunk["websocket_message"])
            note_audio_ws_send(
                generation=chunk["generation"],
                kind=chunk["kind"],
                byte_count=chunk["bytes"],
                skipped=skipped,
            )
    except socket.timeout:
        note_audio_ws_send(error="audio send timeout")
    except (OSError, TimeoutError):
        pass
    finally:
        note_audio_ws_client(-1)


def parse_client_input_us(headers):
    raw = headers.get("X-Dream-Input-Client-Us", "0")
    try:
        value = int(raw)
    except (TypeError, ValueError):
        return 0
    if value < 0:
        return 0
    return min(value, 9999999999999999999)


def record_input_event(body, client_us=0, server_us=0, internal=False):
    global input_event_count, user_input_event_count, last_input_time, last_input_body, last_input_client_us, last_input_server_us
    input_event_count += 1
    if not internal:
        user_input_event_count += 1
    last_input_time = time.monotonic()
    last_input_client_us = client_us
    last_input_server_us = server_us
    if isinstance(body, bytes):
        last_input_body = body.decode("ascii", "replace")[:160]
        body_text = body.decode("ascii", "replace")
    else:
        last_input_body = str(body)[:160]
        body_text = str(body)
    if not internal and update_query_tracker_from_input_text(body_text):
        record_speech_key_audio_requested()
    return input_event_count


def build_input_payload(raw_body, headers=None, client_us=None, server_us=None, internal=False):
    if isinstance(raw_body, str):
        raw_bytes = raw_body.encode("ascii", "replace")
        text = raw_body.strip()
    else:
        raw_bytes = raw_body
        text = raw_body.decode("ascii", "replace").strip()
    if client_us is None:
        client_us = parse_client_input_us(headers or {})
    if server_us is None:
        server_us = time.time_ns() // 1000
    event_id = record_input_event(raw_bytes, client_us, server_us, internal=internal)
    # Publish user intent before any synchronous boot-prompt handling. The
    # background auto-clear worker observes this counter and yields instead of
    # racing an application-launch key with a late automatic Exit/Enter key.
    if not internal:
        maybe_clear_9288t_boot_prompt_before_user_input(text)
    stamp = f"stamp:{event_id}:{client_us}:{server_us}"
    line = f"{stamp} {text}".strip()
    return (line + "\n").encode("ascii", "replace")


def parse_input_ws_message(payload):
    text = payload.decode("utf-8", "replace").strip()
    if not text:
        return "", 0, False
    try:
        data = json.loads(text)
    except json.JSONDecodeError:
        return text, 0, False
    body = data.get("body", "")
    client_us = data.get("clientUs", 0)
    release_on_close = bool(data.get("releaseOnClose"))
    try:
        client_us = int(client_us)
    except (TypeError, ValueError):
        client_us = 0
    if client_us < 0:
        client_us = 0
    return str(body), min(client_us, 9999999999999999999), release_on_close


def serve_input_websocket(handler):
    cfg = MODE_CONFIG[MODE]
    if not cfg["stdin_input"]:
        write_text_response(handler, 503, "input websocket is disabled in this mode\n")
        return
    if not websocket_handshake(handler, note_input_ws_receive):
        return

    handler.request.settimeout(None)
    note_input_ws_client(1)
    release_on_close = False
    release_on_close_active = False
    try:
        while True:
            opcode, payload = read_websocket_frame(handler.request)
            if opcode == 0x8:
                try:
                    write_websocket_control(handler.request, 0x8, payload)
                except OSError:
                    pass
                break
            if opcode == 0x9:
                write_websocket_control(handler.request, 0xA, payload)
                continue
            if opcode not in (0x1, 0x2):
                continue
            body, client_us, message_release_on_close = parse_input_ws_message(payload)
            release_on_close = release_on_close or message_release_on_close
            release_on_close_active = bool(body.strip())
            server_us = time.time_ns() // 1000
            input_payload = build_input_payload(body, client_us=client_us, server_us=server_us)
            send_input_payload(input_payload)
            note_input_ws_receive()
    except (ConnectionError, OSError, TimeoutError, socket.timeout):
        pass
    except Exception as exc:
        note_input_ws_receive(str(exc))
    finally:
        if release_on_close and release_on_close_active:
            server_us = time.time_ns() // 1000
            send_input_payload(build_input_payload("", client_us=0, server_us=server_us))
            note_input_ws_release_on_close()
        note_input_ws_client(-1)


def send_input_payload(payload):
    global stdin_input_write_count, last_stdin_input_error
    cfg = MODE_CONFIG[MODE]
    if cfg["file_input"]:
        LIVE_INPUT.write_bytes(payload)
    if not cfg["stdin_input"]:
        return False
    with input_write_lock:
        proc = process
        if proc is None or proc.poll() is not None or proc.stdin is None:
            last_stdin_input_error = "emulator stdin unavailable"
            return False
        try:
            fd = proc.stdin.fileno()
            remaining = memoryview(payload)
            while remaining:
                written = os.write(fd, remaining)
                if written <= 0:
                    raise OSError("emulator stdin write returned 0")
                remaining = remaining[written:]
            stdin_input_write_count += 1
            last_stdin_input_error = ""
            return True
        except (OSError, ValueError) as exc:
            last_stdin_input_error = str(exc)
            return False


def send_host_command(command):
    cfg = MODE_CONFIG[MODE]
    if not cfg["stdin_input"]:
        return False
    payload = (str(command).strip() + "\n").encode("ascii", "strict")
    with input_write_lock:
        proc = process
        if proc is None or proc.poll() is not None or proc.stdin is None:
            return False
        try:
            proc.stdin.write(payload)
            proc.stdin.flush()
            return True
        except (OSError, ValueError):
            return False


def metrics_payload():
    now = time.monotonic()
    cfg = MODE_CONFIG[MODE]
    profile = current_device_profile()
    with raw_frame_cache_lock:
        raw_frame = {
            "enabled": cfg["raw_frame_stdout"],
            "format": raw_frame_cache.get("format", "rgb24"),
            "width": raw_frame_cache["width"],
            "height": raw_frame_cache["height"],
            "frame": raw_frame_cache["frame"],
            "generation": raw_frame_cache["generation"],
            "bytes": len(raw_frame_cache["data"]),
            "count": raw_frame_cache["count"],
            "receiveGapCount": raw_frame_cache["receive_gap_count"],
            "lastReceiveGapUs": raw_frame_cache["last_receive_gap_us"],
            "avgReceiveGapUs": raw_frame_cache["avg_receive_gap_us"],
            "maxReceiveGapUs": raw_frame_cache["max_receive_gap_us"],
            "lateReceiveCount": raw_frame_cache["late_receive_count"],
            "lastError": raw_frame_cache["last_error"],
            "webSocket": {
                "enabled": cfg["raw_frame_stdout"],
                "clients": raw_frame_ws_metrics["clients"],
                "sendCount": raw_frame_ws_metrics["sendCount"],
                "skipCount": raw_frame_ws_metrics["skipCount"],
                "lastFrame": raw_frame_ws_metrics["lastFrame"],
                "lastCount": raw_frame_ws_metrics["lastCount"],
                "lastSendUs": raw_frame_ws_metrics["lastSendUs"],
                "sendGapCount": raw_frame_ws_metrics["sendGapCount"],
                "lastSendGapUs": raw_frame_ws_metrics["lastSendGapUs"],
                "avgSendGapUs": raw_frame_ws_metrics["avgSendGapUs"],
                "maxSendGapUs": raw_frame_ws_metrics["maxSendGapUs"],
                "lateSendCount": raw_frame_ws_metrics["lateSendCount"],
                "slowClientCloseCount": raw_frame_ws_metrics["slowClientCloseCount"],
                "lastSlowClientCloseUs": raw_frame_ws_metrics["lastSlowClientCloseUs"],
                "lastError": raw_frame_ws_metrics["lastError"],
            },
        }
    with input_ws_lock:
        input_websocket = {
            "enabled": cfg["stdin_input"],
            "clients": input_ws_metrics["clients"],
            "receiveCount": input_ws_metrics["receiveCount"],
            "lastReceiveUs": input_ws_metrics["lastReceiveUs"],
            "releaseOnCloseCount": input_ws_metrics["releaseOnCloseCount"],
            "lastReleaseOnCloseUs": input_ws_metrics["lastReleaseOnCloseUs"],
            "lastError": input_ws_metrics["lastError"],
        }
    with audio_stream_condition:
        audio_stream = {
            "enabled": cfg["raw_frame_stdout"] and VS1003_AUDIO_STDOUT_ENABLED,
            "generation": audio_stream_cache["generation"],
            "kind": audio_stream_cache["kind"],
            "lastBytes": audio_stream_cache["bytes"],
            "totalBytes": audio_stream_cache["total_bytes"],
            "count": audio_stream_cache["count"],
            "lastReceiveUs": audio_stream_cache["received_us"],
            "lastError": audio_stream_cache["last_error"],
            "webSocket": {
                "enabled": cfg["raw_frame_stdout"] and VS1003_AUDIO_STDOUT_ENABLED,
                "clients": audio_ws_metrics["clients"],
                "sendCount": audio_ws_metrics["sendCount"],
                "skipCount": audio_ws_metrics["skipCount"],
                "lastGeneration": audio_ws_metrics["lastGeneration"],
                "lastKind": audio_ws_metrics["lastKind"],
                "lastBytes": audio_ws_metrics["lastBytes"],
                "totalBytes": audio_ws_metrics["totalBytes"],
                "lastSendUs": audio_ws_metrics["lastSendUs"],
                "lastError": audio_ws_metrics["lastError"],
            },
        }
    with audio_host_playback_lock:
        audio_stream["hostPlayback"] = {
            "enabled": audio_host_playback_metrics["enabled"],
            "generation": audio_host_playback_metrics["generation"],
            "kind": audio_host_playback_metrics["kind"],
            "pendingBytes": audio_host_playback_metrics["pendingBytes"],
            "lastBytes": audio_host_playback_metrics["lastBytes"],
            "playCount": audio_host_playback_metrics["playCount"],
            "lastPlayUs": audio_host_playback_metrics["lastPlayUs"],
            "requestCount": audio_host_playback_metrics["requestCount"],
            "lastRequestUs": audio_host_playback_metrics["lastRequestUs"],
            "lastRequestQuery": audio_host_playback_metrics["lastRequestQuery"],
            "lastRequestSource": audio_host_playback_metrics["lastRequestSource"],
            "placeholderSuppressCount": audio_host_playback_metrics["placeholderSuppressCount"],
            "lastPlaceholderSuppressUs": audio_host_playback_metrics["lastPlaceholderSuppressUs"],
            "lastPlaceholderQuery": audio_host_playback_metrics["lastPlaceholderQuery"],
            "headHex": audio_host_playback_metrics["headHex"],
            "riffOffset": audio_host_playback_metrics["riffOffset"],
            "waveOffset": audio_host_playback_metrics["waveOffset"],
            "lastError": audio_host_playback_metrics["lastError"],
        }
    with query_tracker_lock:
        audio_stream["query"] = {
            "mode": query_tracker_mode,
            "buffer": query_buffer,
            "submitted": last_submitted_query,
            "speech": last_speech_query,
            "pendingIndex": query_tracker_pending_index_char,
        }
    return {
        "mode": MODE,
        "device": {
            "profile": DEVICE_PROFILE,
            "keyboard": bool(profile["keyboard"]),
            "touch": bool(profile["touch"]),
        },
        "pid": process.pid if process is not None and process.poll() is None else None,
        "emulator": str(EMULATOR),
        "nand": str(NAND),
        "sourceNand": str(SOURCE_NAND),
        "stageDir": str(STAGE_DIR),
        "nandRuntime": {
            "reused": bool(NAND_RUNTIME_REUSED),
            "resetRequested": bool(RESET_RUNTIME_NAND),
            "resetReason": NAND_RUNTIME_RESET_REASON,
        },
        "bootPromptAutoClear": boot_prompt_auto_clear_snapshot(),
        "intervals": {
            "inputSteps": cfg["input_interval"] if cfg["file_input"] else None,
            "statusSteps": cfg["status_interval"],
            "lcdcSteps": cfg["lcdc_interval"],
            "vramSteps": cfg["vram_interval"],
            "stdin": cfg["stdin_input"],
            "file": cfg["file_input"],
        },
        "diagnostics": {
            "traceTail": cfg["trace_tail"],
            "watchMemCount": len(cfg["watch_mem"]) + len(EXTRA_WATCH_MEM),
            "debugOutput": bool(cfg["debug_output"]),
            "uartLogPc": bool(cfg["uart_log_pc"]),
            "realtimePeripherals": bool(cfg["realtime_peripherals"]),
            "fullNandWaitSkip": bool(FULL_NAND_WAIT_SKIP),
            "waitSkipKinds": WAIT_SKIP_KINDS or ("all" if FULL_NAND_WAIT_SKIP else "disabled"),
            "compressWaitSkipSteps": bool(COMPRESS_WAIT_SKIP_STEPS),
            "nandReadOnly": bool(NAND_READ_ONLY),
        },
        "input": {
            "eventCount": input_event_count,
            "userEventCount": user_input_event_count,
            "lastAgeMs": round((now - last_input_time) * 1000.0, 3) if last_input_time else None,
            "lastBody": last_input_body,
            "lastClientUs": last_input_client_us,
            "lastServerUs": last_input_server_us,
            "stdinWriteCount": stdin_input_write_count,
            "stdinError": last_stdin_input_error,
            "webSocket": input_websocket,
        },
        "frame": {
            "cacheBytes": len(frame_cache["data"]),
            "cacheMtimeNs": frame_cache["mtime_ns"],
            "raw": raw_frame,
        },
        "audio": audio_stream,
    }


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
    if process is proc:
        mark_emulator_exited(proc.pid, returncode)


def build_emu_args():
    cfg = MODE_CONFIG[MODE]
    trace_tail = PREVIEW_TRACE_TAIL if PREVIEW_TRACE_TAIL is not None else cfg["trace_tail"]
    debug_output = cfg["debug_output"]
    if PREVIEW_DEBUG_OUTPUT and debug_output is None:
        debug_output = "tools\\nand\\stage\\kernel_bin_live_vram_debug.log"
    args = [
        "--steps", "200000000000",
        "--state-json",
        "--max-unknown-accesses", "100000",
        "--ram-size", "0x00100000",
        "--sdram-size", "0x02000000",
        "--fast-forward-delay-loops",
        "--skip-wait-loops",
        "--force-lcdc-240x160-2bpp",
        "--run-peripherals",
        "--peripheral-quantum", "1000",
        "--live-status-js", str(STATUS_JS), str(cfg["status_interval"]),
        "--uart-log", str(UART_LOG),
    ]
    if JIT_ENABLED:
        args.append("--jit")
    if cfg["file_input"]:
        args.extend(["--live-input-file", str(LIVE_INPUT), str(cfg["input_interval"])])
    if cfg["raw_frame_stdout"]:
        frame_option = "--live-lcdc-rgb-stdout" if RAW_RGB_FRAME_ENABLED else "--live-lcdc-2bpp-stdout"
        args.extend([frame_option, str(cfg["lcdc_interval"])])
        if VS1003_AUDIO_STDOUT_ENABLED:
            args.append("--live-vs1003-audio-stdout")
    else:
        args.extend(["--live-lcdc-bmp", str(LIVE_LCDC_BMP), "0", "0", str(cfg["lcdc_interval"])])
    if cfg["stdin_input"]:
        args.append("--live-input-stdin")
    if MODE == "diagnostic":
        args.append("--observe-bus-accesses")
    if WAIT_SKIP_KINDS:
        args.extend(["--wait-skip-kinds", WAIT_SKIP_KINDS])
    if COMPRESS_WAIT_SKIP_STEPS:
        args.append("--compress-wait-skip-steps")
    if SUPPRESS_9288T_BOOT_DIALOGS:
        args.append("--suppress-9288t-boot-dialogs")
    if NAND_READ_ONLY:
        args.append("--nand-read-only")
    if trace_tail is not None and trace_tail > 0:
        args.extend(["--trace-tail", str(trace_tail)])
    if cfg["vram_interval"] is not None:
        args.extend([
            "--live-vram-bmp", str(STAGE_DIR / "live_vram_240x160_2bpp.bmp"),
            "240", "160", "2", "0", str(cfg["vram_interval"]),
        ])
    if debug_output:
        args.extend(["--debug-output", str(STAGE_DIR / Path(debug_output).name)])
    if PREVIEW_NAND_TRACE_LOG:
        args.extend(["--nand-trace-log", str(Path(PREVIEW_NAND_TRACE_LOG))])
    for watch in [*cfg["watch_mem"], *EXTRA_WATCH_MEM]:
        args.extend(["--watch-mem", watch])
    if cfg["uart_log_pc"]:
        args.append("--uart-log-pc")
    if FULL_NAND_BOOT:
        args = [
            arg for arg in args
            if FULL_NAND_WAIT_SKIP or arg not in {"--skip-wait-loops", "--compress-wait-skip-steps"}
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
    reset_preview_runtime_state()
    cfg = MODE_CONFIG[MODE]
    stdout = subprocess.PIPE if cfg["raw_frame_stdout"] else open(STAGE_DIR / "kernel_bin_live_vram_stdout.json", "wb")
    stderr = open(STAGE_DIR / "kernel_bin_live_vram_stderr.log", "wb")
    flags = 0
    if os.name == "nt":
        flags = subprocess.CREATE_NO_WINDOW | subprocess.ABOVE_NORMAL_PRIORITY_CLASS
    env = os.environ.copy()
    if PREVIEW_DEBUG_OUTPUT:
        env["C33_KEY_DIAG_LOG"] = str(KEY_DIAG_LOG)
        env["C33_IO_DIAG_LOG"] = str(IO_DIAG_LOG)
    else:
        env.pop("C33_KEY_DIAG_LOG", None)
        env.pop("C33_IO_DIAG_LOG", None)
    env["C33_PREVIEW_MODE"] = MODE
    env["C33_REALTIME_PERIPHERALS"] = "1" if cfg["realtime_peripherals"] else "0"
    env["C33_LIVE_STATUS_ON_DEMAND"] = "1" if MODE == "interactive" else "0"
    process = subprocess.Popen(
        [str(EMULATOR), *build_emu_args()],
        cwd=str(REPO_ROOT),
        env=env,
        stdout=stdout,
        stderr=stderr,
        stdin=subprocess.PIPE if cfg["stdin_input"] else None,
        creationflags=flags,
    )
    if cfg["raw_frame_stdout"]:
        raw_reader = threading.Thread(target=raw_frame_reader, args=(process,), daemon=True)
        raw_reader.start()
    if boot_prompt_auto_clear_enabled():
        boot_prompt_clearer = threading.Thread(
            target=auto_clear_9288t_boot_prompt_worker,
            args=(process,),
            name="9288t-boot-prompt-clear",
            daemon=True,
        )
        boot_prompt_clearer.start()
    watcher = threading.Thread(target=monitor_emulator, args=(process,), daemon=True)
    watcher.start()


def stop_emulator():
    global process
    if process is None:
        return
    if process.poll() is None:
        if process.stdin is not None:
            try:
                process.stdin.write(b"host:shutdown\n")
                process.stdin.flush()
            except OSError:
                pass
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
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
    def end_headers(self):
        self.send_header("Cache-Control", "no-store")
        self.send_header("Pragma", "no-cache")
        self.send_header("Expires", "0")
        super().end_headers()

    def do_GET(self):
        parsed = urllib.parse.urlparse(self.path)
        if MODE == "interactive" and parsed.path in ("", "/", "/vram_preview.html"):
            write_redirect_response(self, "/screen_preview.html")
            return
        if parsed.path == "/metrics":
            write_json_response(self, 200, metrics_payload())
            return
        if parsed.path == "/api/device/state":
            write_json_response(self, 200, device_state_payload())
            return
        if parsed.path == "/api/fs/list":
            try:
                fields = urllib.parse.parse_qs(parsed.query, keep_blank_values=True)
                path = fields.get("path", ["/"])[0]
                write_json_response(self, 200, fat16_list_payload(path))
            except (FatError, OSError, ValueError) as exc:
                write_fat16_error(self, exc)
            return
        if parsed.path == "/api/fs/download":
            try:
                fields = urllib.parse.parse_qs(parsed.query, keep_blank_values=True)
                path, data = fat16_read_file(fields.get("path", [""])[0])
                filename = path.rsplit("/", 1)[-1] or "download.bin"
                fallback = re.sub(r"[^A-Za-z0-9._-]", "_", filename) or "download.bin"
                encoded = urllib.parse.quote(filename, safe="")
                self.send_response(200)
                self.send_header("Content-Type", "application/octet-stream")
                self.send_header("Content-Disposition", f"attachment; filename=\"{fallback}\"; filename*=UTF-8''{encoded}")
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)
            except (FatError, OSError, ValueError) as exc:
                write_fat16_error(self, exc)
            return
        if parsed.path == "/frame.ws":
            serve_raw_frame_websocket(self)
            return
        if parsed.path == "/audio.ws":
            serve_audio_websocket(self)
            return
        if parsed.path == "/input.ws":
            serve_input_websocket(self)
            return
        if parsed.path in ("/frame.rgb", "/frame.raw"):
            try:
                frame = read_raw_frame_cached()
                if parsed.path == "/frame.rgb":
                    frame = raw_frame_as_rgb(frame)
                data = frame["data"]
                self.send_response(200)
                self.send_header("Content-Type", "application/octet-stream")
                self.send_header("Cache-Control", "no-store")
                self.send_header("Content-Length", str(len(data)))
                self.send_header("X-Dream-Frame-Width", str(frame["width"]))
                self.send_header("X-Dream-Frame-Height", str(frame["height"]))
                self.send_header("X-Dream-Frame-Number", str(frame["frame"]))
                self.send_header("X-Dream-Frame-Generation", str(frame["generation"]))
                self.send_header("X-Dream-Frame-Received-Us", str(frame["received_us"]))
                self.send_header("X-Dream-Frame-Format", str(frame.get("format", "rgb24")))
                self.end_headers()
                self.wfile.write(data)
            except OSError as exc:
                write_text_response(self, 503, f"raw frame unavailable: {exc}\n")
            return
        if parsed.path in ("/frame.bmp", "/lcdc.bmp", "/stage/live_lcdc_cached.bmp"):
            try:
                data, cache_hit = read_lcdc_frame_cached()
                self.send_response(200)
                self.send_header("Content-Type", "image/bmp")
                self.send_header("Cache-Control", "no-store")
                self.send_header("Content-Length", str(len(data)))
                self.send_header("X-Dream-Frame-Cache", "hit" if cache_hit else "miss")
                self.end_headers()
                self.wfile.write(data)
            except OSError as exc:
                write_text_response(self, 503, f"frame unavailable: {exc}\n")
            return
        if parsed.path in ("/stage/live_status.js", "/stage/live_vram_status.js"):
            try:
                data = read_status_js_stable()
                self.send_response(200)
                self.send_header("Content-Type", "application/javascript; charset=utf-8")
                self.send_header("Cache-Control", "no-store")
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)
            except OSError as exc:
                write_text_response(self, 503, f"status unavailable: {exc}\n")
            return
        if parsed.path in ("/uart", "/stage/kernel_bin_live_vram_uart.log"):
            try:
                write_text_response(self, 200, read_uart_tail())
            except Exception as exc:
                write_text_response(self, 503, f"UART log unavailable: {exc}\n")
            return
        super().do_GET()

    def do_POST(self):
        global input_release_timer, tap_id
        parsed = urllib.parse.urlparse(self.path)
        if parsed.path == "/api/files/shutdown" and FILES_ONLY:
            write_json_response(self, 200, {"ok": True})
            if active_httpd is not None:
                threading.Thread(target=active_httpd.shutdown, name="files-shutdown", daemon=True).start()
            return
        if parsed.path == "/api/preview/session":
            try:
                length = min(4096, max(0, int(self.headers.get("Content-Length", "0"))))
                payload = json.loads(self.rfile.read(length).decode("utf-8")) if length else {}
                status_code, result = update_preview_session(payload.get("session"), payload.get("action"))
                write_json_response(self, status_code, result)
            except (json.JSONDecodeError, OSError, UnicodeError, ValueError) as exc:
                write_json_response(self, 400, {"ok": False, "error": str(exc)})
            return
        if parsed.path == "/api/device/state":
            try:
                write_json_response(self, 200, update_device_state(read_form_fields(self)))
            except (OSError, UnicodeError, ValueError) as exc:
                write_json_response(self, 400, {"ok": False, "error": str(exc)})
            return
        if parsed.path == "/api/live-status":
            try:
                fields = read_form_fields(self)
                enabled = fields.get("enabled", ["0"])[0].strip().lower() in TRUE_ENV_VALUES
                sent = send_host_command("host:status:on" if enabled else "host:status:off")
                write_json_response(self, 200 if sent else 503, {"ok": sent, "enabled": enabled})
            except (OSError, UnicodeError, ValueError) as exc:
                write_json_response(self, 400, {"ok": False, "error": str(exc)})
            return
        if parsed.path == "/api/fs/upload":
            try:
                fields = urllib.parse.parse_qs(parsed.query, keep_blank_values=True)
                destination = normalize_fat16_path(fields.get("path", [""])[0])
                if destination == "/":
                    raise FatError("upload destination filename is required")
                payload = read_request_body(self, FAT16_MAX_UPLOAD_BYTES)
                # Validate before mutate_fat16 stops/restarts the emulator.  A
                # malformed MP3 is rejected without making the running OS look
                # dead, while put_bytes repeats the check as defense in depth.
                if destination.casefold().endswith(".mp3"):
                    inspect_mp3_payload(payload)
                result = mutate_fat16(lambda volume: volume.put_bytes(payload, destination))
                write_json_response(self, 200, result)
            except (FatError, OSError, UnicodeError, ValueError) as exc:
                write_fat16_error(self, exc)
            return
        if parsed.path == "/api/fs/upload-batch":
            try:
                directory, files = read_batch_upload(self)
                prepared_files = []
                for name, data in files:
                    destination = normalize_fat16_path(f"{directory}/{name}")
                    if destination.casefold().endswith(".mp3"):
                        inspect_mp3_payload(data)
                    prepared_files.append((destination, data))

                def operation(volume):
                    results = []
                    for destination, data in prepared_files:
                        results.append(volume.put_bytes(data, destination))
                    return {"directory": directory, "files": results, "count": len(results)}

                write_json_response(self, 200, mutate_fat16(operation))
            except (FatError, OSError, UnicodeError, ValueError) as exc:
                write_fat16_error(self, exc)
            return
        if parsed.path == "/api/fs/mkdir":
            try:
                fields = read_form_fields(self)
                path = normalize_fat16_path(fields.get("path", [""])[0])
                result = mutate_fat16(lambda volume: volume.create_directory(path))
                write_json_response(self, 200, result)
            except (FatError, OSError, UnicodeError, ValueError) as exc:
                write_fat16_error(self, exc)
            return
        if parsed.path == "/api/fs/rename":
            try:
                fields = read_form_fields(self)
                path = normalize_fat16_path(fields.get("path", [""])[0])
                name = fields.get("name", [""])[0].strip()
                result = mutate_fat16(lambda volume: volume.rename(path, name))
                write_json_response(self, 200, result)
            except (FatError, OSError, UnicodeError, ValueError) as exc:
                write_fat16_error(self, exc)
            return
        if parsed.path == "/api/fs/move":
            try:
                fields = read_form_fields(self)
                path = normalize_fat16_path(fields.get("path", [""])[0])
                destination = normalize_fat16_path(fields.get("destination", [""])[0])
                write_json_response(self, 200, mutate_fat16(lambda volume: volume.move(path, destination)))
            except (FatError, OSError, UnicodeError, ValueError) as exc:
                write_fat16_error(self, exc)
            return
        if parsed.path == "/api/fs/trash/restore":
            try:
                fields = read_form_fields(self)
                write_json_response(self, 200, restore_from_trash(fields.get("path", [""])[0]))
            except (FatError, OSError, UnicodeError, ValueError) as exc:
                write_fat16_error(self, exc)
            return
        if parsed.path == "/reset":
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
        if parsed.path == "/input":
            try:
                length = int(self.headers.get("Content-Length", "0"))
                data = self.rfile.read(length)
                payload = build_input_payload(data, self.headers)
                stdin_ok = send_input_payload(payload)
                if input_release_timer is not None:
                    input_release_timer.cancel()
                input_release_timer = None
                body = (f'{{"ok":true,"stdin":{str(stdin_ok).lower()}}}\n').encode("ascii")
                self.send_response(200)
            except Exception as exc:
                body = (f'{{"ok":false,"error":{str(exc)!r}}}\n').encode("utf-8")
                self.send_response(500)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        if parsed.path == "/tap":
            profile = current_device_profile()
            if MODE == "interactive" and not profile["touch"]:
                length = int(self.headers.get("Content-Length", "0"))
                if length > 0:
                    self.rfile.read(length)
                write_json_response(self, 409, {
                    "ok": False,
                    "reserved": True,
                    "disabled": True,
                    "profile": DEVICE_PROFILE,
                    "reason": "touch input is reserved; this profile uses keyboard input",
                })
                return
            try:
                length = int(self.headers.get("Content-Length", "0"))
                fields = urllib.parse.parse_qs(self.rfile.read(length).decode("ascii", "ignore"))
                x = max(0, min(239, int(fields.get("x", ["0"])[0])))
                y = max(0, min(159, int(fields.get("y", ["0"])[0])))
                tap_id += 1
                body_text = f"tap:{tap_id}:{x}:{y}:240:160"
                payload = build_input_payload(body_text, self.headers)
                stdin_ok = send_input_payload(payload)
                body = (
                    f'{{"ok":true,"tap":{tap_id},"x":{x},"y":{y},"stdin":{str(stdin_ok).lower()}}}\n'
                ).encode("ascii")
                self.send_response(200)
            except Exception as exc:
                body = (f'{{"ok":false,"error":{str(exc)!r}}}\n').encode("utf-8")
                self.send_response(500)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        if parsed.path == "/key":
            global key_id
            try:
                length = int(self.headers.get("Content-Length", "0"))
                fields = urllib.parse.parse_qs(self.rfile.read(length).decode("ascii", "ignore"))
                row = max(0, min(7, int(fields.get("row", ["0"])[0])))
                column = max(0, min(7, int(fields.get("column", ["0"])[0])))
                hold_ms = max(80, min(2000, int(fields.get("holdMs", ["300"])[0])))
                key_id += 1
                body_text = f"key:{key_id}:{row}:{column}:{hold_ms}"
                payload = build_input_payload(body_text, self.headers)
                stdin_ok = send_input_payload(payload)
                if input_release_timer is not None:
                    input_release_timer.cancel()
                input_release_timer = None
                body = (
                    f'{{"ok":true,"row":{row},"column":{column},"holdMs":{hold_ms},'
                    f'"stdin":{str(stdin_ok).lower()}}}\n'
                ).encode("ascii")
                self.send_response(200)
            except Exception as exc:
                body = (f'{{"ok":false,"error":{str(exc)!r}}}\n').encode("utf-8")
                self.send_response(500)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        if parsed.path == "/key6":
            global key6_id
            try:
                length = int(self.headers.get("Content-Length", "0"))
                fields = urllib.parse.parse_qs(self.rfile.read(length).decode("ascii", "ignore"))
                bit = max(0, min(7, int(fields.get("bit", ["3"])[0])))
                hold_ms = max(80, min(2000, int(fields.get("holdMs", ["300"])[0])))
                key6_id += 1
                body_text = f"key6:{key6_id}:{bit}:{hold_ms}"
                payload = build_input_payload(body_text, self.headers)
                stdin_ok = send_input_payload(payload)
                body = f'{{"ok":true,"bit":{bit},"holdMs":{hold_ms},"stdin":{str(stdin_ok).lower()}}}\n'.encode("ascii")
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

    def do_DELETE(self):
        parsed = urllib.parse.urlparse(self.path)
        if parsed.path != "/api/fs/entry":
            self.send_error(404, "unknown endpoint")
            return
        try:
            fields = urllib.parse.parse_qs(parsed.query, keep_blank_values=True)
            path = normalize_fat16_path(fields.get("path", [""])[0])
            recursive = fields.get("recursive", ["0"])[0].strip().lower() in TRUE_ENV_VALUES
            permanent = fields.get("permanent", ["0"])[0].strip().lower() in TRUE_ENV_VALUES
            if path == "/":
                raise FatError("the FAT16 root directory cannot be removed")
            in_trash = path.casefold().startswith(TRASH_DIRECTORY.casefold() + "/")
            result = (
                mutate_fat16(lambda volume: volume.remove(path, recursive=recursive))
                if permanent or in_trash
                else move_to_trash(path)
            )
            if permanent or in_trash:
                index = load_trash_index()
                index.pop(path.casefold(), None)
                save_trash_index(index)
            write_json_response(self, 200, result)
        except (FatError, OSError, UnicodeError, ValueError) as exc:
            write_fat16_error(self, exc)

    def log_message(self, fmt, *args):
        # The preview page polls status and BMP files frequently; logging every
        # request makes Codex persist thousands of TRACE outputDelta records.
        if self.command == "GET":
            return
        if sys.stderr is not None:
            try:
                sys.stderr.write("[%s] %s\n" % (self.log_date_time_string(), fmt % args))
            except (OSError, ValueError):
                # PyInstaller's windowed bootloader can expose a non-None
                # stderr object backed by an invalid Windows handle. Logging
                # must never abort an otherwise successful HTTP response.
                pass


class QuietThreadingHTTPServer(http.server.ThreadingHTTPServer):
    def handle_error(self, request, client_address):
        exc = sys.exc_info()[1]
        if isinstance(exc, (BrokenPipeError, ConnectionAbortedError, ConnectionResetError)):
            return
        if FROZEN:
            try:
                APP_DATA_ROOT.mkdir(parents=True, exist_ok=True)
                with (APP_DATA_ROOT / "server_errors.log").open("a", encoding="utf-8") as stream:
                    stream.write(f"[{time.strftime('%Y-%m-%d %H:%M:%S')}] {client_address}\n")
                    stream.write(traceback.format_exc()[-64 * 1024 :])
                    stream.write("\n")
            except OSError:
                pass
            return
        super().handle_error(request, client_address)


def acquire_app_single_instance():
    global app_mutex_handle, app_lock_file
    if os.name == "nt":
        import ctypes
        from ctypes import wintypes
        kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
        kernel32.CreateMutexW.argtypes = (wintypes.LPVOID, wintypes.BOOL, wintypes.LPCWSTR)
        kernel32.CreateMutexW.restype = wintypes.HANDLE
        mutex_name = "Local\\Dream9288T.Files" if FILES_ONLY else "Local\\Dream9288T.App"
        handle = kernel32.CreateMutexW(None, False, mutex_name)
        if not handle:
            return False
        if ctypes.get_last_error() == 183:  # ERROR_ALREADY_EXISTS
            kernel32.CloseHandle(handle)
            return False
        app_mutex_handle = handle
        return True
    try:
        import fcntl
        APP_DATA_ROOT.mkdir(parents=True, exist_ok=True)
        app_lock_file = (APP_DATA_ROOT / "Dream9288T.lock").open("a+b")
        fcntl.flock(app_lock_file.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
        return True
    except (OSError, IOError):
        if app_lock_file is not None:
            app_lock_file.close()
            app_lock_file = None
        return False


def release_app_single_instance():
    global app_mutex_handle, app_lock_file
    if os.name == "nt":
        if app_mutex_handle is not None:
            import ctypes
            ctypes.WinDLL("kernel32", use_last_error=True).CloseHandle(app_mutex_handle)
            app_mutex_handle = None
        return
    if app_lock_file is not None:
        try:
            import fcntl
            fcntl.flock(app_lock_file.fileno(), fcntl.LOCK_UN)
        finally:
            app_lock_file.close()
            app_lock_file = None


def edge_executable():
    candidates = []
    for variable in ("PROGRAMFILES(X86)", "PROGRAMFILES", "LOCALAPPDATA"):
        root = os.environ.get(variable, "").strip()
        if root:
            candidates.append(Path(root) / "Microsoft" / "Edge" / "Application" / "msedge.exe")
    candidates.extend([
        Path(r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe"),
        Path(r"C:\Program Files\Microsoft\Edge\Application\msedge.exe"),
    ])
    return next((candidate for candidate in candidates if candidate.exists()), None)


def launch_app_window(url):
    global app_window_process
    edge = edge_executable()
    if edge is None:
        webbrowser.open(url)
        return None
    profile = APP_DATA_ROOT / ("FilesProfile" if FILES_ONLY else "WebViewProfile")
    profile.mkdir(parents=True, exist_ok=True)
    app_window_process = subprocess.Popen([
        str(edge),
        f"--app={url}",
        f"--user-data-dir={profile}",
        "--window-size=1280,960",
        "--window-position=80,60",
        "--no-first-run",
        "--disable-session-crashed-bubble",
        "--enable-gpu-rasterization",
        "--enable-zero-copy",
    ], creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0)
    return app_window_process


def stop_server_when_app_closes(httpd, app_process):
    if app_process is None:
        return
    app_process.wait()
    httpd.shutdown()


def parse_args():
    parser = argparse.ArgumentParser(description="Dream9288T LCDC/VRAM preview server")
    parser.add_argument("--mode", choices=("interactive", "diagnostic"), default=MODE)
    parser.add_argument("--port", type=int, default=0 if FROZEN else PORT)
    parser.add_argument("--open-browser", action="store_true")
    parser.add_argument("--files-only", action="store_true",
                        help="open only the FAT16 manager without starting a second emulator")
    parser.add_argument("--nand", default="", help="runtime NAND used by --files-only")
    parser.add_argument("--native-fs-op", choices=("list", "info", "put", "extract", "mkdir", "rename", "remove", "move"),
                        default="", help=argparse.SUPPRESS)
    parser.add_argument("--native-fs-result", default="", help=argparse.SUPPRESS)
    parser.add_argument("--fs-path", default="/", help=argparse.SUPPRESS)
    parser.add_argument("--fs-source", default="", help=argparse.SUPPRESS)
    parser.add_argument("--fs-destination", default="", help=argparse.SUPPRESS)
    parser.add_argument("--fs-name", default="", help=argparse.SUPPRESS)
    app_group = parser.add_mutually_exclusive_group()
    app_group.add_argument("--app-window", dest="app_window", action="store_true")
    app_group.add_argument("--no-app-window", dest="app_window", action="store_false")
    parser.set_defaults(app_window=FROZEN)
    return parser.parse_args()


def run_native_fs_operation(args) -> int:
    if not args.nand or not args.native_fs_result:
        raise FatError("native FAT16 operation requires --nand and --native-fs-result")
    nand = Path(args.nand).expanduser().resolve()
    result_path = Path(args.native_fs_result).expanduser().resolve()
    if not nand.is_file():
        raise FileNotFoundError(f"runtime NAND not found: {nand}")

    def safe_field(value) -> str:
        return str(value).replace("\t", " ").replace("\r", " ").replace("\n", " ")

    lines = []
    try:
        volume = Fat16Volume(SamsungFtlNand(nand), DEFAULT_BOOT_OFFSET)
        if args.native_fs_op == "list":
            info = volume.info()
            lines.append("INFO\t{}\t{}\t{}".format(
                int(info["freeBytes"]), int(info["clusters"] - info["freeClusters"]),
                int(info["clusterBytes"])))
            for entry in volume.list_directory(args.fs_path):
                lines.append("{}\t{}\t{}\t{}".format(
                    "D" if entry["directory"] else "F", int(entry["size"]),
                    safe_field(entry["shortName"]), safe_field(entry["path"])))
        elif args.native_fs_op == "info":
            info = volume.info()
            lines.append("OK\t{}\t{}".format(int(info["freeBytes"]), int(info["clusterBytes"])))
        elif args.native_fs_op == "put":
            volume.put_file(Path(args.fs_source), args.fs_destination)
            lines.append("OK\tImported")
        elif args.native_fs_op == "extract":
            output = Path(args.fs_destination)
            output.parent.mkdir(parents=True, exist_ok=True)
            output.write_bytes(volume.read_file(args.fs_path))
            lines.append("OK\tExported")
        elif args.native_fs_op == "mkdir":
            volume.create_directory(args.fs_path)
            lines.append("OK\tCreated")
        elif args.native_fs_op == "rename":
            volume.rename(args.fs_path, args.fs_name)
            lines.append("OK\tRenamed")
        elif args.native_fs_op == "remove":
            volume.remove(args.fs_path, recursive=True)
            lines.append("OK\tDeleted")
        elif args.native_fs_op == "move":
            volume.move(args.fs_path, args.fs_destination)
            lines.append("OK\tMoved")
    except (FatError, OSError, UnicodeError, ValueError) as exc:
        lines = ["ERROR\t" + safe_field(exc)]

    result_path.parent.mkdir(parents=True, exist_ok=True)
    temporary = result_path.with_suffix(result_path.suffix + ".tmp")
    temporary.write_text("\n".join(lines) + "\n", encoding="utf-8")
    os.replace(temporary, result_path)
    return 1 if lines and lines[0].startswith("ERROR\t") else 0


def main():
    global MODE, PORT, NAND, STAGE_DIR, TRASH_INDEX, FILES_ONLY, active_httpd
    args = parse_args()
    if args.native_fs_op:
        return run_native_fs_operation(args)
    MODE = args.mode
    PORT = args.port
    FILES_ONLY = bool(args.files_only)
    if FILES_ONLY:
        if not args.nand:
            raise FatError("--files-only requires --nand")
        NAND = Path(args.nand).expanduser().resolve()
        if not NAND.is_file():
            raise FileNotFoundError(f"runtime NAND not found: {NAND}")
        STAGE_DIR = NAND.parent
        TRASH_INDEX = STAGE_DIR / "fat16_trash_index.json"
    os.chdir(SCRIPT_DIR)
    if args.app_window and not acquire_app_single_instance():
        return 0
    if not FILES_ONLY:
        prepare_preview_nand()
        reset_emulator()
    try:
        httpd = QuietThreadingHTTPServer((HOST, PORT), Handler)
        active_httpd = httpd
        PORT = int(httpd.server_address[1])
        if sys.stdout is not None:
            print(f"preview mode: {MODE}", flush=True)
            print(f"screen preview server listening at http://{HOST}:{PORT}/screen_preview.html", flush=True)
            print(f"VRAM preview server listening at http://{HOST}:{PORT}/vram_preview.html", flush=True)
        if args.open_browser:
            query = "files=1&standaloneFiles=1" if FILES_ONLY else "browserAudio=1"
            threading.Timer(0.6, webbrowser.open, args=(f"http://{HOST}:{PORT}/screen_preview.html?{query}",)).start()
        if args.app_window:
            query = "files=1&standaloneFiles=1&app=1" if FILES_ONLY else "browserAudio=1&app=1"
            app_url = f"http://{HOST}:{PORT}/screen_preview.html?{query}"
            if sys.platform == "darwin":
                import webview
                server_thread = threading.Thread(target=httpd.serve_forever, name="http-server", daemon=True)
                server_thread.start()
                webview.create_window("Dream9288T", app_url, width=1280, height=960, min_size=(900, 760))
                webview.start()
                httpd.shutdown()
                server_thread.join(timeout=5)
            else:
                app_process = launch_app_window(app_url)
                # A Chromium launcher may hand the request to another process
                # and exit immediately even though the app window is alive.
                # The standalone file page owns its lifecycle via
                # /api/files/shutdown, so only the full preview follows the
                # launcher process here.
                if app_process is not None and not FILES_ONLY:
                    threading.Thread(
                        target=stop_server_when_app_closes,
                        args=(httpd, app_process),
                        name="app-window-lifetime",
                        daemon=True,
                    ).start()
                httpd.serve_forever()
        else:
            httpd.serve_forever()
    finally:
        active_httpd = None
        if not FILES_ONLY:
            stop_emulator()
        release_app_single_instance()


if __name__ == "__main__":
    try:
        raise SystemExit(main() or 0)
    except SystemExit:
        raise
    except BaseException:
        if not FROZEN:
            raise
        # A windowed PyInstaller App has no console. Persist a bounded startup
        # traceback instead of presenting a modal error box or failing
        # silently, so a broken release remains diagnosable without interrupting
        # the user's desktop.
        try:
            APP_DATA_ROOT.mkdir(parents=True, exist_ok=True)
            (APP_DATA_ROOT / "crash.log").write_text(
                traceback.format_exc()[-64 * 1024 :],
                encoding="utf-8",
            )
        except OSError:
            pass
        raise SystemExit(1)
