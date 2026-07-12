#!/usr/bin/env python3
"""Black-box regression for the seven user-facing 9288T applications."""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import time
import urllib.parse
import urllib.request
from pathlib import Path


SCENARIOS = {
    "dictionary": [(1, 0), (2, 2)],  # 1 词典, A 朗文双解
    "mp3": [(0, 0)],
    "ebook": [(5, 0), (2, 2)],       # 5 阅读, A 电子图书
    "calculator": [(2, 6), (5, 3)],  # 0 工具, C 科学计算
    "notepad": [(2, 6), (4, 2)],     # 0 工具, D 记事本
    "alarm": [(2, 6), (5, 2)],       # 0 工具, F 闹钟
    "settings": [(2, 6), (7, 3)],    # 0 工具, B 系统设置
}


def request(base: str, path: str, data: dict[str, object] | None = None) -> bytes:
    body = None
    headers = {}
    if data is not None:
        body = urllib.parse.urlencode(data).encode("ascii")
        headers["Content-Type"] = "application/x-www-form-urlencoded"
    with urllib.request.urlopen(urllib.request.Request(base + path, body, headers), timeout=15) as response:
        return response.read()


def status(base: str) -> dict[str, object]:
    text = request(base, "/stage/live_status.js").decode("utf-8", "replace")
    faulted = re.search(r"\bfaulted:\s*(true|false)", text)
    pc = re.search(r"\bpc:\s*\"([^\"]+)\"", text)
    state = re.search(r"\bstatus:\s*\"([^\"]+)\"", text)
    return {
        "faulted": bool(faulted and faulted.group(1) == "true"),
        "pc": pc.group(1) if pc else "",
        "status": state.group(1) if state else "",
    }


def frame(base: str) -> tuple[int, int, bytes]:
    with urllib.request.urlopen(base + "/frame.rgb", timeout=15) as response:
        width = int(response.headers["X-Dream-Frame-Width"])
        height = int(response.headers["X-Dream-Frame-Height"])
        data = response.read()
    if len(data) != width * height * 3:
        raise RuntimeError("short RGB frame")
    return width, height, data


def fingerprint(width: int, height: int, rgb: bytes) -> str:
    # Exclude the bottom clock/status strip, which changes as the RTC advances.
    cropped_height = min(height, 140)
    cropped = bytearray()
    for y in range(cropped_height):
        start = y * width * 3
        cropped.extend(rgb[start:start + width * 3])
    return hashlib.sha256(cropped).hexdigest()


def pixel_difference(left: bytes, right: bytes) -> float:
    size = min(len(left), len(right), 240 * 140 * 3)
    if size == 0:
        return 0.0
    changed = sum(1 for index in range(0, size, 3) if left[index:index + 3] != right[index:index + 3])
    return changed / (size // 3)


def press(base: str, row: int, column: int, hold_ms: int = 900) -> None:
    request(base, "/key", {"row": row, "column": column, "holdMs": hold_ms})
    time.sleep(max(0.45, hold_ms / 1000 + 0.3))


def wait_for_desktop(base: str, timeout: float = 12.0) -> tuple[int, int, bytes]:
    # The boot logo can be static briefly; do not mistake it for the desktop.
    time.sleep(3.0)
    deadline = time.monotonic() + timeout
    previous = None
    stable = 0
    while time.monotonic() < deadline:
        current = frame(base)
        current_fp = fingerprint(*current)
        if current_fp == previous:
            stable += 1
            if stable >= 2 and not status(base)["faulted"]:
                return current
        else:
            previous = current_fp
            stable = 0
        time.sleep(0.35)
    raise RuntimeError("desktop did not stabilize")


def wait_for_frame_change(base: str, baseline: bytes, timeout: float = 6.0) -> tuple[int, int, bytes]:
    deadline = time.monotonic() + timeout
    latest = frame(base)
    while time.monotonic() < deadline:
        latest = frame(base)
        if pixel_difference(baseline, latest[2]) >= 0.02:
            time.sleep(0.45)
            return frame(base)
        time.sleep(0.2)
    return latest


def run(base: str) -> dict[str, object]:
    results = {}
    fingerprints = set()
    for name, keys in SCENARIOS.items():
        request(base, "/reset", {})
        wait_for_desktop(base)
        time.sleep(2.0)
        press(base, 0, 7, 1000)  # The first edge wakes the firmware input task.
        press(base, 0, 7, 1000)  # The second edge performs the transition to the desktop.
        baseline = wait_for_desktop(base)
        for row, column in keys:
            press(base, row, column)
            press(base, row, column)
        opened = wait_for_frame_change(base, baseline[2])
        state = status(base)
        difference = pixel_difference(baseline[2], opened[2])
        opened_fp = fingerprint(*opened)
        passed = not state["faulted"] and difference >= 0.02 and opened_fp not in fingerprints
        fingerprints.add(opened_fp)
        results[name] = {
            "passed": passed,
            "difference": round(difference, 4),
            "fingerprint": opened_fp,
            **state,
        }
    return {
        "ok": all(item["passed"] for item in results.values()),
        "generatedUs": time.time_ns() // 1000,
        "baseUrl": base,
        "applications": results,
    }


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--base-url", default="http://127.0.0.1:8766")
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    report = run(args.base_url.rstrip("/"))
    text = json.dumps(report, ensure_ascii=False, indent=2)
    print(text)
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(text + "\n", encoding="utf-8")
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
