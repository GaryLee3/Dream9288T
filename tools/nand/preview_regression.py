#!/usr/bin/env python3
import argparse
import base64
import collections
import json
import os
import re
import socket
import struct
import subprocess
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
import zlib
from pathlib import Path

try:
    from . import fat16_nand as fat16_tools
except ImportError:
    script_dir = str(Path(__file__).resolve().parent)
    if script_dir not in sys.path:
        sys.path.insert(0, script_dir)
    import fat16_nand as fat16_tools


DEFAULT_BASE_URL = "http://127.0.0.1:8766"
DEFAULT_REPORT = Path(__file__).resolve().parent / "stage" / "preview_regression_report.json"
DEFAULT_VISUAL_BASELINE = Path(__file__).resolve().parent / "preview_visual_baseline.json"
SERVER_TO_MATRIX_US_MAX = 50000
STATUS_RE = re.compile(r"window\.C33EMU_STATUS\s*=\s*(\{.*\});", re.DOTALL)
UNSTABLE_VISUAL_BASELINE_STATES = {"startup.first_frame"}


class CheckFailure(Exception):
    pass


def regression_progress(phase):
    print(f"[preview-regression] {phase}", file=sys.stderr, flush=True)


def now_us():
    return time.time_ns() // 1000


def url_join(base_url, path):
    return urllib.parse.urljoin(base_url.rstrip("/") + "/", path.lstrip("/"))


def read_url(base_url, path, timeout=5.0):
    request = urllib.request.Request(url_join(base_url, path), headers={"Cache-Control": "no-store"})
    with urllib.request.urlopen(request, timeout=timeout) as response:
        return response.read(), response.headers


class NoRedirectHandler(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


def read_url_no_redirect(base_url, path, timeout=5.0):
    request = urllib.request.Request(url_join(base_url, path), headers={"Cache-Control": "no-store"})
    opener = urllib.request.build_opener(NoRedirectHandler)
    try:
        with opener.open(request, timeout=timeout) as response:
            return response.status, response.read(), response.headers
    except urllib.error.HTTPError as exc:
        return exc.code, exc.read(), exc.headers


def read_json(base_url, path):
    body, _ = read_url(base_url, path)
    return json.loads(body.decode("utf-8"))


def check_no_store_headers(base_url):
    checked = {}
    for path in ("screen_preview.html", "stage/live_status.js", "metrics"):
        _body, headers = read_url(base_url, path)
        cache_control = headers.get("Cache-Control", "")
        pragma = headers.get("Pragma", "")
        expires = headers.get("Expires", "")
        ok = "no-store" in cache_control.lower() and pragma.lower() == "no-cache" and expires == "0"
        if not ok:
            raise CheckFailure(
                f"{path} cache headers expected no-store/no-cache/0, "
                f"got Cache-Control={cache_control!r} Pragma={pragma!r} Expires={expires!r}"
            )
        checked[path] = {
            "cacheControl": cache_control,
            "pragma": pragma,
            "expires": expires,
        }
    return checked


def check_interactive_legacy_entry_redirects(base_url):
    checked = {}
    for path in ("/", "/vram_preview.html"):
        status, _body, headers = read_url_no_redirect(base_url, path)
        location = headers.get("Location", "")
        cache_control = headers.get("Cache-Control", "")
        if status != 302 or location != "/screen_preview.html":
            raise CheckFailure(
                f"{path} expected 302 redirect to /screen_preview.html, got {status} Location={location!r}"
            )
        if "no-store" not in cache_control.lower():
            raise CheckFailure(f"{path} redirect expected no-store cache header, got {cache_control!r}")
        checked[path] = {
            "status": status,
            "location": location,
            "cacheControl": cache_control,
        }
    return checked


def post_json(base_url, path, body=b""):
    request = urllib.request.Request(url_join(base_url, path), data=body, method="POST")
    with urllib.request.urlopen(request, timeout=10.0) as response:
        return json.loads(response.read().decode("utf-8"))


def post_json_status(base_url, path, body=b"", headers=None):
    request = urllib.request.Request(url_join(base_url, path), data=body, method="POST", headers=headers or {})
    try:
        with urllib.request.urlopen(request, timeout=10.0) as response:
            status = response.status
            payload = json.loads(response.read().decode("utf-8"))
            return status, payload, response.headers
    except urllib.error.HTTPError as exc:
        payload = json.loads(exc.read().decode("utf-8"))
        return exc.code, payload, exc.headers


def set_live_status_enabled(base_url, enabled=True):
    body = urllib.parse.urlencode({"enabled": "1" if enabled else "0"}).encode("ascii")
    status, payload, _headers = post_json_status(
        base_url,
        "/api/live-status",
        body=body,
        headers={"Content-Type": "application/x-www-form-urlencoded"},
    )
    if status != 200 or not payload.get("ok"):
        raise CheckFailure(f"live status control failed: {status} {payload}")
    return payload


def check_interactive_touch_reserved_disabled(base_url):
    before = read_json(base_url, "/metrics")
    device = before.get("device", {})
    if device.get("profile") != "9288T" or device.get("touch") is not False:
        raise CheckFailure(f"9288T profile should keep touch disabled in interactive mode, got {device}")
    before_event_count = int(before.get("input", {}).get("eventCount") or 0)
    before_stdin_count = int(before.get("input", {}).get("stdinWriteCount") or 0)
    body = urllib.parse.urlencode({"x": "120", "y": "80"}).encode("ascii")
    status, payload, _headers = post_json_status(
        base_url,
        "/tap",
        body=body,
        headers={"Content-Type": "application/x-www-form-urlencoded"},
    )
    if status != 409:
        raise CheckFailure(f"/tap expected 409 reserved response in interactive mode, got {status}: {payload}")
    if payload.get("ok") is not False or not payload.get("reserved") or not payload.get("disabled"):
        raise CheckFailure(f"/tap reserved response is invalid: {payload}")
    if payload.get("profile") != "9288T":
        raise CheckFailure(f"/tap reserved response should include profile 9288T, got {payload}")
    after = read_json(base_url, "/metrics")
    after_event_count = int(after.get("input", {}).get("eventCount") or 0)
    after_stdin_count = int(after.get("input", {}).get("stdinWriteCount") or 0)
    if after_event_count != before_event_count or after_stdin_count != before_stdin_count:
        raise CheckFailure(
            f"/tap must not write interactive input, "
            f"event {before_event_count}->{after_event_count}, stdin {before_stdin_count}->{after_stdin_count}"
        )
    return {
        "status": status,
        "reserved": bool(payload.get("reserved")),
        "disabled": bool(payload.get("disabled")),
        "eventCountBefore": before_event_count,
        "eventCountAfter": after_event_count,
        "stdinWriteCountBefore": before_stdin_count,
        "stdinWriteCountAfter": after_stdin_count,
    }


def read_status_text(base_url):
    body, _ = read_url(base_url, f"stage/live_status.js?t={int(time.time() * 1000)}")
    text = body.decode("utf-8", "replace")
    if not STATUS_RE.search(text):
        raise CheckFailure("status script is incomplete or invalid")
    return text


def metric_value(status_text, name, default=None):
    match = re.search(rf"\b{re.escape(name)}\s*:\s*(true|false|-?\d+(?:\.\d+)?|\"[^\"]*\")", status_text)
    if not match:
        return default
    raw = match.group(1)
    if raw == "true":
        return True
    if raw == "false":
        return False
    if raw.startswith('"') and raw.endswith('"'):
        return raw[1:-1]
    return float(raw) if "." in raw else int(raw)


def metrics_from_status(base_url):
    text = read_status_text(base_url)
    names = [
        "mode",
        "status",
        "executedSteps",
        "stepsPerSec",
        "cyclesPerSec",
        "peripheralCyclesPerSec",
        "sleepWakeupCyclesPerSec",
        "peripheralTimeScale",
        "lcdcFramesPerSec",
        "busAccessesPerSec",
        "busFetchesPerSec",
        "busReadsPerSec",
        "busWritesPerSec",
        "busRamAccessesPerSec",
        "busVramAccessesPerSec",
        "busSdramAccessesPerSec",
        "busExternalLowAccessesPerSec",
        "busRomAccessesPerSec",
        "busIoAccessesPerSec",
        "busUnknownRegionAccessesPerSec",
        "keyScanWritesPerSec",
        "keySampleReadsPerSec",
        "keySampleChangesPerSec",
        "lastActiveKeyScanWritesPerSec",
        "lastActiveKeySampleReadsPerSec",
        "lastActiveKeySampleChangesPerSec",
        "maxKeyScanWritesPerSec",
        "maxKeySampleReadsPerSec",
        "maxKeySampleChangesPerSec",
        "bmpWriteCount",
        "rawFrameWriteCount",
        "lastRawFrameWriteUs",
        "maxRawFrameWriteUs",
        "statusWriteCount",
        "lastStatusWriteUs",
        "liveInputStdinEnabled",
        "stdinInputEventCount",
        "inputStampCount",
        "lastInputQueueUs",
        "lastInputServerToMatrixUs",
        "lastInputBrowserToMatrixUs",
        "key6Data",
        "peripheralRealtimeEnabled",
        "avgCpuStepUs",
        "avgPeripheralAdvanceUs",
        "avgLiveInputApplyUs",
        "waitSkipCount",
        "waitSkipInstructions",
        "waitSkipChargedSteps",
        "waitSkipCompressedSteps",
        "waitSkipCompressionRatio",
        "waitSkipKindCounts",
        "waitSkipKindInstructions",
        "waitSkipKindMaxInstructions",
        "idleBoostCount",
        "idleBoostCycles",
    ]
    return {name: metric_value(text, name) for name in names}


def key_state_from_status_text(status_text):
    key_state = {}
    for name in (
        "scan",
        "sample",
        "lastScanWrite",
        "lastSampleRead",
        "stateCa4c",
        "stateCa50",
        "stateCa70",
        "stateCa90",
    ):
        key_state[name] = metric_value(status_text, name)
    for name in (
        "scanWrites",
        "sampleReads",
        "sampleChanges",
        "pressEdges",
        "releaseEdges",
        "lastEdgeRow",
        "lastEdgeColumn",
        "lastEdgePressed",
    ):
        key_state[name] = metric_value(status_text, name)
    rows_match = re.search(r"\brows\s*:\s*\[([^\]]+)\]", status_text)
    if not rows_match:
        raise CheckFailure("keyState.rows missing from status")
    rows = []
    for raw in re.findall(r'"0x([0-9a-fA-F]{2})"', rows_match.group(1)):
        rows.append(int(raw, 16))
    if len(rows) != 8:
        raise CheckFailure(f"keyState.rows expected 8 rows, got {len(rows)}")
    key_state["rows"] = rows
    return key_state


def key_state_from_status(base_url):
    return key_state_from_status_text(read_status_text(base_url))


def post_input(base_url, body, client_us=None):
    client_us = now_us() if client_us is None else int(client_us)
    payload = body.encode("ascii")
    request = urllib.request.Request(
        url_join(base_url, "/input"),
        data=payload,
        method="POST",
        headers={
            "Content-Type": "text/plain",
            "X-Dream-Input-Client-Us": str(client_us),
        },
    )
    with urllib.request.urlopen(request, timeout=5.0) as response:
        data = json.loads(response.read().decode("utf-8"))
    data["transport"] = "http"
    data["clientUs"] = client_us
    return data


def wait_status_sample(base_url, delay=0.35):
    time.sleep(delay)
    return metrics_from_status(base_url)


def wait_status_counters(base_url, min_stdin_events, min_stamp_events, initial_delay=0.35, timeout_s=1.2,
                         poll_delay=0.05):
    time.sleep(initial_delay)
    deadline = time.monotonic() + timeout_s
    last_status = None
    while time.monotonic() < deadline:
        last_status = metrics_from_status(base_url)
        stdin_events = int(last_status.get("stdinInputEventCount") or 0)
        stamp_events = int(last_status.get("inputStampCount") or 0)
        if stdin_events >= min_stdin_events and stamp_events >= min_stamp_events:
            return last_status
        time.sleep(poll_delay)
    return last_status if last_status is not None else metrics_from_status(base_url)


def median(values):
    clean = sorted(value for value in values if value is not None)
    if not clean:
        return None
    mid = len(clean) // 2
    if len(clean) % 2:
        return clean[mid]
    return (clean[mid - 1] + clean[mid]) / 2.0


def percentile(values, ratio):
    clean = sorted(value for value in values if value is not None)
    if not clean:
        return None
    index = min(len(clean) - 1, max(0, int(round((len(clean) - 1) * ratio))))
    return clean[index]


def numeric_metric_values(records, name):
    values = []
    for record in records:
        value = record.get(name) if isinstance(record, dict) else None
        if isinstance(value, (int, float)):
            values.append(value)
    return values


def metric_stats(records, name):
    values = numeric_metric_values(records, name)
    if not values:
        return {"p50": None, "p95": None, "p99": None, "p999": None, "min": None, "max": None}
    return {
        "p50": median(values),
        "p95": percentile(values, 0.95),
        "p99": percentile(values, 0.99),
        "p999": percentile(values, 0.999),
        "min": min(values),
        "max": max(values),
    }


def input_sample_read_delta(result):
    explicit = int(result.get("sampleReadDelta") or 0)
    if explicit > 0:
        return explicit
    if result.get("sampleReadsUp") is not None and result.get("sampleReadsBefore") is not None:
        return int(result.get("sampleReadsUp") or 0) - int(result.get("sampleReadsBefore") or 0)
    if result.get("sampleReadsAfter") is not None and result.get("sampleReadsBefore") is not None:
        return int(result.get("sampleReadsAfter") or 0) - int(result.get("sampleReadsBefore") or 0)
    rhythm = result.get("hardwareRhythm") or {}
    if rhythm.get("sampleReadDeltaDuringHold") is not None:
        return int(rhythm.get("sampleReadDeltaDuringHold") or 0)
    return 0


def collect_status_samples(base_url, count=5, delay=0.35):
    samples = []
    for _ in range(count):
        time.sleep(delay)
        samples.append(metrics_from_status(base_url))
    return samples


def status_window_is_realtime(metrics):
    scale = metrics.get("peripheralTimeScale")
    fps = metrics.get("lcdcFramesPerSec")
    if not isinstance(scale, (int, float)) or not isinstance(fps, (int, float)):
        return False
    return 0.85 <= float(scale) <= 1.15 and 50.0 <= float(fps) <= 75.0


def status_window_score(metrics):
    scale = metrics.get("peripheralTimeScale")
    fps = metrics.get("lcdcFramesPerSec")
    scale_score = abs(float(scale) - 1.0) if isinstance(scale, (int, float)) else 1000.0
    fps_score = abs(float(fps) - 60.0) / 60.0 if isinstance(fps, (int, float)) else 1000.0
    return scale_score + fps_score


def collect_realtime_status_window(base_url, attempts=4, count=7, delay=0.2, retry_delay=0.25):
    best = None
    windows = []
    for attempt in range(1, attempts + 1):
        samples = collect_status_samples(base_url, count=count, delay=delay)
        metrics = median_status_metrics(samples)
        window = {
            "attempt": attempt,
            "samples": len(samples),
            "peripheralTimeScale": metrics.get("peripheralTimeScale"),
            "lcdcFramesPerSec": metrics.get("lcdcFramesPerSec"),
            "realtime": status_window_is_realtime(metrics),
        }
        windows.append(window)
        candidate = (status_window_score(metrics), samples, metrics, windows[:])
        if best is None or candidate[0] < best[0]:
            best = candidate
        if window["realtime"]:
            return samples, metrics, windows
        if attempt < attempts:
            time.sleep(retry_delay)
    _, samples, metrics, windows = best
    return samples, metrics, windows


def median_status_metrics(samples):
    selected = dict(samples[-1])
    numeric_names = [
        "stepsPerSec",
        "cyclesPerSec",
        "peripheralCyclesPerSec",
        "peripheralTimeScale",
        "lcdcFramesPerSec",
        "busAccessesPerSec",
        "busFetchesPerSec",
        "busReadsPerSec",
        "busWritesPerSec",
        "busRamAccessesPerSec",
        "busVramAccessesPerSec",
        "busSdramAccessesPerSec",
        "busExternalLowAccessesPerSec",
        "busRomAccessesPerSec",
        "busIoAccessesPerSec",
        "busUnknownRegionAccessesPerSec",
        "keyScanWritesPerSec",
        "keySampleReadsPerSec",
        "keySampleChangesPerSec",
        "lastActiveKeyScanWritesPerSec",
        "lastActiveKeySampleReadsPerSec",
        "lastActiveKeySampleChangesPerSec",
        "maxKeyScanWritesPerSec",
        "maxKeySampleReadsPerSec",
        "maxKeySampleChangesPerSec",
        "lastRawFrameWriteUs",
        "maxRawFrameWriteUs",
        "lastStatusWriteUs",
        "avgCpuStepUs",
        "avgPeripheralAdvanceUs",
        "avgLiveInputApplyUs",
        "waitSkipCount",
        "waitSkipInstructions",
        "waitSkipChargedSteps",
        "waitSkipCompressedSteps",
        "waitSkipCompressionRatio",
        "idleBoostCount",
        "idleBoostCycles",
    ]
    for name in numeric_names:
        values = [sample.get(name) for sample in samples if isinstance(sample.get(name), (int, float))]
        if values:
            selected[name] = median(values)
    return selected


def assert_between(value, low, high, label):
    if value is None or value < low or value > high:
        raise CheckFailure(f"{label} expected {low}..{high}, got {value}")


def assert_le(value, high, label):
    if value is None or value > high:
        raise CheckFailure(f"{label} expected <= {high}, got {value}")


def assert_true(value, label):
    if not value:
        raise CheckFailure(f"{label} expected true, got {value}")


def assert_non_negative(value, label):
    if value is None or value < 0:
        raise CheckFailure(f"{label} expected non-negative, got {value}")


def frame_signature(frame_meta):
    if not frame_meta:
        return None
    return {
        "width": int(frame_meta.get("width") or 0),
        "height": int(frame_meta.get("height") or 0),
        "bytes": int(frame_meta.get("bytes") or 0),
        "crc32": frame_meta.get("crc32"),
    }


def add_visual_state(states, name, frame_meta):
    signature = frame_signature(frame_meta)
    if signature:
        states[name] = signature


def collect_visual_states(startup, scenarios):
    states = {}
    if startup:
        add_visual_state(states, "startup.ready_frame", startup.get("readyFrame"))
    scenario_map = {name: result for name, result in scenarios}
    baseline = scenario_map.get("baseline", {})
    add_visual_state(states, "home.baseline", baseline.get("frame"))
    for name, result in scenario_map.items():
        visual = result.get("visual") if isinstance(result, dict) else None
        if not visual:
            continue
        add_visual_state(states, f"{name}.before", visual.get("before"))
        add_visual_state(states, f"{name}.hold", visual.get("hold"))
        add_visual_state(states, f"{name}.after", visual.get("after"))
    return states


def load_visual_baseline(path):
    baseline_path = Path(path)
    if not baseline_path.exists():
        return None
    with baseline_path.open("r", encoding="utf-8") as handle:
        return json.load(handle)


def write_visual_baseline(path, states):
    baseline_path = Path(path)
    baseline_path.parent.mkdir(parents=True, exist_ok=True)
    payload = {
        "version": 1,
        "states": states,
    }
    baseline_path.write_text(json.dumps(payload, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def assert_visual_baseline(states, baseline, strict_crc=True):
    expected_states = (baseline or {}).get("states", {})
    mismatches = []
    checked = 0
    for name, expected in expected_states.items():
        if name in UNSTABLE_VISUAL_BASELINE_STATES:
            continue
        actual = states.get(name)
        if actual is None:
            if name.startswith("startup."):
                continue
            mismatches.append(f"{name}: missing")
            continue
        checked += 1
        fields = ("width", "height", "bytes", "crc32") if strict_crc else ("width", "height", "bytes")
        for field in fields:
            if actual.get(field) != expected.get(field):
                mismatches.append(f"{name}.{field}: expected {expected.get(field)!r}, got {actual.get(field)!r}")
    if mismatches:
        raise CheckFailure("visual baseline mismatch: " + "; ".join(mismatches[:8]))
    return {
        "enabled": bool(expected_states),
        "checked": checked,
        "strictCrc": strict_crc,
    }


def parse_matrix_tokens(body):
    tokens = []
    for token in body.split():
        if token.startswith("key:"):
            parts = token.split(":")
            if len(parts) >= 5:
                tokens.append((int(parts[2]), int(parts[3])))
            continue
        if token.startswith("key6:") or token.startswith("tap:") or token.startswith("pen:"):
            continue
        parts = token.split(":")
        if len(parts) == 2 and all(part.isdigit() for part in parts):
            tokens.append((int(parts[0]), int(parts[1])))
    return tokens


def parse_key6_tokens(body):
    bits = []
    for token in body.split():
        if not token.startswith("key6:"):
            continue
        parts = token.split(":")
        if len(parts) == 2 and parts[1].isdigit():
            bits.append(int(parts[1]))
        elif len(parts) >= 4 and parts[2].isdigit():
            bits.append(int(parts[2]))
    return [bit for bit in bits if 0 <= bit < 8]


def key6_data_value(status_metrics):
    raw = status_metrics.get("key6Data")
    if isinstance(raw, str) and raw.startswith("0x"):
        return int(raw, 16)
    if isinstance(raw, int):
        return raw
    raise CheckFailure(f"key6Data missing or invalid: {raw!r}")


def assert_key6_bits(status_metrics, bits, pressed, label):
    value = key6_data_value(status_metrics)
    for bit in bits:
        is_pressed = (value & (1 << bit)) == 0
        if is_pressed != pressed:
            state = "pressed" if pressed else "released"
            raise CheckFailure(f"{label} expected KEY6 bit{bit} {state}, key6Data=0x{value:02x}")


def wait_for_key6_state(base_url, bits, pressed, label, timeout_s=1.0, delay=0.02):
    deadline = time.monotonic() + timeout_s
    last_status = None
    while time.monotonic() < deadline:
        last_status = metrics_from_status(base_url)
        try:
            assert_key6_bits(last_status, bits, pressed, label)
            return last_status
        except CheckFailure:
            time.sleep(delay)
    if last_status is not None:
        assert_key6_bits(last_status, bits, pressed, label)
    raise CheckFailure(f"{label} KEY6 state did not settle")


def assert_matrix_pressed(key_state, tokens, label):
    rows = key_state["rows"]
    for row, column in tokens:
        if row < 0 or row >= len(rows) or column < 0 or column >= 8:
            raise CheckFailure(f"{label} invalid matrix token {row}:{column}")
        if (rows[row] & (1 << column)) != 0:
            raise CheckFailure(f"{label} expected R{row}:C{column} pressed, rows={rows}")


def assert_matrix_released(key_state, tokens, label):
    rows = key_state["rows"]
    for row, column in tokens:
        if (rows[row] & (1 << column)) == 0:
            raise CheckFailure(f"{label} expected R{row}:C{column} released, rows={rows}")


def wait_for_matrix_state(base_url, tokens, pressed, label, timeout_s=1.0, delay=0.04):
    deadline = time.monotonic() + timeout_s
    last_state = None
    last_error = None
    while time.monotonic() < deadline:
        last_state = key_state_from_status(base_url)
        try:
            if pressed:
                assert_matrix_pressed(last_state, tokens, label)
            else:
                assert_matrix_released(last_state, tokens, label)
            return last_state
        except CheckFailure as exc:
            last_error = exc
            time.sleep(delay)
    if last_error is not None:
        raise last_error
    raise CheckFailure(f"{label} matrix state was not observed")


def wait_for_key_matrix_idle(base_url, label, timeout_s=3.0, stable_ms=180.0, delay=0.04):
    deadline = time.monotonic() + timeout_s
    previous_edges = None
    stable_since = None
    last_state = None
    while time.monotonic() < deadline:
        now = time.monotonic()
        last_state = key_state_from_status(base_url)
        rows = last_state.get("rows") or []
        all_released = len(rows) >= 8 and all(int(row) == 0xff for row in rows[:8])
        edges = (int(last_state.get("pressEdges") or 0), int(last_state.get("releaseEdges") or 0))
        if all_released:
            if edges != previous_edges or stable_since is None:
                stable_since = now
                previous_edges = edges
            elif (now - stable_since) * 1000.0 >= stable_ms:
                return last_state
        else:
            stable_since = None
            previous_edges = None
        time.sleep(delay)
    raise CheckFailure(f"{label} key matrix did not become idle; last={last_state}")


def assert_edge_count_delta(before, after, field, expected, label):
    before_value = int(before.get(field) or 0)
    after_value = int(after.get(field) or 0)
    delta = after_value - before_value
    if delta != expected:
        raise CheckFailure(f"{label} expected {field} to advance by {expected}, got {delta}")


def assert_edge_count_stable(before, after, field, label):
    assert_edge_count_delta(before, after, field, 0, label)


def assert_counter_advanced(before, after, field, label):
    before_value = int(before.get(field) or 0)
    after_value = int(after.get(field) or 0)
    if after_value <= before_value:
        raise CheckFailure(f"{label} expected {field} to advance, got {before_value}->{after_value}")


def wait_for_counter_advance(base_url, before, field, label, timeout_s=1.0, delay=0.02,
                             tokens=None, pressed=None, initial_state=None):
    before_value = int(before.get(field) or 0)
    deadline = time.monotonic() + timeout_s
    last_state = initial_state
    last_value = before_value
    while time.monotonic() < deadline:
        state = last_state if last_state is not None else key_state_from_status(base_url)
        last_state = None
        if tokens is not None and pressed is not None:
            if pressed:
                assert_matrix_pressed(state, tokens, label)
            else:
                assert_matrix_released(state, tokens, label)
        after_value = int(state.get(field) or 0)
        last_value = after_value
        if after_value > before_value:
            return state
        time.sleep(delay)
    raise CheckFailure(f"{label} expected {field} to advance, got {before_value}->{last_value}")


def assert_last_edge(key_state, tokens, pressed, label):
    row = key_state.get("lastEdgeRow")
    column = key_state.get("lastEdgeColumn")
    state = key_state.get("lastEdgePressed")
    if state is not pressed:
        raise CheckFailure(f"{label} expected lastEdgePressed={pressed}, got {state}")
    if (row, column) not in tokens:
        raise CheckFailure(f"{label} expected last edge in {tokens}, got {row}:{column}")


def raw_frame_capture(base_url):
    body, headers = read_url(base_url, f"frame.rgb?t={int(time.time() * 1000)}")
    width = int(headers.get("X-Dream-Frame-Width", "0"))
    height = int(headers.get("X-Dream-Frame-Height", "0"))
    frame = int(headers.get("X-Dream-Frame-Number", "0"))
    generation = int(headers.get("X-Dream-Frame-Generation", "0"))
    expected = width * height * 3
    if width != 240 or height != 160:
        raise CheckFailure(f"raw frame size expected 240x160, got {width}x{height}")
    if len(body) != expected:
        raise CheckFailure(f"raw frame bytes expected {expected}, got {len(body)}")
    if len(set(body)) < 2:
        raise CheckFailure("raw frame looks blank")
    return {
        "width": width,
        "height": height,
        "bytes": len(body),
        "frame": frame,
        "generation": generation,
        "crc32": f"{zlib.crc32(body) & 0xffffffff:08x}",
    }, body


def frame_looks_like_9288t_boot_prompt_rgb(data, width=240, height=160):
    def region(x0, y0, x1, y1):
        values = []
        for y in range(y0, y1):
            for x in range(x0, x1):
                offset = (y * width + x) * 3
                values.append(sum(data[offset:offset + 3]) // 3)
        count = max(1, len(values))
        return {
            "dark": sum(value < 40 for value in values) / count,
            "gray": sum(80 <= value <= 190 for value in values) / count,
            "white": sum(value > 220 for value in values) / count,
        }

    title = region(26, 36, 230, 58)
    modal = region(28, 36, 228, 127)
    content = region(34, 60, 214, 94)
    ok_button = region(92, 96, 146, 124)
    close_box = region(210, 37, 229, 56)
    score = 0.0
    score += 1.5 if title["dark"] > 0.45 else 0.0
    score += 1.0 if 0.15 <= title["gray"] <= 0.45 and title["white"] < 0.25 else 0.0
    score += 1.0 if modal["gray"] > 0.45 and modal["dark"] > 0.12 else 0.0
    score += 1.0 if content["gray"] > 0.55 and content["white"] < 0.25 else 0.0
    score += 1.5 if ok_button["dark"] > 0.35 and ok_button["gray"] > 0.25 else 0.0
    score += 0.8 if close_box["dark"] > 0.18 and close_box["white"] > 0.30 else 0.0
    modal_body = (
        modal["gray"] > 0.45 and modal["white"] < 0.35
        and content["gray"] > 0.55 and content["white"] < 0.25
    )
    return score >= 5.0 and modal_body, score


def raw_frame_check(base_url):
    meta, _ = raw_frame_capture(base_url)
    return meta


def read_socket_until(sock, marker, limit=65536):
    data = b""
    while marker not in data:
        chunk = sock.recv(1)
        if not chunk:
            break
        data += chunk
        if len(data) > limit:
            raise CheckFailure("websocket handshake response is too large")
    return data


def read_socket_exact(sock, size):
    chunks = []
    remaining = size
    while remaining > 0:
        chunk = sock.recv(remaining)
        if not chunk:
            raise CheckFailure("websocket closed before full frame arrived")
        chunks.append(chunk)
        remaining -= len(chunk)
    return b"".join(chunks)


def websocket_path(base_url, endpoint):
    parsed = urllib.parse.urlparse(base_url)
    if parsed.scheme not in ("http", "ws"):
        raise CheckFailure(f"unsupported websocket test scheme {parsed.scheme!r}")
    host = parsed.hostname or "127.0.0.1"
    port = parsed.port or 80
    path_prefix = parsed.path.rstrip("/")
    path = f"{path_prefix}{endpoint}" if path_prefix else endpoint
    return host, port, path


def websocket_handshake_request(host, port, path):
    key = base64.b64encode(os.urandom(16)).decode("ascii")
    return (
        f"GET {path} HTTP/1.1\r\n"
        f"Host: {host}:{port}\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        f"Sec-WebSocket-Key: {key}\r\n"
        "Sec-WebSocket-Version: 13\r\n"
        "\r\n"
    ).encode("ascii")


def assert_websocket_handshake(response, label):
    header_text = response.decode("iso-8859-1", "replace")
    if " 101 " not in header_text.split("\r\n", 1)[0]:
        raise CheckFailure(f"{label} websocket handshake failed: {header_text.splitlines()[0] if header_text else 'empty'}")


def read_websocket_payload(sock):
    first = read_socket_exact(sock, 2)
    opcode = first[0] & 0x0f
    masked = (first[1] & 0x80) != 0
    length = first[1] & 0x7f
    if length == 126:
        length = struct.unpack("!H", read_socket_exact(sock, 2))[0]
    elif length == 127:
        length = struct.unpack("!Q", read_socket_exact(sock, 8))[0]
    mask = read_socket_exact(sock, 4) if masked else b""
    payload = read_socket_exact(sock, length)
    if masked:
        payload = bytes(byte ^ mask[index % 4] for index, byte in enumerate(payload))
    return opcode, payload


def raw_frame_meta_from_websocket_payload(payload, check_pixels=True):
    if len(payload) < 20:
        raise CheckFailure("websocket raw frame payload missing header")
    width, height, frame, generation, payload_len = struct.unpack("<HHQII", payload[:20])
    data = payload[20:]
    expected_rgb = width * height * 3
    expected_2bpp = (width * height + 3) // 4
    if width != 240 or height != 160:
        raise CheckFailure(f"websocket raw frame size expected 240x160, got {width}x{height}")
    if payload_len == expected_2bpp and len(data) == expected_2bpp:
        frame_format = "gray2"
    elif payload_len == expected_rgb and len(data) == expected_rgb:
        frame_format = "rgb24"
    else:
        raise CheckFailure(
            f"websocket raw frame bytes expected {expected_2bpp} or {expected_rgb}, "
            f"got header={payload_len} body={len(data)}"
        )
    if check_pixels and len(set(data)) < 2:
        raise CheckFailure("websocket raw frame looks blank")
    meta = {
        "width": width,
        "height": height,
        "bytes": len(data),
        "format": frame_format,
        "frame": frame,
        "generation": generation,
        "messageBytes": len(payload),
    }
    if check_pixels:
        meta["crc32"] = f"{zlib.crc32(data) & 0xffffffff:08x}"
    return meta


def write_websocket_text(sock, text):
    payload = text.encode("utf-8")
    mask = os.urandom(4)
    masked = bytes(byte ^ mask[index % 4] for index, byte in enumerate(payload))
    if len(payload) < 126:
        header = bytes([0x81, 0x80 | len(payload)])
    elif len(payload) <= 0xffff:
        header = bytes([0x81, 0x80 | 126]) + struct.pack("!H", len(payload))
    else:
        header = bytes([0x81, 0x80 | 127]) + struct.pack("!Q", len(payload))
    sock.sendall(header + mask + masked)


def tune_low_latency_socket(sock):
    try:
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    except (AttributeError, OSError):
        pass


def connect_websocket(base_url, endpoint, label, timeout=5.0):
    host, port, path = websocket_path(base_url, endpoint)
    sock = socket.create_connection((host, port), timeout=timeout)
    try:
        tune_low_latency_socket(sock)
        sock.settimeout(timeout)
        sock.sendall(websocket_handshake_request(host, port, path))
        assert_websocket_handshake(read_socket_until(sock, b"\r\n\r\n"), label)
        return sock
    except Exception:
        sock.close()
        raise


def write_input_websocket_message(sock, body, client_us=None, release_on_close=False):
    client_us = now_us() if client_us is None else int(client_us)
    payload = json.dumps(
        {"body": body, "clientUs": client_us, "releaseOnClose": bool(release_on_close)},
        separators=(",", ":"),
    )
    write_websocket_text(sock, payload)
    return client_us


def websocket_input(base_url, body, client_us=None):
    with connect_websocket(base_url, "/input.ws", "input") as sock:
        client_us = write_input_websocket_message(sock, body, client_us=client_us)
    return {
        "ok": True,
        "stdin": True,
        "transport": "websocket",
        "clientUs": client_us,
    }


def send_input(base_url, body, require_websocket=True):
    try:
        return websocket_input(base_url, body)
    except Exception as exc:
        fallback = post_input(base_url, body)
        fallback["transport"] = "http-fallback"
        fallback["webSocketError"] = str(exc)
        if require_websocket:
            raise CheckFailure(f"input websocket failed; HTTP fallback was used: {exc}") from exc
        return fallback


def release_input_safely(base_url):
    try:
        return send_input(base_url, "", require_websocket=False)
    except Exception as exc:
        return {
            "ok": False,
            "transport": "release-failed",
            "error": str(exc),
        }


def websocket_frame_capture(base_url):
    with connect_websocket(base_url, "/frame.ws", "frame") as sock:
        opcode, payload = read_websocket_payload(sock)
        if opcode != 2:
            raise CheckFailure(f"expected binary websocket frame, got opcode {opcode}")
    return raw_frame_meta_from_websocket_payload(payload)


def numeric_stats(values):
    clean = [value for value in values if isinstance(value, (int, float))]
    if not clean:
        return {"p50": None, "p95": None, "p99": None, "p999": None, "min": None, "max": None}
    return {
        "p50": median(clean),
        "p95": percentile(clean, 0.95),
        "p99": percentile(clean, 0.99),
        "p999": percentile(clean, 0.999),
        "min": min(clean),
        "max": max(clean),
    }


def websocket_frame_interval_sample(base_url, duration_s=1.25, max_frames=120):
    frames = []
    intervals_ms = []
    advanced_intervals_ms = []
    duplicate_frame_count = 0
    started = time.monotonic()
    last_arrival = None
    with connect_websocket(base_url, "/frame.ws", "frame") as sock:
        while len(frames) < max_frames and (time.monotonic() - started) < duration_s:
            opcode, payload = read_websocket_payload(sock)
            if opcode != 2:
                raise CheckFailure(f"expected binary websocket frame during interval sample, got opcode {opcode}")
            arrived = time.monotonic()
            if last_arrival is not None:
                intervals_ms.append((arrived - last_arrival) * 1000.0)
            last_arrival = arrived
            frames.append(raw_frame_meta_from_websocket_payload(payload, check_pixels=(not frames)))
    frame_numbers = [int(frame.get("frame") or 0) for frame in frames]
    for interval_ms, left, right in zip(intervals_ms, frame_numbers, frame_numbers[1:]):
        if right > left:
            advanced_intervals_ms.append(interval_ms)
        elif right == left:
            duplicate_frame_count += 1
    frame_deltas = [
        right - left
        for left, right in zip(frame_numbers, frame_numbers[1:])
        if right >= left
    ]
    late_threshold_ms = 25.0
    frame_delta_total = (frame_numbers[-1] - frame_numbers[0]) if len(frame_numbers) >= 2 else 0
    if frame_delta_total < max(20, int(duration_s * 30)):
        raise CheckFailure(f"websocket LCDC frame advance too small: {frame_delta_total} over {duration_s}s")
    return {
        "durationMs": round((time.monotonic() - started) * 1000.0, 3),
        "frameCount": len(advanced_intervals_ms),
        "messageCount": len(frames),
        "duplicateFrameCount": duplicate_frame_count,
        "firstFrame": frame_numbers[0] if frame_numbers else None,
        "lastFrame": frame_numbers[-1] if frame_numbers else None,
        "frameDelta": frame_delta_total,
        "intervalMs": numeric_stats(advanced_intervals_ms),
        "messageIntervalMs": numeric_stats(intervals_ms),
        "frameDeltaStats": numeric_stats(frame_deltas),
        "lateThresholdMs": late_threshold_ms,
        "lateCount": sum(1 for value in advanced_intervals_ms if value > late_threshold_ms),
    }


def check_sustained_interactive_stability(base_url, duration_s=4.0):
    duration_s = max(0.0, float(duration_s))
    if duration_s <= 0:
        return {"enabled": False}
    input_pattern = [
        "7:7",
        "",
        "5:4",
        "",
        "key6:4 7:7",
        "",
    ]
    all_tokens = sorted({token for body in input_pattern for token in parse_matrix_tokens(body)})
    before_server = read_json(base_url, "/metrics")
    before_status = metrics_from_status(base_url)
    before_input_ws = int(before_server.get("input", {}).get("webSocket", {}).get("receiveCount") or 0)
    before_input_events = int(before_server.get("input", {}).get("eventCount") or 0)
    before_raw_ws = int(before_server.get("frame", {}).get("raw", {}).get("webSocket", {}).get("sendCount") or 0)
    intervals_ms = []
    advanced_intervals_ms = []
    frame_intervals = []
    advanced_frame_intervals = []
    frame_numbers = []
    duplicate_frame_count = 0
    bodies_sent = []
    last_arrival = None
    input_index = 0
    with (
        connect_websocket(base_url, "/input.ws", "sustained input") as input_sock,
        connect_websocket(base_url, "/frame.ws", "sustained frame") as frame_sock,
    ):
        frame_sock.settimeout(5.0)
        # Do not count either WebSocket handshake against the sampling window.
        # Opening the frame socket first also lets frames accumulate while the
        # input handshake completes, which can falsely look like a long frame
        # gap or leave only ~1 second of a requested 2-second sample.
        started = time.monotonic()
        next_input_at = started
        while time.monotonic() - started < duration_s:
            opcode, payload = read_websocket_payload(frame_sock)
            if opcode != 2:
                raise CheckFailure(f"sustained expected binary frame, got opcode {opcode}")
            arrived = time.monotonic()
            if last_arrival is not None:
                interval_ms = (arrived - last_arrival) * 1000.0
                intervals_ms.append(interval_ms)
            last_arrival = arrived
            meta = raw_frame_meta_from_websocket_payload(payload, check_pixels=(not frame_numbers))
            frame_number = int(meta.get("frame") or 0)
            if intervals_ms and frame_numbers:
                frame_delta = max(0, frame_number - frame_numbers[-1])
                frame_intervals.append({
                    "intervalMs": round(intervals_ms[-1], 3),
                    "fromFrame": frame_numbers[-1],
                    "toFrame": frame_number,
                    "frameDelta": frame_delta,
                })
                if frame_delta > 0:
                    advanced_intervals_ms.append(intervals_ms[-1])
                    advanced_frame_intervals.append(frame_intervals[-1])
                else:
                    duplicate_frame_count += 1
            frame_numbers.append(frame_number)
            while time.monotonic() >= next_input_at and time.monotonic() - started < duration_s:
                body = input_pattern[input_index % len(input_pattern)]
                write_input_websocket_message(input_sock, body)
                bodies_sent.append(body)
                input_index += 1
                next_input_at += 0.22
        write_input_websocket_message(input_sock, "")
        bodies_sent.append("")
    if all_tokens:
        matrix_up = wait_for_matrix_state(
            base_url,
            all_tokens,
            pressed=False,
            label="sustained final release",
            timeout_s=1.5,
        )
    else:
        matrix_up = key_state_from_status(base_url)
    after_status_samples, after_status, after_status_windows = collect_realtime_status_window(
        base_url,
        attempts=4,
        count=5,
        delay=0.2,
        retry_delay=0.25,
    )
    if not status_window_is_realtime(after_status):
        raise CheckFailure(
            "sustained runtime did not recover to realtime window: "
            f"lcdc={after_status.get('lcdcFramesPerSec')} "
            f"timeScale={after_status.get('peripheralTimeScale')}"
        )
    after_server = read_json(base_url, "/metrics")
    after_input_ws = int(after_server.get("input", {}).get("webSocket", {}).get("receiveCount") or 0)
    after_input_events = int(after_server.get("input", {}).get("eventCount") or 0)
    after_raw_ws = int(after_server.get("frame", {}).get("raw", {}).get("webSocket", {}).get("sendCount") or 0)
    input_ws_delta = after_input_ws - before_input_ws
    input_event_delta = after_input_events - before_input_events
    raw_ws_delta = after_raw_ws - before_raw_ws
    expected_inputs = len(bodies_sent)
    if input_ws_delta < expected_inputs or input_event_delta < expected_inputs:
        raise CheckFailure(
            "sustained input delivery failed: "
            f"expected {expected_inputs}, wsDelta={input_ws_delta}, eventDelta={input_event_delta}"
        )
    frame_delta_total = frame_numbers[-1] - frame_numbers[0] if len(frame_numbers) >= 2 else 0
    interval_stats = numeric_stats(advanced_intervals_ms)
    late_threshold_ms = 25.0
    late_count = sum(1 for value in advanced_intervals_ms if value > late_threshold_ms)
    late_ratio = late_count / max(1, len(advanced_intervals_ms))
    slow_intervals = sorted(advanced_frame_intervals, key=lambda item: item["intervalMs"], reverse=True)[:5]
    if len(frame_numbers) < max(20, int(duration_s * 30)):
        raise CheckFailure(f"sustained frame sample too small: {len(frame_numbers)} frames over {duration_s}s")
    if frame_delta_total < max(20, int(duration_s * 30)):
        raise CheckFailure(
            f"sustained LCDC frame advance too small: {frame_delta_total} over {duration_s}s"
        )
    if duplicate_frame_count:
        raise CheckFailure(f"sustained websocket duplicate frames: {duplicate_frame_count}")
    if interval_stats["p95"] is None or interval_stats["p95"] > 40.0:
        raise CheckFailure(
            f"sustained frame interval p95 too high: {interval_stats['p95']} "
            f"slow={slow_intervals}"
        )
    if interval_stats["max"] is None or interval_stats["max"] > 140.0:
        raise CheckFailure(
            f"sustained frame interval max too high: {interval_stats['max']} "
            f"slow={slow_intervals}"
        )
    if late_ratio > 0.25:
        raise CheckFailure(
            f"sustained late frame ratio too high: {late_count}/{len(intervals_ms)} "
            f"slow={slow_intervals}"
        )
    stdin_error = after_server.get("input", {}).get("stdinError")
    input_ws_error = after_server.get("input", {}).get("webSocket", {}).get("lastError")
    raw_ws_error = after_server.get("frame", {}).get("raw", {}).get("webSocket", {}).get("lastError")
    if stdin_error or input_ws_error or raw_ws_error:
        raise CheckFailure(
            f"sustained websocket errors: stdin={stdin_error!r} inputWs={input_ws_error!r} rawWs={raw_ws_error!r}"
        )
    return {
        "enabled": True,
        "durationMs": round((time.monotonic() - started) * 1000.0, 3),
        "inputBodiesSent": expected_inputs,
        "inputWebSocketReceiveDelta": input_ws_delta,
        "inputEventDelta": input_event_delta,
        "rawWebSocketSendDelta": raw_ws_delta,
        "frameCount": len(frame_numbers),
        "frameDelta": frame_delta_total,
        "duplicateFrameCount": duplicate_frame_count,
        "advancedFrameIntervalCount": len(advanced_intervals_ms),
        "intervalMs": interval_stats,
        "messageIntervalMs": numeric_stats(intervals_ms),
        "slowIntervals": slow_intervals,
        "lateThresholdMs": late_threshold_ms,
        "lateCount": late_count,
        "lateRatio": round(late_ratio, 4),
        "matrixUpRows": matrix_up.get("rows"),
        "beforeStatus": {
            "lcdcFramesPerSec": before_status.get("lcdcFramesPerSec"),
            "peripheralTimeScale": before_status.get("peripheralTimeScale"),
        },
        "afterStatus": {
            "lcdcFramesPerSec": after_status.get("lcdcFramesPerSec"),
            "peripheralTimeScale": after_status.get("peripheralTimeScale"),
            "lastInputBrowserToMatrixUs": after_status.get("lastInputBrowserToMatrixUs"),
            "lastInputServerToMatrixUs": after_status.get("lastInputServerToMatrixUs"),
        },
        "afterStatusWindows": after_status_windows,
        "afterStatusSampleCount": len(after_status_samples),
    }


def wait_for_preview_ready(base_url, timeout_s=60.0, min_raw_frames=3):
    started = time.monotonic()
    first_pid_ms = None
    first_raw_ms = None
    first_status_ms = None
    first_stable_clock_ms = None
    stable_clock_samples = 0
    clock_window = []
    first_frame_meta = None
    boot_prompt_score = 0.0
    boot_prompt_matches = 0
    last_error = ""
    last_metrics = None
    last_status_metrics = None
    while time.monotonic() - started < timeout_s:
        elapsed_ms = round((time.monotonic() - started) * 1000.0, 3)
        try:
            last_metrics = read_json(base_url, "/metrics")
            if last_metrics.get("pid") and first_pid_ms is None:
                first_pid_ms = elapsed_ms
            raw = last_metrics.get("frame", {}).get("raw", {})
            if (
                raw.get("enabled")
                and int(raw.get("width") or 0) == 240
                and int(raw.get("height") or 0) == 160
                and int(raw.get("bytes") or 0) in (9600, 115200)
                and int(raw.get("count") or 0) > 0
            ):
                if first_raw_ms is None:
                    first_raw_ms = elapsed_ms
                    try:
                        first_frame_meta = raw_frame_check(base_url)
                    except CheckFailure as exc:
                        last_error = str(exc)
            try:
                last_status_metrics = metrics_from_status(base_url)
                if last_status_metrics.get("mode") and first_status_ms is None:
                    first_status_ms = elapsed_ms
                clock_window.append(last_status_metrics)
                clock_window = clock_window[-9:]
                scale_median = median(numeric_metric_values(clock_window, "peripheralTimeScale"))
                fps_median = median(numeric_metric_values(clock_window, "lcdcFramesPerSec"))
                if (
                    len(clock_window) >= 5
                    and 0.85 <= float(scale_median or 0) <= 1.15
                    and 50.0 <= float(fps_median or 0) <= 75.0
                ):
                    stable_clock_samples = len(clock_window)
                    if first_stable_clock_ms is None:
                        first_stable_clock_ms = elapsed_ms
                else:
                    stable_clock_samples = 0
            except Exception as exc:
                last_error = str(exc)
            if first_raw_ms is not None and first_status_ms is not None:
                try:
                    prompt_meta, prompt_frame = raw_frame_capture(base_url)
                    prompt_visible, boot_prompt_score = frame_looks_like_9288t_boot_prompt_rgb(prompt_frame)
                    boot_prompt_matches = boot_prompt_matches + 1 if prompt_visible else 0
                    if boot_prompt_matches >= 2:
                        return {
                            "readyMs": elapsed_ms,
                            "firstPidMs": first_pid_ms,
                            "firstRawFrameMs": first_raw_ms,
                            "firstStatusMs": first_status_ms,
                            "firstStableClockMs": first_stable_clock_ms,
                            "stableClockSamples": stable_clock_samples,
                            "pid": last_metrics.get("pid"),
                            "rawCount": raw.get("count"),
                            "firstFrame": first_frame_meta,
                            "readyFrame": prompt_meta,
                            "status": last_status_metrics,
                            "bootPromptVisible": True,
                            "bootPromptScore": boot_prompt_score,
                        }
                except Exception as exc:
                    last_error = str(exc)
            if (
                first_pid_ms is not None
                and first_raw_ms is not None
                and first_status_ms is not None
                and int(raw.get("count") or 0) >= min_raw_frames
                and stable_clock_samples >= 3
            ):
                try:
                    ready_frame_meta = raw_frame_check(base_url)
                except CheckFailure as exc:
                    last_error = str(exc)
                    time.sleep(0.1)
                    continue
                return {
                    "readyMs": elapsed_ms,
                    "firstPidMs": first_pid_ms,
                    "firstRawFrameMs": first_raw_ms,
                    "firstStatusMs": first_status_ms,
                    "firstStableClockMs": first_stable_clock_ms,
                    "stableClockSamples": stable_clock_samples,
                    "pid": last_metrics.get("pid"),
                    "rawCount": raw.get("count"),
                    "firstFrame": first_frame_meta,
                    "readyFrame": ready_frame_meta,
                    "status": last_status_metrics,
                }
        except Exception as exc:
            last_error = str(exc)
        time.sleep(0.1)
    raise CheckFailure(f"preview did not become ready within {timeout_s:.1f}s: {last_error}")


def dismiss_boot_prompt_for_regression(base_url, timeout_s=45.0):
    deadline = time.monotonic() + timeout_s
    prompt_score = 0.0
    prompt_detected = False
    consecutive_matches = 0
    while time.monotonic() < deadline:
        _meta, frame = raw_frame_capture(base_url)
        matched, prompt_score = frame_looks_like_9288t_boot_prompt_rgb(frame)
        consecutive_matches = consecutive_matches + 1 if matched else 0
        if consecutive_matches >= 2:
            prompt_detected = True
            break
        time.sleep(0.25)
    if not prompt_detected:
        return {"detected": False, "score": prompt_score, "cleared": True}

    # The firmware paints this modal before the owning task finishes its
    # autostart lookup and begins sampling the keyboard.  A confirmation sent
    # during that visible-but-not-ready gap is legitimately ignored.  Use the
    # same observed readiness boundary as the optional product-side helper,
    # while keeping the actual dismissal on ordinary matrix input.
    settled_steps = 0
    settle_deadline = min(deadline, time.monotonic() + 12.0)
    while time.monotonic() < settle_deadline:
        try:
            settled_steps = int(metrics_from_status(base_url).get("executedSteps") or 0)
            if settled_steps >= 26_000_000:
                break
        except (CheckFailure, OSError, ValueError):
            pass
        time.sleep(0.2)

    # Match the product's bounded manual-confirmation sequence: Enter wakes
    # and advances the deferred owner task; repeated Exit pulses handle a
    # modal that was painted before its keyboard loop became ready.
    keys = ((5, 4), (4, 4), (4, 4), (4, 4))
    attempts = 0
    for row, column in keys:
        attempts += 1
        post_input(base_url, f"key:{now_us()}:{row}:{column}:260")
        clear_deadline = time.monotonic() + 4.0
        while time.monotonic() < clear_deadline:
            time.sleep(0.25)
            _meta, frame = raw_frame_capture(base_url)
            matched, prompt_score = frame_looks_like_9288t_boot_prompt_rgb(frame)
            if not matched:
                return {
                    "detected": True,
                    "score": prompt_score,
                    "cleared": True,
                    "attempts": attempts,
                    "settledSteps": settled_steps,
                }
    raise CheckFailure(
        f"boot date prompt did not clear through normal input after {attempts} attempts; score={prompt_score:.3f}"
    )


def reset_preview(base_url, startup_timeout_s=60.0, dismiss_boot_prompt=True):
    reset_started = time.monotonic()
    response = post_json(base_url, "/reset")
    if not response.get("ok"):
        raise CheckFailure(f"reset failed: {response}")
    set_live_status_enabled(base_url, True)
    ready = wait_for_preview_ready(base_url, timeout_s=startup_timeout_s)
    if dismiss_boot_prompt:
        ready["bootPromptInput"] = dismiss_boot_prompt_for_regression(
            base_url,
            timeout_s=startup_timeout_s,
        )
        ready["afterBootPrompt"] = wait_for_preview_ready(base_url, timeout_s=startup_timeout_s)
    ready["resetResponse"] = response
    ready["resetTotalMs"] = round((time.monotonic() - reset_started) * 1000.0, 3)
    return ready


def wait_for_raw_frame_number(base_url, minimum=180, timeout_s=8.0):
    deadline = time.monotonic() + timeout_s
    last_frame = None
    while time.monotonic() < deadline:
        try:
            raw = read_json(base_url, "/metrics").get("frame", {}).get("raw", {})
            last_frame = int(raw.get("frame") or 0)
            if last_frame >= minimum:
                return last_frame
        except Exception:
            pass
        time.sleep(0.2)
    return last_frame


def wait_for_boot_prompt_auto_clear(base_url, timeout_s=45.0):
    deadline = time.monotonic() + timeout_s
    last_state = None
    while time.monotonic() < deadline:
        metrics = read_json(base_url, "/metrics")
        last_state = metrics.get("bootPromptAutoClear", {})
        if not last_state.get("enabled") or last_state.get("cleared"):
            return last_state
        error = str(last_state.get("lastError") or "")
        if error and error not in {
            "boot prompt still visible after auto-clear keys",
        }:
            raise CheckFailure(f"boot prompt auto-clear failed: {last_state}")
        time.sleep(0.2)
    raise CheckFailure(f"boot prompt auto-clear did not settle within {timeout_s:.1f}s: {last_state}")


def reset_preview_with_frame_websocket_survival(base_url, startup_timeout_s=60.0):
    # The firmware may legitimately be in SLEEP when this reset-survival test
    # begins.  The HTTP server still owns a complete cached frame, so requiring
    # live LCDC advancement here would turn a valid idle state into a timeout.
    # Pulse a bounded one-shot key first, then validate the cached WebSocket
    # frame before the actual reset below.
    wake_id = now_us()
    post_input(base_url, f"key:{wake_id}:7:7:100")
    time.sleep(0.1)
    warmup_error = None
    for _attempt in range(5):
        try:
            websocket_frame_capture(base_url)
            warmup_error = None
            break
        except (CheckFailure, OSError, TimeoutError) as exc:
            warmup_error = exc
            time.sleep(0.25)
    if warmup_error is not None:
        raise CheckFailure(f"frame websocket did not stabilize before reset: {warmup_error}")
    wait_for_raw_frame_number(base_url)
    tokens = parse_matrix_tokens("7:7")
    survival_ready = None
    frame_survival = None
    input_survival = None
    with (
        connect_websocket(base_url, "/frame.ws", "frame reset-survival") as frame_sock,
        connect_websocket(base_url, "/input.ws", "input reset-survival") as input_sock,
    ):
        opcode, payload = read_websocket_payload(frame_sock)
        if opcode != 2:
            raise CheckFailure(f"expected binary websocket frame before reset, got opcode {opcode}")
        before_frame = raw_frame_meta_from_websocket_payload(payload, check_pixels=False)
        before_number = int(before_frame.get("frame") or 0)
        survival_ready = reset_preview(base_url, startup_timeout_s=startup_timeout_s)
        frame_sock.settimeout(2.0)
        deadline = time.monotonic() + 12.0
        frames_read = 0
        after_frame = None
        while time.monotonic() < deadline:
            try:
                opcode, payload = read_websocket_payload(frame_sock)
            except socket.timeout:
                continue
            if opcode != 2:
                continue
            frames_read += 1
            candidate = raw_frame_meta_from_websocket_payload(payload, check_pixels=False)
            candidate_number = int(candidate.get("frame") or 0)
            if candidate_number < before_number:
                after_frame = candidate
                break
        if after_frame is None:
            raise CheckFailure(
                "pre-reset frame websocket did not receive a post-reset frame "
                f"within 12s; before={before_number} framesRead={frames_read}"
            )
        before_server = read_json(base_url, "/metrics")
        before_input_ws = int(before_server.get("input", {}).get("webSocket", {}).get("receiveCount") or 0)
        before_input_events = int(before_server.get("input", {}).get("eventCount") or 0)
        write_input_websocket_message(input_sock, "7:7")
        matrix_down = wait_for_matrix_state(
            base_url,
            tokens,
            pressed=True,
            label="pre-reset input websocket post-reset hold",
            timeout_s=1.2,
        )
        write_input_websocket_message(input_sock, "")
        matrix_up = wait_for_matrix_state(
            base_url,
            tokens,
            pressed=False,
            label="pre-reset input websocket post-reset release",
            timeout_s=1.2,
        )
        after_server = read_json(base_url, "/metrics")
        after_input_ws = int(after_server.get("input", {}).get("webSocket", {}).get("receiveCount") or 0)
        after_input_events = int(after_server.get("input", {}).get("eventCount") or 0)
        input_ws_delta = after_input_ws - before_input_ws
        input_event_delta = after_input_events - before_input_events
        if input_ws_delta < 2 or input_event_delta < 2:
            raise CheckFailure(
                "pre-reset input websocket did not deliver post-reset press/release: "
                f"wsDelta={input_ws_delta} eventDelta={input_event_delta}"
            )
        frame_survival = {
            "checked": True,
            "beforeFrame": before_frame,
            "afterFrame": after_frame,
            "framesReadAfterReset": frames_read,
        }
        input_survival = {
            "checked": True,
            "webSocketReceiveDelta": input_ws_delta,
            "eventDelta": input_event_delta,
            "matrixDownRows": matrix_down.get("rows"),
            "matrixUpRows": matrix_up.get("rows"),
        }
    ready = reset_preview(base_url, startup_timeout_s=startup_timeout_s)
    ready["bootPromptAutoClear"] = wait_for_boot_prompt_auto_clear(
        base_url,
        timeout_s=max(45.0, startup_timeout_s),
    )
    ready["survivalReset"] = {
        "readyMs": survival_ready.get("readyMs") if survival_ready else None,
        "resetTotalMs": survival_ready.get("resetTotalMs") if survival_ready else None,
        "pid": survival_ready.get("pid") if survival_ready else None,
    }
    ready["frameWebSocketResetSurvival"] = frame_survival
    ready["inputWebSocketResetSurvival"] = input_survival
    return ready


def raw_frame_diff(before, after):
    before_meta, before_body = before
    after_meta, after_body = after
    if before_meta["width"] != after_meta["width"] or before_meta["height"] != after_meta["height"]:
        raise CheckFailure(
            f"frame size changed from {before_meta['width']}x{before_meta['height']} "
            f"to {after_meta['width']}x{after_meta['height']}"
        )
    byte_diff = 0
    abs_delta_sum = 0
    for left, right in zip(before_body, after_body):
        delta = abs(left - right)
        if delta:
            byte_diff += 1
            abs_delta_sum += delta
    pixel_diff = 0
    for index in range(0, min(len(before_body), len(after_body)), 3):
        if before_body[index:index + 3] != after_body[index:index + 3]:
            pixel_diff += 1
    frame_delta = int(after_meta["frame"]) - int(before_meta["frame"])
    return {
        "frameDelta": frame_delta,
        "byteDiff": byte_diff,
        "pixelDiffApprox": pixel_diff,
        "meanAbsChannelDelta": round(abs_delta_sum / max(1, len(before_body)), 3),
        "sameCrc": before_meta["crc32"] == after_meta["crc32"],
    }


def check_screen_preview_layout_contract():
    html_path = Path(__file__).resolve().parent / "screen_preview.html"
    html = html_path.read_text(encoding="utf-8")
    def css_block(selector):
        match = re.search(rf"(?m)^\s*{re.escape(selector)}\s*\{{(?P<body>.*?)^\s*\}}", html, re.DOTALL)
        return match.group("body") if match else ""

    viewport_css = css_block(".viewport")
    screen_zone_css = css_block(".screen-zone")
    screen_wrap_css = css_block(".screen-wrap")
    canvas_css = css_block("canvas")
    keyboard_zone_css = css_block(".keyboard-zone")
    keyboard_panel_css = css_block(".keyboard-panel")
    aside_css = css_block("aside")
    cpu_monitor_css = css_block(".cpu-monitor")
    cpu_monitor_is_global = bool(re.search(
        r"@media \(max-width: 880px\)\s*\{.*?body\.show-diagnostics \.screen-wrap\s*\{.*?\}\s*\}"
        r"\s*\.cpu-monitor\s*\{",
        html,
        re.DOTALL,
    ))
    keymap_pairs = re.findall(r'\["([^"]+)",\s*"([0-7]:[0-7])"\]', html)
    keymap_codes = [code for code, _matrix in keymap_pairs]
    keymap_matrices = {matrix for _code, matrix in keymap_pairs}
    duplicate_keymap_codes = sorted(
        code for code, count in collections.Counter(keymap_codes).items() if count > 1
    )
    keymap_by_code = {code: matrix for code, matrix in keymap_pairs}
    expected_key_aliases = {
        "ArrowUp": "6:5",
        "Numpad8": "6:5",
        "PageUp": "3:5",
        "PageDown": "7:5",
        "ArrowLeft": "6:4",
        "ArrowRight": "7:7",
        "Escape": "4:4",
        "Backspace": "1:4",
        "Delete": "1:4",
        "Insert": "2:4",
        "Slash": "3:4",
        "F5": "0:4",
        "F6": "3:6",
        "F8": "2:4",
        "F11": "7:6",
        "F12": "2:3",
        "Pause": "3:7",
        "Semicolon": "0:4",
        "Quote": "3:6",
    }
    key_alias_mismatches = {
        code: keymap_by_code.get(code)
        for code, matrix in expected_key_aliases.items()
        if keymap_by_code.get(code) != matrix
    }
    checks = {
        "standaloneFat16ManagerLayout": (
            'body.standalone-files .file-manager' in html
            and 'params.get("standaloneFiles") === "1"' in html
            and 'fetch("/api/files/shutdown", { method: "POST", keepalive: true })' in html
            and 'window.addEventListener("pagehide", shutdownStandaloneFileManager)' in html
            and 'fileManagerClose.textContent = "关闭文件管理"' in html
        ),
        "diagnosticsHiddenByDefault": "aside {\n      display: none;" in html,
        "diagnosticsShownByClass": "body.show-diagnostics aside {\n      display: grid;" in html,
        "keyboardScrolls": ".keyboard-zone" in html and "overflow-x: auto;" in html and "overflow-y: auto;" in html,
        "keyboardOverflowLeftAnchored": (
            "min-width: 0;" in keyboard_zone_css
            and "min-height: 0;" in keyboard_zone_css
            and "width: 100%;" in keyboard_zone_css
            and "display: block;" in keyboard_zone_css
            and ".keyboard-panel {\n      width: min(100%, 980px);\n      min-width: 720px;\n      margin: 0 auto;" in html
            and "justify-items:" not in keyboard_panel_css
        ),
        "visibleStableScrollbars": (
            "scrollbar-gutter: stable both-edges;" in html
            and "scrollbar-color: #8d9386 #dfe3da;" in html
            and ".viewport::-webkit-scrollbar" in html
            and ".keyboard-zone::-webkit-scrollbar" in html
            and "aside::-webkit-scrollbar" in html
            and "overflow-x: hidden;" in html
            and "scrollbar-gutter: stable;" in html
        ),
        "stableHeaderControls": (
            "#status {\n      width: 108px;\n      flex: 0 0 108px;" in html
            and "text-overflow: ellipsis;" in html
            and ".header-actions {\n      display: flex;\n      align-items: center;\n      justify-content: center;\n      gap: 10px;\n      flex: 0 0 auto;" in html
            and ".utility-button {\n      width: 110px;" in html
            and "#status {\n        width: auto;\n        min-width: 0;\n        flex-basis: auto;" in html
            and "grid-template-columns: repeat(4, minmax(0, 1fr)) 108px;" in html
        ),
        "displayKeyboardNoOverlayFlow": (
            "display: flex;" in viewport_css
            and "flex-direction: column;" in viewport_css
            and "overflow-y: auto;" in viewport_css
            and "align-items: stretch;" in viewport_css
            and "isolation: isolate;" in viewport_css
            and "display: grid;" in screen_zone_css
            and "overflow: hidden;" in screen_zone_css
            and "flex: 0 0 auto;" in screen_zone_css
            and "align-self: stretch;" in screen_zone_css
            and "justify-self: stretch;" in screen_zone_css
            and "max-height: none;" in keyboard_zone_css
            and "flex: 1 1 320px;" in keyboard_zone_css
            and "display: block;" in keyboard_zone_css
            and "align-self: stretch;" in keyboard_zone_css
            and "justify-self: stretch;" in keyboard_zone_css
            and "overflow-y: auto;" in keyboard_zone_css
            and "position:" not in (screen_zone_css + keyboard_zone_css + keyboard_panel_css)
        ),
        "browserLayoutSelfCheckEntry": (
            "function collectLayoutSnapshot()" in html
            and "window.DREAM9288T_PREVIEW_LAYOUT_SNAPSHOT = collectLayoutSnapshot;" in html
            and "screenBeforeKeyboard" in html
            and "screenWrapInsideScreenZone" in html
            and "keyboardPanelStartsInsideZone" in html
            and "keyboardScrollsWhenOverflowing" in html
            and "diagnosticsSeparated" in html
            and "bodyDoesNotScroll" in html
            and "screenUsesIntegerScale" in html
        ),
        "diagnosticsWidthStable": (
            "width: 340px;" in aside_css
            and "min-width: 0;" in aside_css
            and "max-height: calc(100vh - 56px);" in aside_css
            and "overflow-y: scroll;" in aside_css
            and "contain: layout paint;" in aside_css
        ),
        "lcdPanelHasNoSyntheticPixelGrid": (
            "position: relative;" in screen_wrap_css
            and "overflow: hidden;" in screen_wrap_css
            and ".screen-wrap::before" not in html
            and ".screen-wrap::after" not in html
            and "repeating-linear-gradient" not in html
            and "mix-blend-mode: multiply;" not in html
            and "z-index: 1;" in canvas_css
            and "image-rendering: pixelated;" in canvas_css
        ),
        "lcdPanelUsesLockedComfortableSize": (
            "width: 480px;" in screen_wrap_css
            and "height: 320px;" in screen_wrap_css
            and "max-width: none;" in screen_wrap_css
            and "aspect-ratio: 3 / 2;" in screen_wrap_css
            and "border: 0;" in screen_wrap_css
            and "outline: 1px solid #20241d;" in screen_wrap_css
            and ".screen-wrap,\n      body.show-diagnostics .screen-wrap {\n        width: 240px;" in html
            and "height: 160px;" in html
            and "width: min(960px" not in screen_wrap_css
            and "calc(48vh" not in screen_wrap_css
        ),
        "pageCreditsAuthors": (
            "<title>Dream9288T Preview2</title>" in html
            and "<h1>Dream9288T Preview2</h1>" in html
            and '<div class="author-credit">Developed by 钳工、GaryLee</div>' in html
        ),
        "aboutCardCarriesApprovedStatement": (
            'id="aboutToggle" class="utility-button"' in html
            and 'id="aboutOverlay" class="about-overlay"' in html
            and "写给每一位打开 Dream9288T 的人" in html
            and "关于项目的使用与发布" in html
            and "我决定开发 Dream9288T" in html
            and "我暂不向公众开放本项目源代码" in html
            and 'class="about-signature"' in html
            and "Gary.Lee" in html
            and 'datetime="2026-07-15"' in html
            and "text-indent: 2em;" in html
            and "永久停止后续公开版本的更新与发布" in html
            and "如 BBK 原开发者希望了解项目实现" not in html
            and "function setAboutVisible(visible)" in html
        ),
        "compactCpuMonitorToggle": (
            'id="cpuMonitorToggle" class="utility-button"' in html
            and 'id="cpuMonitor" class="cpu-monitor"' in html
            and 'class="cpu-data-grid"' in html
            and 'id="cpuScope"' not in html
            and "function setCpuMonitorVisible(visible)" in html
            and "function updateCpuMonitor(data)" in html
            and 'id="cpuInstruction" class="cpu-instruction"' in html
            and "data.instruction || {}" in html
            and 'id="deviceToggle"' not in html
        ),
        "powerControlsUseFirmwareKeyPath": (
            'data-matrix="4:7" data-min-hold-ms="900">Power' in html
            and 'pressMatrix(matrix, `pointer:${event.pointerId}:${matrix}`);' in html
            and 'releaseInputSource(`pointer:${event.pointerId}:${matrix}`, minHoldMs);' in html
            and 'screen.style.opacity = currentDeviceState.powered' not in html
        ),
        "cpuMonitorStyledOnDesktop": (
            cpu_monitor_is_global
            and "width: min(760px, 100%);" in cpu_monitor_css
            and "display: none;" in cpu_monitor_css
            and "body.show-cpu .cpu-monitor" in html
        ),
        "cpuMonitorUsesMeasuredActivity": (
            'data-signal="run"' in html
            and 'data-signal="peripheral"' in html
            and 'data-signal="audio"' in html
            and 'id="cpuLiveBus"' in html
            and 'id="cpuLiveFetch"' in html
            and "metrics.busAccessesPerSec" in html
            and "metrics.busFetchesPerSec" in html
            and "executedSteps || 0)) % cpuPipelineStages.length" not in html
        ),
        "keyboardAddressesOnlyInDiagnostics": (
            "font-size: 15px;" in html
            and ".kbd-key small {\n      display: none;" in html
            and "body.show-diagnostics .kbd-key small {\n      display: block;" in html
            and "<span>EPSON S1C33L05</span>" in html
        ),
        "audioUsesLowLatencyFormatAwareDecode": (
            "const audioDecodeQuietMsByKind = Object.freeze({ 1: 260, 2: 180, 3: 500, 4: 180, 5: 180 });" in html
            and "function audioDecodeQuietMs(kind = audioKind)" in html
            and "const audioWavWholeStreamPlayback = true;" in html
            and "audioDecodeQuietMs() + audioDecodeRetryCount * 300" in html
        ),
        "audioWholeStreamProtectsContinuity": (
            "audioDecodeChunks.length && audioKind" in html
            and "decodeBufferedAudio();" in html
            and "Number(audioKind || kind || 0) === 2 && audioWavWholeStreamPlayback" in html
        ),
        "physicalKeyboardMatrixCoverage": len(keymap_matrices) >= 55,
        "physicalKeyboardNoDuplicateCodes": not duplicate_keymap_codes,
        "physicalKeyboardAliasTargets": not key_alias_mismatches,
        "physicalKeyboardGridColumns": (
            "grid-template-columns: 1.7fr repeat(10, minmax(42px, 1fr));" in html
            and "grid-template-columns: repeat(4, minmax(42px, 1fr)) 1.9fr 3fr repeat(3, minmax(42px, 1fr));" in html
        ),
        "compactKeyboardFitsNarrowViewport": (
            "@media (max-width: 880px)" in html
            and ".keyboard-panel {\n        width: 100%;\n        min-width: 0;" in html
            and ".top-buttons {\n        grid-template-columns: repeat(6, minmax(34px, 1fr));" in html
            and ".keyboard-row.k12 {\n        grid-template-columns: repeat(12, minmax(24px, 1fr));" in html
            and ".keyboard-row.k8 {\n        grid-template-columns: repeat(4, minmax(24px, 1fr)) 1.6fr 2.1fr repeat(3, minmax(24px, 1fr));" in html
            and ".kbd-key {\n        min-height: 34px;" in html
        ),
        "hiddenDiagnosticsDomWritesPaused": (
            "function updateInputMetric()" in html
            and "function updateWritesMetric()" in html
            and "if (!diagnosticsVisible) {\n        return;\n      }\n      setText(inputMetric" in html
            and "if (!diagnosticsVisible) {\n        return;\n      }\n      setText(writes" in html
            and "if (diagnosticsVisible) {\n          writesClientMetric = `client gap" in html
        ),
        "liveStatusDiskWritesArePanelDriven": (
            'fetch("/api/live-status", {' in html
            and "const liveStatusEnabled = diagnosticsVisible || cpuMonitorVisible;" in html
            and 'body: `enabled=${liveStatusEnabled ? "1" : "0"}`' in html
        ),
        "browserDecodesNative2bppFrames": (
            "const packed2bppLength = Math.ceil(width * height / 4);" in html
            and "const packed2bpp = availableLength === packed2bppLength;" in html
            and "packed[pixel >> 2]" in html
            and ") & 3) * 85" in html
        ),
        "shiftUsesKey6": (
            'data-key6="4">Shift<small>K6.4</small>' in html
            and "const key6Nodes = Array.from(document.querySelectorAll(\"[data-key6]\"));" in html
            and "const key6Map = new Map([" in html
            and '["ShiftLeft", "4"]' in html
            and '["ShiftRight", "4"]' in html
            and "function key6Token(bit)" in html
            and "return `key6:${bit}`;" in html
        ),
        "editableFocusDoesNotCaptureKeys": (
            "function isEditableTarget(target)" in html
            and "if (isEditableTarget(event.target))" in html
        ),
        "inputWebSocketSendFallsBack": (
            "inputSocket.send(JSON.stringify({ clientUs, body, releaseOnClose: true }))" in html
            and "scheduleInputSocketReconnect();" in html
            and "return false;\n      }\n    }\n\n    function requestImageFrame" in html
        ),
        "inputWebSocketReleaseOnClose": (
            "releaseOnClose: true" in html
        ),
        "inputSocketOpenOnlyResendsActiveBody": (
            "if (inputBody()) {\n          sendInput(true);\n        }" in html
            and "ensureInputSocket();\n    sendInput(true);\n    ensureFrameSocket();" not in html
            and "ensureInputSocket();\n        ensureFrameSocket();\n        ensureAudioSocket();" in html
        ),
        "inputHttpFallbackExists": (
            "function sendInputHttp(body, clientUs, keepalive = true)" in html
            and 'fetch("/input", {' in html
            and "keepalive" in html
        ),
        "activeInputPeriodicResend": (
            "let activeInputResendTimer = 0;" in html
            and "const activeInputResendMs = 80;" in html
            and "function scheduleActiveInputResend()" in html
            and "function clearActiveInputResend()" in html
            and "if (inputBody()) {\n          sendInput(true);" in html
            and "clearActiveInputResend();" in html
        ),
        "pointerTapPulseAssistDefault": (
            "let pulseAssistEnabled = true;" in html
            and "if (params.has(\"pulse\"))" in html
            and "pulseAssistEnabled = params.get(\"pulse\") !== \"0\";" in html
            and "queueKeyPulse(matrix);" in html
        ),
        "pageLifecycleReleasesInputs": (
            "function releaseAllInputs(lifecycle = false)" in html
            and "function sendReleaseBeacon()" in html
            and "navigator.sendBeacon(\"/input\", blob)" in html
            and 'window.addEventListener("blur", () => releaseAllInputs(false));' in html
            and 'window.addEventListener("pagehide", () => {' in html
            and 'window.addEventListener("beforeunload", () => {' in html
            and "releasePreviewSession();" in html
            and 'document.addEventListener("visibilitychange"' in html
            and 'document.visibilityState === "hidden"' in html
            and "releaseAllInputs(true);" in html
        ),
        "inactivePreviewPausesRawFrameStream": (
            "let previewWindowActive = true;" in html
            and "previewWindowActive = false;" in html
            and 'window.addEventListener("focus", () => {' in html
            and "closeFrameSocket();" in html
            and "!previewWindowActive || document.visibilityState === \"hidden\"" in html
        ),
        "sourceTrackedInputState": (
            "const activeInputs = new Map();" in html
            and "function syncPressedFromSources()" in html
            and "activeInputs.set(source, matrix)" in html
            and "activeInputs.delete(source)" in html
            and "const source = `key:${event.code}`;" in html
            and "pressMatrix(matrix, `pointer:${event.pointerId}:${matrix}`)" in html
            and "releaseInputSource(`pointer:${event.pointerId}:${matrix}`, minHoldMs)" in html
            and "releaseTimers.get(source)" in html
            and "keyDownAt.set(source" in html
        ),
        "pointerCaptureReleaseGuards": (
            "function capturePointerSource(node, event)" in html
            and "try {\n        node.setPointerCapture(event.pointerId);" in html
            and "function releasePointerInputs(pointerId, minHoldMs = pointerMinHoldMs)" in html
            and "const prefix = `pointer:${pointerId}:`;" in html
            and "releaseTimers.has(source)" in html
            and 'node.addEventListener("pointercancel", event => {' in html
            and 'node.addEventListener("lostpointercapture", event => releasePointerInputs(event.pointerId));' in html
            and "releasePointerInputs(event.pointerId);" in html
        ),
        "physicalKeyRepeatIdempotent": (
            "if (activeInputs.get(source) === matrix) {\n        return false;\n      }" in html
            and "if (changed) {\n        updateKeyUi();\n        sendInput(true);\n      }" in html
            and "window.addEventListener(\"keydown\", event => handleKey(event, true), true);" in html
            and "window.addEventListener(\"keyup\", event => handleKey(event, false), true);" in html
        ),
        "key6MapUsesExplicitPresence": (
            "if (key6Map.has(event.code))" in html
            and "const key6Bit = key6Map.get(event.code);" in html
        ),
        "mobileDiagnosticsSingleColumn": (
            "@media (max-width: 880px)" in html
            and "body.show-diagnostics main {\n        grid-template-columns: minmax(0, 1fr);" in html
            and "grid-template-rows: minmax(0, 1fr) minmax(180px, 35vh);" in html
        ),
        "mobileDiagnosticsViewportRows": "body.show-diagnostics .screen-wrap" in html,
        "frameJankDiagnostics": (
            "frameSocketLateGapMs" in html
            and "lastReceiveGapUs" in html
            and "lastSendGapUs" in html
            and "client gap" in html
        ),
        "latestFramebufferGenerationGuard": (
            "let drawnFrameGeneration = -1;" in html
            and "function frameIsOlderThan(aGeneration, aFrame, bGeneration, bFrame)" in html
            and "function shouldDropFrame(nextFrame, generation)" in html
            and "pendingFrame.generation" in html
            and "const generation = view.getUint32(12, true);" in html
            and "const payloadLength = view.getUint32(16, true);" in html
            and "event.data.byteLength < 20" in html
            and 'response.headers.get("X-Dream-Frame-Generation")' in html
            and 'queueRgbFrame(buffer, width, height, frameNumber, "http", 0, 0, generation);' in html
        ),
        "fat16FileManagerFullVisibility": (
            'id="fileManagerToggle"' in html
            and 'id="fileManager"' in html
            and 'id="fileEntries"' in html
            and 'id="fileDropZone"' in html
            and "function loadFat16Directory(path = fileManagerPath" in html
            and 'fetch(`/api/fs/list?${query}`' in html
            and (
                'fetch(`/api/fs/upload?${query}`' in html
                or 'request.open("POST", "/api/fs/upload-batch")' in html
            )
            and 'fetch(`/api/fs/entry?${query}`, { method: "DELETE" })' in html
            and 'fetch("/api/fs/mkdir"' in html
            and 'fetch("/api/fs/rename"' in html
            and 'fetch("/api/fs/move"' in html
            and 'fetch("/api/fs/trash/restore"' in html
            and "renderFat16Entries(fileManagerListing);" in html
            and "fileManagerListing.filter" not in html
            and "window.DREAM9288T_FILE_MANAGER" in html
        ),
        "fat16FileManagerSuppressesEmulatorKeys": (
            "if (fileManagerVisible) {" in html
            and 'event.code === "Escape"' in html
            and "setFileManagerVisible(false);" in html
            and "releaseAllInputs(false);" in html
        ),
        "touchInputNotEnabled": (
            "touchAction" not in html
            and "touchstart" not in html
            and "touchmove" not in html
            and "touchend" not in html
        ),
    }
    missing = [name for name, ok in checks.items() if not ok]
    if missing:
        details = []
        if duplicate_keymap_codes:
            details.append(f"duplicate key codes: {', '.join(duplicate_keymap_codes)}")
        if key_alias_mismatches:
            details.append(f"alias mismatches: {key_alias_mismatches}")
        suffix = f" ({'; '.join(details)})" if details else ""
        raise CheckFailure(f"screen preview layout contract failed: {', '.join(missing)}{suffix}")
    return {
        "path": str(html_path),
        "physicalKeyboardDuplicateCodes": duplicate_keymap_codes,
        "physicalKeyboardAliasTargets": expected_key_aliases,
        **checks,
    }


def check_fat16_case_and_mp3_safety_contract():
    short_raw = b"CONFIG  INI"
    lfn_entries = fat16_tools.Fat16Volume.make_lfn_entries("config.ini", short_raw)
    short_entry = fat16_tools.Fat16Volume.make_short_entry(short_raw, 2, 3)
    directory_bytes = b"".join([*lfn_entries, short_entry, bytes(32)])
    records = list(fat16_tools.iter_records(directory_bytes))
    if len(records) != 1 or records[0].name != "config.ini" or records[0].short_name != "CONFIG.INI":
        raise CheckFailure(f"FAT16 lowercase LFN round-trip failed: {records}")
    if not lfn_entries:
        raise CheckFailure("FAT16 lowercase 8.3 spelling did not receive an exact-case LFN")
    if fat16_tools.Fat16Volume.make_lfn_entries("CONFIG.INI", short_raw):
        raise CheckFailure("FAT16 exact uppercase 8.3 spelling unexpectedly received an LFN")

    header = bytes.fromhex("FF FB 90 64")
    frame_size = fat16_tools._mp3_frame_size(header)
    if frame_size is None:
        raise CheckFailure("MP3 validation test header was not recognized")
    frame = header + bytes(frame_size[0] - len(header))
    valid_info = fat16_tools.inspect_mp3_payload(frame * 2)
    rejected = []
    for label, payload in (
        ("empty", b""),
        ("random", b"not an mp3 stream" * 8),
        ("truncated-id3", b"ID3\x04\x00\x00\x00\x00\x10\x00"),
    ):
        try:
            fat16_tools.inspect_mp3_payload(payload)
        except fat16_tools.FatError:
            rejected.append(label)
    if len(rejected) != 3:
        raise CheckFailure(f"unsafe MP3 payloads were not all rejected: {rejected}")
    return {
        "lowercaseName": records[0].name,
        "shortName": records[0].short_name,
        "lfnEntries": len(lfn_entries),
        "validMp3": valid_info,
        "rejectedMp3": rejected,
    }


def check_preview_server_contract():
    server_path = Path(__file__).resolve().with_name("vram_preview_server.py")
    text = server_path.read_text(encoding="utf-8")
    checks = {
        "webSocketTcpNoDelay": (
            "def tune_low_latency_socket(sock)" in text
            and "socket.TCP_NODELAY" in text
            and "sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)" in text
            and "tune_low_latency_socket(handler.request)" in text
        ),
        "rawWebSocketSlowClientDrop": (
            "RAW_FRAME_WS_SEND_TIMEOUT_S = 0.12" in text
            and "RAW_FRAME_WS_SLOW_SEND_US" in text
            and "handler.request.settimeout(RAW_FRAME_WS_SEND_TIMEOUT_S)" in text
            and "def note_raw_frame_ws_slow_client" in text
            and 'note_raw_frame_ws_slow_client("send timeout")' in text
            and "slowClientCloseCount" in text
            and "lastSlowClientCloseUs" in text
        ),
        "interactiveLegacyEntryRedirects": (
            "def write_redirect_response(handler, location):" in text
            and 'parsed.path in ("", "/", "/vram_preview.html")' in text
            and 'write_redirect_response(self, "/screen_preview.html")' in text
        ),
        "interactiveTapEndpointReservedDisabled": (
            'if parsed.path == "/tap":' in text
            and 'DEVICE_PROFILE = os.environ.get("DREAM9288T_DEVICE_PROFILE", "9288T")' in text
            and "def current_device_profile():" in text
            and '"touch": False' in text
            and 'if MODE == "interactive" and not profile["touch"]:' in text
            and '"reserved": True' in text
            and '"disabled": True' in text
            and '"profile": DEVICE_PROFILE' in text
            and "write_json_response(self, 409" in text
            and "this profile uses keyboard input" in text
        ),
        "fullNandDefaultWaitSkipKinds": (
            "DEFAULT_FULL_NAND_WAIT_SKIP_KINDS" in text
            and "WAIT_SKIP_KINDS_RAW = os.environ.get(\"DREAM9288T_WAIT_SKIP_KINDS\", \"\").strip()" in text
            and "FULL_NAND_WAIT_SKIP_DISABLED" in text
            and "keyboard-interrupt-delay" in text
            and "framed-port-byte-copy" in text
            and "if FULL_NAND_BOOT and not FULL_NAND_WAIT_SKIP and not FULL_NAND_WAIT_SKIP_DISABLED:" in text
        ),
        "interactiveNandUsesWritableRuntimeClone": (
            'os.environ.get("DREAM9288T_NAND_READ_ONLY", "0")' in text
            and 'os.environ.get("DREAM9288T_RESET_RUNTIME_NAND", "0")' in text
            and 'os.environ.get("DREAM9288T_NAND", "")' in text
            and 'runtime_nand = STAGE_DIR / "preview_runtime_nand.bin"' in text
            and "runtime_usable = runtime_nand.exists()" in text
            and "os.replace(temporary_nand, runtime_nand)" in text
            and "NAND_RUNTIME_REUSED = True" in text
            and "if NAND_READ_ONLY:" in text
            and 'args.append("--nand-read-only")' in text
            and '"nandReadOnly": bool(NAND_READ_ONLY)' in text
            and '"sourceNand": str(SOURCE_NAND)' in text
            and '"nandRuntime": {' in text
        ),
        "bootPromptWaitsThroughSequentialModals": (
            'os.environ.get("DREAM9288T_AUTO_CLEAR_BOOT_PROMPT", "0")' in text
            and ".strip().lower() in TRUE_ENV_VALUES" in text
            and 'if int(boot_prompt_auto_clear_metrics["attempts"]) >= 4:' in text
            and "settle_deadline = time.monotonic() + 12.0" in text
            and 'error="boot prompt remained after maximum auto-clear attempts"' in text
            and "wait_for_9288t_boot_prompt_to_clear(6.0)" in text
            and "final_frame = raw_frame_snapshot()" in text
            and "if not final_matched:" in text
            and "The worker owns the" in text
        ),
        "bootPromptClassifierRejectsDesktop": (
            "modal_body_present = (" in text
            and 'modal["white"] < 0.35' in text
            and 'content["white"] < 0.25' in text
            and "score >= 5.0 and modal_body_present" in text
        ),
        "bootPromptNeverHijacksPostBootInput": (
            'if boot_prompt_auto_clear_snapshot().get("cleared"):' in text
            and "attempts = claim_boot_prompt_auto_clear_attempt()" in text
            and "if attempts <= 0:\n        return" in text
            and "event_id = record_input_event(raw_bytes, client_us, server_us, internal=internal)" in text
            and "background auto-clear worker observes this counter" in text
        ),
        "fat16WebApiUsesTransactionalRestart": (
            "from fat16_nand import DEFAULT_BOOT_OFFSET, Fat16Volume, FatError, SamsungFtlNand" in text
            and "def mutate_fat16(operation):" in text
            and "with fat16_lock:" in text
            and "with process_lock:" in text
            and "stop_emulator()" in text
            and "start_emulator()" in text
            and 'parsed.path == "/api/fs/list"' in text
            and 'parsed.path == "/api/fs/download"' in text
            and 'parsed.path == "/api/fs/upload"' in text
            and 'parsed.path == "/api/fs/mkdir"' in text
            and 'parsed.path == "/api/fs/rename"' in text
            and 'parsed.path != "/api/fs/entry"' in text
            and "volume.put_bytes(payload, destination)" in text
            and "volume.remove(path, recursive=recursive)" in text
        ),
        "fat16MutationRequestsGracefulNandFlush": (
            'process.stdin.write(b"host:shutdown\\n")' in text
            and "process.stdin.flush()" in text
            and "process.wait(timeout=5)" in text
            and "except subprocess.TimeoutExpired:" in text
            and "process.terminate()" in text
        ),
        "fat16WebApiDoesNotHideEntries": (
            "def fat16_list_payload(path):" in text
            and '"entries": entries' in text
            and "volume.list_directory(path)" in text
            and '"writable": not NAND_READ_ONLY' in text
        ),
        "singlePreviewSessionLease": (
            "PREVIEW_SESSION_LEASE_US = 6_000_000" in text
            and "def update_preview_session(session_id, action):" in text
            and 'return 409, {"ok": False, "busy": True' in text
            and 'parsed.path == "/api/preview/session"' in text
            and 'payload.get("session"), payload.get("action")' in text
        ),
        "interactiveLiveStatusIsOnDemand": (
            'env["C33_LIVE_STATUS_ON_DEMAND"] = "1" if MODE == "interactive" else "0"' in text
            and "def send_host_command(command):" in text
            and 'parsed.path == "/api/live-status"' in text
            and 'send_host_command("host:status:on" if enabled else "host:status:off")' in text
        ),
        "nativeFullGrayscaleFrameTransport": (
            'STDOUT_STREAM_MAGICS = (b"C3RF", b"C3P2", b"C3AU")' in text
            and 'frame_format = "gray2" if magic == b"C3P2" else "rgb24"' in text
            and "def packed_2bpp_to_rgb(data, width, height):" in text
            and 'os.environ.get("DREAM9288T_RAW_RGB_FRAMES", "1")' in text
            and 'frame_option = "--live-lcdc-rgb-stdout" if RAW_RGB_FRAME_ENABLED else "--live-lcdc-2bpp-stdout"' in text
            and 'args.extend([frame_option, str(cfg["lcdc_interval"])])' in text
        ),
        "nativeJitEnabledByDefault": (
            'JIT_ENABLED = os.environ.get("DREAM9288T_JIT", "1")' in text
            and 'if JIT_ENABLED:\n        args.append("--jit")' in text
        ),
        "windowsAppLifecycleAndUserData": (
            'APP_DATA_ROOT = Path(os.environ.get(' in text
            and 'DEFAULT_STAGE_DIR = (APP_DATA_ROOT / "data") if FROZEN' in text
            and '"Local\\\\Dream9288T.App"' in text
            and "def launch_app_window(url):" in text
            and 'f"--app={url}"' in text
            and '"--enable-gpu-rasterization"' in text
            and "def stop_server_when_app_closes(httpd, app_process):" in text
            and "httpd.shutdown()" in text
            and 'app_group.add_argument("--no-app-window"' in text
        ),
        "standaloneFat16ManagerServer": (
            'parser.add_argument("--files-only", action="store_true"' in text
            and 'parser.add_argument("--nand", default=""' in text
            and 'parsed.path == "/api/files/shutdown" and FILES_ONLY' in text
            and 'query = "files=1&standaloneFiles=1&app=1" if FILES_ONLY' in text
            and '"FilesProfile" if FILES_ONLY else "WebViewProfile"' in text
            and '"Local\\\\Dream9288T.Files" if FILES_ONLY' in text
            and "if app_process is not None and not FILES_ONLY:" in text
            and "if not FILES_ONLY:\n        prepare_preview_nand()" in text
            and "if not FILES_ONLY:\n            stop_emulator()" in text
        ),
        "macosAppLifecycle": (
            'sys.platform == "darwin"' in text
            and 'Path.home() / "Library" / "Application Support" / "Dream9288T"' in text
            and 'import fcntl' in text
            and 'webview.create_window("Dream9288T", app_url' in text
            and "webview.start()" in text
            and 'BUNDLE_DIR / ("c33emu.exe" if os.name == "nt" else "c33emu")' in text
        ),
    }
    missing = [name for name, ok in checks.items() if not ok]
    if missing:
        raise CheckFailure(f"preview server contract failed: {', '.join(missing)}")
    return {
        "path": str(server_path),
        **checks,
    }


def check_cli_input_contract():
    main_path = Path(__file__).resolve().parents[2] / "src" / "cli" / "main.cpp"
    text = main_path.read_text(encoding="utf-8")
    checks = {
        "liveInputMatrixMinHold": (
            "matrix_min_release_us" in text
            and "key6_min_release_us" in text
            and "void apply_live_input_min_hold" in text
            and "constexpr std::uint64_t kMatrixMinHoldUs = 90000ull;" in text
            and "const auto now_us = steady_now_us();" in text
            and "apply_live_input_min_hold(state, target_rows, target_key6_pressed_mask);" in text
        ),
        "liveInputStdinBuffered": (
            "std::deque<LiveInputStdinEvent> events;" in text
            and "events.swap(queue.events);" in text
            and "queue.events.push_back({line, steady_now_us()});" in text
        ),
        "liveInputEventIdsAre64Bit": (
            "std::uint64_t id = 0;" in text
            and "parse_u64(token.substr(4, first - 4), id)" in text
            and "parse_u64(token.substr(5, first - 5), id)" in text
        ),
        "liveInputOneShotKeyHoldWallClock": (
            "std::uint64_t release_us = 0;" in text
            and "constexpr std::uint64_t kKeyMinHoldUs = 35000ull;" in text
            and "constexpr std::uint64_t kKeyMaxHoldUs = 4000000ull;" in text
            and "state.key_latch.scan_seen" in text
            and "state.key_latch.force_release_us" in text
            and "state.key6_latch.force_release_us" in text
            and "state.key_latch.release_us = now_us + hold_us;" in text
            and "state.key6_latch.release_us = now_us + hold_us;" in text
        ),
        "liveInputRequestsImmediateIrq": (
            "drain_live_input_stdin_profiled(executed_steps);\n      live_input_stdin_next_step = executed_steps + kLiveInputStdinPollIntervalSteps;\n      request_peripheral_interrupts(cpu, bus);" in text
            and "apply_live_input_file_profiled(executed_steps);\n      live_input_next_step = executed_steps + options.live_input.interval;\n      request_peripheral_interrupts(cpu, bus);" in text
        ),
        "waitSkipRuntimeLowMemoryGuard": (
            "kRuntimeLowMemoryProtectedEnd = 0x00001000u" in text
            and "bool runtime_low_memory_write_is_protected" in text
            and "runtime_low_memory_write_is_protected(pc, destination, bytes)" in text
            and "runtime_low_memory_write_is_protected(start_pc, destination, bytes)" in text
            and "runtime_low_memory_write_is_protected(pc, address, 4u)" in text
        ),
        "bootDateDialogBypassIsExplicitOnly": (
            "bool suppress_9288t_boot_dialogs = false;" in text
            and 'arg == "--suppress-9288t-boot-dialogs"' in text
            and "registers_contain_9288t_date_time_prompt" in text
            and "in_9288t_boot_date_handler" in text
            and "has_9288t_date_prompt_argument" in text
            and "if (options.suppress_9288t_boot_dialogs &&" in text
            and "state.pc = 0x020f73e8u;" in text
            and "9288t-date-change-boot-dialog-skipped" in text
        ),
        "bootDateDialogHasNoImplicitStateReplay": (
            "resume_9288t_date_prompt_state_valid" not in text
            and "9288t-date-change-dialog-completed" not in text
            and "if (!options.suppress_9288t_boot_dialogs" not in text
        ),
        "liveInputSupportsGracefulHostShutdown": (
            "std::atomic_bool shutdown_requested{false};" in text
            and 'if (line == "host:shutdown")' in text
            and "queue.shutdown_requested.store(true, std::memory_order_release);" in text
            and "live_input_stdin_queue().shutdown_requested.load(std::memory_order_acquire)" in text
        ),
        "interactiveHotPathUsesBatchedSampling": (
            "kCpuProfileSampleMask = 0x3ffu" in text
            and "kLiveOutputPollIntervalSteps = 512ull" in text
            and "executed_steps < live_output_next_poll_step" in text
            and "poll_live_outputs()" in text
            and "if (sample_cpu_step)" in text
            and "kInteractiveLiveStatusMinInterval = std::chrono::milliseconds(500)" in text
        ),
        "nandPersistenceUsesWriteBehind": (
            "kNandPersistenceMaxDelay = std::chrono::seconds(2)" in text
            and "flush_nand_persistence(true, error)" in text
        ),
        "liveStatusSupportsOnDemandControl": (
            "std::atomic_bool live_status_enabled{true};" in text
            and 'if (line == "host:status:on" || line == "host:status:off")' in text
            and "live_status_output_enabled()" in text
        ),
        "cliEmitsNative2bppFrames": (
            'arg == "--live-lcdc-2bpp-stdout"' in text
            and "bool write_2bpp_stdout_frame" in text
            and "header[2] = 'P';" in text
            and "header[3] = '2';" in text
            and "dump.raw_2bpp_stdout" in text
        ),
        "runtimePreservesFirmwareLcdcPixelMode": (
            "void refresh_configured_lcdc_geometry" in text
            and "refresh_configured_lcdc_geometry(bus, options);" in text
            and "force_configured_lcdc(bus, options);" in text
        ),
        "cliPacksVariableGrayscaleLcdcModes": (
            "bpp != 1u && bpp != 2u && bpp != 4u && bpp != 8u" in text
            and "packed grayscale stdout requires a grayscale 1/2/4/8bpp LCDC mode" in text
            and "source_pixel / 2ull" in text
            and "source_pixel / 8ull" in text
        ),
        "cliEmitsRealCpuTelemetryWithoutDiskWrites": (
            'arg == "--live-cpu-telemetry-stdout"' in text
            and "bool write_cpu_telemetry_stdout" in text
            and "header[2] = 'T';" in text
            and "header[3] = 'M';" in text
            and "const auto opcode = bus.read16(state.pc" in text
            and "const auto disasm = c33::disassemble_basic(opcode);" in text
            and "kInteractiveCpuTelemetryInterval = std::chrono::milliseconds(50)" in text
        ),
        "cliHasConservativeX64Jit": (
            'arg == "--jit"' in text
            and "cpu.set_jit_enabled(options.jit);" in text
            and "jitCompileCount" in text
            and "jitCodeBytes" in text
            and "jitBlockInstructions" in text
        ),
        "jitUsesCodePageInvalidation": (
            "preview_jit_block_stop_before" in text
            and "jit_may_have_compiled_block" in text
            and "cpu.run_jit_block(32u" in text
        ),
    }
    missing = [name for name, ok in checks.items() if not ok]
    if missing:
        raise CheckFailure(f"CLI input contract failed: {', '.join(missing)}")
    return {
        "path": str(main_path),
        **checks,
    }


def check_native_windows_contract():
    main_path = Path(__file__).resolve().parents[2] / "src" / "win32" / "main.cpp"
    text = main_path.read_text(encoding="utf-8")
    checks = {
        "statusShowsOnlyFrameRateByDefault": (
            'running << std::fixed << std::setprecision(1) << fps << L" FPS";' in text
            and 'L"原生 Windows · "' not in text
        ),
        "lcdUsesPersistentDoubleBuffer": (
            "HDC g_back_buffer_dc = nullptr;" in text
            and "bool ensure_back_buffer(HDC reference, int width, int height)" in text
            and "CreateCompatibleBitmap(reference, width, height)" in text
            and "const auto dc = buffered ? g_back_buffer_dc : window_dc;" in text
            and "BitBlt(window_dc, paint.rcPaint.left, paint.rcPaint.top," in text
            and "destroy_back_buffer();\n    g_window = nullptr;" in text
        ),
        "liveFramesDoNotInvalidateKeyboard": (
            "void invalidate_live_regions(HWND window)" in text
            and "case kFrameMessage:\n    invalidate_live_regions(window);" in text
            and "WS_CLIPCHILDREN" in text
        ),
        "nativePreservesFullLcdcGrayscale": (
            'std::memcmp(magic.data(), "C3RF", 4) == 0' in text
            and 'std::memcmp(magic.data(), "C3P2", 4) == 0' in text
            and 'L" --live-lcdc-rgb-stdout 25000 --live-vs1003-audio-stdout"' in text
        ),
        "pronunciationUsesOneCompletePcmBuffer": (
            "submit it as one hardware buffer at the generation boundary" in text
            and "if (!finish || g_wave_out == nullptr || g_wave_format.nBlockAlign == 0) return;" in text
            and "feed_wave_pcm_locked(nullptr, 0, true);" in text
            and "kStartupBufferMs" not in text
        ),
        "cpuMonitorUsesRealInstructionTelemetry": (
            "RECT panel{40, 425, client.right - 40, 505};" in text
            and 'L"EPSON S1C33L05  /  CORE TELEMETRY"' in text
            and 'std::memcmp(magic.data(), "C3TM", 4)' in text
            and 'L"PC " << std::setw(8) << telemetry.pc' in text
            and 'telemetry.disasm' in text
            and 'L"STEP / S"' in text
            and 'L"BUS / S"' in text
            and "graph_pen" not in text
        ),
        "diagnosticsExposeKeyboardAddressesOnlyWhenEnabled": (
            'button.diagnostic_label = L"R" + std::to_wstring(row)' in text
            and "keyboard_button != nullptr && g_diagnostics_visible" in text
            and 'DrawTextW(item.hDC, keyboard_button->diagnostic_label.c_str()' in text
        ),
        "hostKeyboardPretranslationMapsEditingAndNavigation": (
            "bool handle_host_keyboard_message(const MSG &message)" in text
            and "if (handle_host_keyboard_message(message))" in text
            and "{VK_SPACE,0,2},{VK_RETURN,5,4},{VK_BACK,1,4},{VK_DELETE,1,4}" in text
            and "{VK_PRIOR,3,5},{VK_NEXT,7,5}" in text
            and "else send_key6(4, 35);" in text
        ),
        "nativeFat16ManagerDoesNotLaunchBrowser": (
            'constexpr wchar_t kFilesClass[] = L"Dream9288T.Native.Files";' in text
            and 'CreateWindowExW(WS_EX_APPWINDOW, kFilesClass' in text
            and 'L"--native-fs-op list --fs-path "' in text
            and 'L" --app-window"' not in text
            and 'ShellExecuteW' not in text
        ),
        "unusedDeviceButtonRemoved": (
            'L"设备"' not in text
            and "kUtilityDevice" not in text
            and "std::array<HWND, 4> g_utility_buttons" in text
        ),
    }
    missing = [name for name, ok in checks.items() if not ok]
    if missing:
        raise CheckFailure(f"native Windows contract failed: {', '.join(missing)}")
    return {"path": str(main_path), **checks}


def check_standalone_preview(base_url):
    script = Path(__file__).resolve().with_name("standalone_preview.py")
    if not script.exists():
        raise CheckFailure("standalone preview prototype is missing")
    script_text = script.read_text(encoding="utf-8")
    source_tracking_checks = {
        "activeInputMap": "self.active_inputs = {}" in script_text,
        "keySource": 'source = f"key:{event.keysym}"' in script_text,
        "pointerSource": 'f"pointer:{matrix}"' in script_text,
        "sourcePress": "self.active_inputs[source] = matrix" in script_text,
        "sourceRelease": "del self.active_inputs[source]" in script_text,
        "sourceRebuild": "def sync_pressed_from_sources(self):" in script_text,
        "upArrowTargetsUpKey": '"Up": "6:5"' in script_text and '"KP_8": "6:5"' in script_text,
        "pageUpTargetsPageKey": '"Prior": "3:5"' in script_text,
        "escapeTargetsExitKey": '"Escape": "4:4"' in script_text,
        "slashTargetsHelpKey": '"slash": "3:4"' in script_text and '"question": "3:4"' in script_text,
        "releaseOnClose": '"releaseOnClose": True' in script_text,
        "shiftTargetsKey6": (
            'KEYSYM_TO_KEY6 = {' in script_text
            and '"Shift_L": "4"' in script_text
            and '"Shift_R": "4"' in script_text
            and '("Shift", "key6:4", 2)' in script_text
        ),
        "webSocketTcpNoDelay": (
            "def tune_low_latency_socket(sock)" in script_text
            and "sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)" in script_text
            and "tune_low_latency_socket(sock)" in script_text
        ),
        "pointerMinHold": (
            "POINTER_MIN_HOLD_MS = 90" in script_text
            and "self.key_down_at = {}" in script_text
            and "self.key_down_at[source] = time.monotonic()" in script_text
            and "self.schedule_release(matrix, f\"pointer:{matrix}\", POINTER_MIN_HOLD_MS)" in script_text
            and "self.schedule_release(matrix, source, 0)" in script_text
        ),
        "canvasImageItemReused": (
            "self.canvas_image = None" in script_text
            and "if self.canvas_image is None:" in script_text
            and "self.canvas_image = self.canvas.create_image(0, 0, image=image, anchor=\"nw\")" in script_text
            and "self.canvas.itemconfigure(self.canvas_image, image=image)" in script_text
        ),
    }
    missing_source_tracking = [name for name, ok in source_tracking_checks.items() if not ok]
    if missing_source_tracking:
        raise CheckFailure(
            "standalone preview source-tracked input contract failed: "
            + ", ".join(missing_source_tracking)
        )
    command = [
        sys.executable,
        str(script),
        "--base-url",
        base_url,
        "--check",
    ]
    try:
        completed = subprocess.run(
            command,
            cwd=str(Path(__file__).resolve().parent),
            capture_output=True,
            text=True,
            timeout=20.0,
        )
    except subprocess.TimeoutExpired as exc:
        raise CheckFailure(f"standalone preview check timed out after {exc.timeout}s") from exc
    output = (completed.stdout or "").strip()
    error = (completed.stderr or "").strip()
    if completed.returncode != 0:
        detail = error or output or f"exit {completed.returncode}"
        raise CheckFailure(f"standalone preview check failed: {detail}")
    try:
        result = json.loads(output)
    except json.JSONDecodeError as exc:
        raise CheckFailure(f"standalone preview check returned invalid JSON: {output[:200]}") from exc
    if not result.get("ok"):
        raise CheckFailure(f"standalone preview check returned not ok: {result}")
    if result.get("transport") != "ws":
        raise CheckFailure(f"standalone preview input transport expected ws, got {result.get('transport')}")
    if int(result.get("keyboardMatrixKeys") or 0) < 48:
        raise CheckFailure(f"standalone preview keyboard coverage too small: {result.get('keyboardMatrixKeys')}")
    if int(result.get("keyboardKey6Keys") or 0) < 1:
        raise CheckFailure("standalone preview KEY6 coverage is missing")
    if int(result.get("physicalMatrixKeys") or 0) < int(result.get("keyboardMatrixKeys") or 0):
        raise CheckFailure(
            f"standalone physical keyboard coverage too small: "
            f"{result.get('physicalMatrixKeys')}/{result.get('keyboardMatrixKeys')}"
        )
    if not result.get("sourceTrackedInputs"):
        raise CheckFailure("standalone preview source-tracked input self-check failed")
    result["sourceTrackedInputContract"] = source_tracking_checks
    return result


def check_baseline(base_url):
    layout_contract = check_screen_preview_layout_contract()
    fat16_safety_contract = check_fat16_case_and_mp3_safety_contract()
    server_contract = check_preview_server_contract()
    cli_input_contract = check_cli_input_contract()
    native_windows_contract = check_native_windows_contract()
    cache_headers = check_no_store_headers(base_url)
    legacy_entry_redirects = check_interactive_legacy_entry_redirects(base_url)
    touch_reserved_disabled = check_interactive_touch_reserved_disabled(base_url)
    server_metrics = read_json(base_url, "/metrics")
    status_samples, status_metrics, status_windows = collect_realtime_status_window(base_url)
    key_state = key_state_from_status(base_url)
    idle_before = raw_frame_capture(base_url)
    time.sleep(0.25)
    idle_after = raw_frame_capture(base_url)
    frame = idle_after[0]
    idle_visual = raw_frame_diff(idle_before, idle_after)
    if server_metrics.get("mode") != "interactive":
        raise CheckFailure(f"server mode expected interactive, got {server_metrics.get('mode')}")
    if not server_metrics.get("intervals", {}).get("stdin"):
        raise CheckFailure("server stdin input is not enabled")
    if server_metrics.get("intervals", {}).get("file"):
        raise CheckFailure("interactive mode must not enable live input file polling")
    if not server_metrics.get("diagnostics", {}).get("realtimePeripherals"):
        raise CheckFailure("server realtime peripherals are not enabled")
    raw = server_metrics.get("frame", {}).get("raw", {})
    if not raw.get("enabled"):
        raise CheckFailure("raw frame path is not enabled")
    raw_ws = raw.get("webSocket", {})
    if not raw_ws.get("enabled"):
        raise CheckFailure("raw frame websocket path is not enabled")
    for name in (
        "sendCount",
        "skipCount",
        "lastFrame",
        "lastCount",
        "slowClientCloseCount",
        "lastSlowClientCloseUs",
    ):
        if name not in raw_ws:
            raise CheckFailure(f"raw frame websocket metric missing {name}")
    skip_before_ws_capture = int(raw_ws.get("skipCount") or 0)
    clients_before_ws_capture = int(raw_ws.get("clients") or 0)
    ws_frame = websocket_frame_capture(base_url)
    server_metrics_after_ws_capture = read_json(base_url, "/metrics")
    raw_ws_after_capture = (
        server_metrics_after_ws_capture
        .get("frame", {})
        .get("raw", {})
        .get("webSocket", {})
    )
    historical_skip_delta = int(raw_ws_after_capture.get("skipCount") or 0) - skip_before_ws_capture
    if clients_before_ws_capture == 0 and historical_skip_delta > 6:
        raise CheckFailure(
            f"first websocket frame counted historical skips: +{historical_skip_delta}"
        )
    if int(ws_frame.get("frame") or 0) < int(frame.get("frame") or 0):
        raise CheckFailure(f"websocket raw frame is stale: ws={ws_frame.get('frame')} http={frame.get('frame')}")
    http_after_ws = raw_frame_capture(base_url)
    ws_to_http_lag = int(http_after_ws[0].get("frame") or 0) - int(ws_frame.get("frame") or 0)
    if ws_to_http_lag < 0 or ws_to_http_lag > 6:
        raise CheckFailure(f"websocket raw frame lag expected 0..6, got {ws_to_http_lag}")
    frame_interval = websocket_frame_interval_sample(base_url)
    if int(frame_interval.get("frameCount") or 0) < 20:
        raise CheckFailure(f"websocket frame interval sample too small: {frame_interval}")
    assert_true(status_metrics.get("liveInputStdinEnabled"), "emulator stdin input")
    if int(status_metrics.get("liveInputIntervalSteps") or 0) != 0:
        raise CheckFailure(
            f"interactive liveInputIntervalSteps expected 0 without file polling, "
            f"got {status_metrics.get('liveInputIntervalSteps')}"
        )
    assert_true(status_metrics.get("peripheralRealtimeEnabled"), "emulator realtime peripherals")
    assert_between(float(status_metrics.get("peripheralTimeScale") or 0), 0.85, 1.15, "peripheral time scale")
    assert_between(float(status_metrics.get("lcdcFramesPerSec") or 0), 50.0, 75.0, "LCDC frames/s")
    if int(status_metrics.get("bmpWriteCount") or 0) != 0:
        raise CheckFailure(f"interactive bmpWriteCount expected 0, got {status_metrics.get('bmpWriteCount')}")
    if int(status_metrics.get("rawFrameWriteCount") or 0) <= 0:
        raise CheckFailure("rawFrameWriteCount did not advance")
    assert_le(float(status_metrics.get("lastRawFrameWriteUs") or 0), 20000, "last raw frame write us")
    for name in (
        "busAccessesPerSec",
        "busFetchesPerSec",
        "busReadsPerSec",
        "busWritesPerSec",
        "busRamAccessesPerSec",
        "busVramAccessesPerSec",
        "busSdramAccessesPerSec",
        "busExternalLowAccessesPerSec",
        "busRomAccessesPerSec",
        "busIoAccessesPerSec",
        "busUnknownRegionAccessesPerSec",
    ):
        assert_non_negative(status_metrics.get(name), name)
    if int(key_state.get("scanWrites") or 0) <= 0:
        raise CheckFailure("key scan write count did not advance")
    if int(key_state.get("sampleReads") or 0) <= 0:
        raise CheckFailure("key sample read count did not advance")
    for name in (
        "keyScanWritesPerSec",
        "keySampleReadsPerSec",
        "keySampleChangesPerSec",
        "lastActiveKeyScanWritesPerSec",
        "lastActiveKeySampleReadsPerSec",
        "lastActiveKeySampleChangesPerSec",
        "maxKeyScanWritesPerSec",
        "maxKeySampleReadsPerSec",
        "maxKeySampleChangesPerSec",
    ):
        assert_non_negative(status_metrics.get(name), name)
    for name in (
        "waitSkipCount",
        "waitSkipInstructions",
        "waitSkipChargedSteps",
        "waitSkipCompressedSteps",
        "waitSkipCompressionRatio",
        "idleBoostCount",
        "idleBoostCycles",
    ):
        assert_non_negative(status_metrics.get(name), name)
    return {
        "server": server_metrics,
        "rawWsFirstFrameHistoricalSkipDelta": historical_skip_delta,
        "status": status_metrics,
        "keyState": key_state,
        "statusSamples": status_samples,
        "statusWindows": status_windows,
        "frame": frame,
        "webSocketFrame": ws_frame,
        "webSocketToHttpFrameLag": ws_to_http_lag,
        "webSocketFrameInterval": frame_interval,
        "layoutContract": layout_contract,
        "fat16CaseAndMp3SafetyContract": fat16_safety_contract,
        "serverContract": server_contract,
        "cliInputContract": cli_input_contract,
        "nativeWindowsContract": native_windows_contract,
        "cacheHeaders": cache_headers,
        "legacyEntryRedirects": legacy_entry_redirects,
        "touchReservedDisabled": touch_reserved_disabled,
        "idleVisual": {
            "before": idle_before[0],
            "after": idle_after[0],
            "diff": idle_visual,
        },
    }


def check_input_scenario(base_url, name, body, hold_s=0.15, release=True, check_matrix=True, after_release_s=0.45,
                         scene="input", visual_required=False, min_visual_byte_diff=0):
    matrix_tokens = parse_matrix_tokens(body) if check_matrix else []
    key6_bits = parse_key6_tokens(body)
    key_state_before = wait_for_key_matrix_idle(base_url, f"{name} precondition") if matrix_tokens else None
    frame_before = raw_frame_capture(base_url)
    before_server = read_json(base_url, "/metrics")
    before_status = metrics_from_status(base_url)
    event_before = int(before_server.get("input", {}).get("eventCount") or 0)
    input_ws_before = int(before_server.get("input", {}).get("webSocket", {}).get("receiveCount") or 0)
    stdin_before = int(before_status.get("stdinInputEventCount") or 0)
    stamp_before = int(before_status.get("inputStampCount") or 0)
    response = send_input(base_url, body)
    if not response.get("ok") or not response.get("stdin"):
        raise CheckFailure(f"{name} input send failed: {response}")
    hold_started = time.monotonic()
    matrix_down = None
    frame_down = None
    if matrix_tokens:
        first_probe_delay = min(max(hold_s * 0.5, 0.08), 0.25)
        time.sleep(first_probe_delay)
        matrix_down = wait_for_matrix_state(
            base_url,
            matrix_tokens,
            pressed=True,
            label=f"{name} hold",
            timeout_s=max(0.6, hold_s),
            delay=0.02,
        )
        frame_down = raw_frame_capture(base_url)
        matrix_down = wait_for_counter_advance(
            base_url,
            key_state_before,
            "sampleReads",
            f"{name} hold",
            timeout_s=max(0.8, hold_s),
            delay=0.02,
            tokens=matrix_tokens,
            pressed=True,
            initial_state=matrix_down,
        )
        assert_edge_count_delta(key_state_before, matrix_down, "pressEdges", len(matrix_tokens), f"{name} hold")
        assert_last_edge(matrix_down, matrix_tokens, True, f"{name} hold")
        time.sleep(max(0.0, hold_s - (time.monotonic() - hold_started)))
    else:
        time.sleep(hold_s)
    key6_down = None
    if key6_bits:
        key6_down = wait_for_key6_state(
            base_url,
            key6_bits,
            pressed=True,
            label=f"{name} key6 hold",
            timeout_s=max(0.8, hold_s),
            delay=0.02,
        )
    release_response = None
    if release:
        release_response = send_input(base_url, "")
    expected_ws_messages = 1 + (1 if release else 0)
    after_status = wait_status_counters(
        base_url,
        stdin_before + expected_ws_messages,
        stamp_before + expected_ws_messages,
        initial_delay=after_release_s,
    )
    frame_after = raw_frame_capture(base_url)
    matrix_up = None
    if matrix_tokens and release:
        matrix_up = wait_for_matrix_state(
            base_url,
            matrix_tokens,
            pressed=False,
            label=f"{name} release",
            timeout_s=max(1.0, after_release_s),
        )
        assert_edge_count_delta(key_state_before, matrix_up, "releaseEdges", len(matrix_tokens), f"{name} release")
        assert_last_edge(matrix_up, matrix_tokens, False, f"{name} release")
    key6_up = None
    if key6_bits and release:
        key6_up = wait_for_key6_state(
            base_url,
            key6_bits,
            pressed=False,
            label=f"{name} key6 release",
            timeout_s=max(1.0, after_release_s),
        )
    after_server = read_json(base_url, "/metrics")
    event_after = int(after_server.get("input", {}).get("eventCount") or 0)
    input_ws_after = int(after_server.get("input", {}).get("webSocket", {}).get("receiveCount") or 0)
    stdin_after = int(after_status.get("stdinInputEventCount") or 0)
    stamp_after = int(after_status.get("inputStampCount") or 0)
    if input_ws_after - input_ws_before < expected_ws_messages:
        raise CheckFailure(
            f"{name} input websocket receive count expected +{expected_ws_messages}, "
            f"got +{input_ws_after - input_ws_before}"
        )
    if event_after <= event_before:
        raise CheckFailure(f"{name} server event count did not advance")
    if stdin_after <= stdin_before:
        raise CheckFailure(f"{name} emulator stdin event count did not advance")
    if stamp_after <= stamp_before:
        raise CheckFailure(f"{name} input stamp count did not advance")
    assert_le(float(after_status.get("lastInputServerToMatrixUs") or 0), SERVER_TO_MATRIX_US_MAX,
              f"{name} server-to-matrix us")
    if matrix_tokens and float(after_status.get("lastActiveKeySampleReadsPerSec") or 0) <= 0:
        raise CheckFailure(f"{name} expected last active key sample rate to be positive")
    stdin_error = after_server.get("input", {}).get("stdinError")
    if stdin_error:
        raise CheckFailure(f"{name} stdin error: {stdin_error}")
    hold_diff = raw_frame_diff(frame_before, frame_down) if frame_down else None
    final_diff = raw_frame_diff(frame_before, frame_after)
    frame_advanced = final_diff["frameDelta"] > 0 or bool(
        hold_diff and hold_diff.get("frameDelta", 0) > 0
    )
    max_byte_diff = max(
        hold_diff.get("byteDiff", 0) if hold_diff else 0,
        final_diff.get("byteDiff", 0),
    )
    final_byte_diff = int(final_diff.get("byteDiff") or 0)
    if visual_required and max_byte_diff <= min_visual_byte_diff:
        raise CheckFailure(
            f"{name} expected visible frame change above {min_visual_byte_diff}, got max {max_byte_diff}"
        )
    return {
        "scene": scene,
        "expectation": {
            "matrix": bool(matrix_tokens),
            "key6": bool(key6_bits),
            "visualRequired": visual_required,
            "minVisualByteDiff": min_visual_byte_diff,
            "release": release,
            "frameAdvanceRequired": visual_required,
        },
        "body": body,
        "inputTransport": response.get("transport"),
        "releaseTransport": release_response.get("transport") if release_response else None,
        "inputWebSocketReceiveDelta": input_ws_after - input_ws_before,
        "inputWebSocketError": response.get("webSocketError"),
        "serverEvents": event_after - event_before,
        "stdinEvents": stdin_after - stdin_before,
        "stampEvents": stamp_after - stamp_before,
        "lastInputQueueUs": after_status.get("lastInputQueueUs"),
        "lastInputServerToMatrixUs": after_status.get("lastInputServerToMatrixUs"),
        "lastInputBrowserToMatrixUs": after_status.get("lastInputBrowserToMatrixUs"),
        "keyScanWritesPerSec": after_status.get("keyScanWritesPerSec"),
        "keySampleReadsPerSec": after_status.get("keySampleReadsPerSec"),
        "keySampleChangesPerSec": after_status.get("keySampleChangesPerSec"),
        "lastActiveKeyScanWritesPerSec": after_status.get("lastActiveKeyScanWritesPerSec"),
        "lastActiveKeySampleReadsPerSec": after_status.get("lastActiveKeySampleReadsPerSec"),
        "lastActiveKeySampleChangesPerSec": after_status.get("lastActiveKeySampleChangesPerSec"),
        "maxKeySampleReadsPerSec": after_status.get("maxKeySampleReadsPerSec"),
        "visual": {
            "before": frame_before[0],
            "hold": frame_down[0] if frame_down else None,
            "after": frame_after[0],
            "holdDiff": hold_diff,
            "finalDiff": final_diff,
            "maxByteDiff": max_byte_diff,
            "finalByteDiff": final_byte_diff,
            "frameAdvanced": frame_advanced,
        },
        "pressEdgesBefore": key_state_before.get("pressEdges") if key_state_before else None,
        "pressEdgesDown": matrix_down.get("pressEdges") if matrix_down else None,
        "releaseEdgesBefore": key_state_before.get("releaseEdges") if key_state_before else None,
        "releaseEdgesUp": matrix_up.get("releaseEdges") if matrix_up else None,
        "scanWritesBefore": key_state_before.get("scanWrites") if key_state_before else None,
        "scanWritesDown": matrix_down.get("scanWrites") if matrix_down else None,
        "scanWritesUp": matrix_up.get("scanWrites") if matrix_up else None,
        "sampleReadsBefore": key_state_before.get("sampleReads") if key_state_before else None,
        "sampleReadsDown": matrix_down.get("sampleReads") if matrix_down else None,
        "sampleReadsUp": matrix_up.get("sampleReads") if matrix_up else None,
        "sampleChangesBefore": key_state_before.get("sampleChanges") if key_state_before else None,
        "sampleChangesUp": matrix_up.get("sampleChanges") if matrix_up else None,
        "key6Bits": key6_bits,
        "key6DataDown": key6_down.get("key6Data") if key6_down else None,
        "key6DataUp": key6_up.get("key6Data") if key6_up else None,
        "lastEdge": {
            "row": matrix_up.get("lastEdgeRow") if matrix_up else (matrix_down.get("lastEdgeRow") if matrix_down else None),
            "column": matrix_up.get("lastEdgeColumn") if matrix_up else (
                matrix_down.get("lastEdgeColumn") if matrix_down else None
            ),
            "pressed": matrix_up.get("lastEdgePressed") if matrix_up else (
                matrix_down.get("lastEdgePressed") if matrix_down else None
            ),
        },
        "matrixDownRows": matrix_down.get("rows") if matrix_down else None,
        "matrixUpRows": matrix_up.get("rows") if matrix_up else None,
    }


def check_http_release_path(base_url):
    name = "http_release_path"
    body = "7:7"
    tokens = parse_matrix_tokens(body)
    key_state_before = wait_for_key_matrix_idle(base_url, f"{name} precondition")
    before_server = read_json(base_url, "/metrics")
    before_status = metrics_from_status(base_url)
    event_before = int(before_server.get("input", {}).get("eventCount") or 0)
    input_ws_before = int(before_server.get("input", {}).get("webSocket", {}).get("receiveCount") or 0)
    stdin_before = int(before_status.get("stdinInputEventCount") or 0)
    stamp_before = int(before_status.get("inputStampCount") or 0)

    press_response = send_input(base_url, body)
    if not press_response.get("ok") or not press_response.get("stdin"):
        raise CheckFailure(f"{name} websocket press failed: {press_response}")
    matrix_down = wait_for_matrix_state(
        base_url,
        tokens,
        pressed=True,
        label=f"{name} websocket press",
        timeout_s=1.0,
        delay=0.02,
    )
    assert_edge_count_delta(key_state_before, matrix_down, "pressEdges", len(tokens), f"{name} websocket press")

    release_response = post_input(base_url, "")
    if not release_response.get("ok") or not release_response.get("stdin"):
        raise CheckFailure(f"{name} HTTP release failed: {release_response}")
    after_status = wait_status_counters(
        base_url,
        stdin_before + 2,
        stamp_before + 2,
        initial_delay=0.25,
        timeout_s=1.5,
    )
    matrix_up = wait_for_matrix_state(
        base_url,
        tokens,
        pressed=False,
        label=f"{name} HTTP release",
        timeout_s=1.5,
        delay=0.02,
    )
    assert_edge_count_delta(key_state_before, matrix_up, "releaseEdges", len(tokens), f"{name} HTTP release")
    assert_last_edge(matrix_up, tokens, False, f"{name} HTTP release")

    after_server = read_json(base_url, "/metrics")
    event_after = int(after_server.get("input", {}).get("eventCount") or 0)
    input_ws_after = int(after_server.get("input", {}).get("webSocket", {}).get("receiveCount") or 0)
    stdin_after = int(after_status.get("stdinInputEventCount") or 0)
    stamp_after = int(after_status.get("inputStampCount") or 0)
    if input_ws_after - input_ws_before < 1:
        raise CheckFailure(f"{name} websocket press was not received")
    if event_after - event_before < 2:
        raise CheckFailure(f"{name} server event delta expected >=2, got {event_after - event_before}")
    if stdin_after - stdin_before < 2:
        raise CheckFailure(f"{name} stdin delta expected >=2, got {stdin_after - stdin_before}")
    if stamp_after - stamp_before < 2:
        raise CheckFailure(f"{name} stamp delta expected >=2, got {stamp_after - stamp_before}")
    stdin_error = after_server.get("input", {}).get("stdinError")
    if stdin_error:
        raise CheckFailure(f"{name} stdin error: {stdin_error}")

    return {
        "ok": True,
        "pressTransport": press_response.get("transport"),
        "releaseTransport": release_response.get("transport"),
        "webSocketReceiveDelta": input_ws_after - input_ws_before,
        "serverEventDelta": event_after - event_before,
        "stdinEventDelta": stdin_after - stdin_before,
        "stampDelta": stamp_after - stamp_before,
        "lastInputQueueUs": after_status.get("lastInputQueueUs"),
        "lastInputServerToMatrixUs": after_status.get("lastInputServerToMatrixUs"),
        "lastInputBrowserToMatrixUs": after_status.get("lastInputBrowserToMatrixUs"),
        "matrixDownRows": matrix_down.get("rows"),
        "matrixUpRows": matrix_up.get("rows"),
    }


def check_repeated_hold_resend_idempotency(base_url):
    name = "repeated_hold_resend_idempotency"
    body = "7:7"
    tokens = parse_matrix_tokens(body)
    key_state_before = wait_for_key_matrix_idle(base_url, f"{name} precondition")
    before_server = read_json(base_url, "/metrics")
    before_status = metrics_from_status(base_url)
    event_before = int(before_server.get("input", {}).get("eventCount") or 0)
    input_ws_before = int(before_server.get("input", {}).get("webSocket", {}).get("receiveCount") or 0)
    stdin_before = int(before_status.get("stdinInputEventCount") or 0)
    stamp_before = int(before_status.get("inputStampCount") or 0)

    with connect_websocket(base_url, "/input.ws", name) as sock:
        for index in range(5):
            write_input_websocket_message(sock, body)
            if index == 0:
                matrix_down = wait_for_matrix_state(
                    base_url,
                    tokens,
                    pressed=True,
                    label=f"{name} initial hold",
                    timeout_s=1.0,
                    delay=0.02,
                )
                assert_edge_count_delta(key_state_before, matrix_down, "pressEdges", len(tokens), f"{name} initial hold")
            time.sleep(0.08)
        matrix_still_down = wait_for_counter_advance(
            base_url,
            matrix_down,
            "sampleReads",
            f"{name} repeated hold",
            timeout_s=1.0,
            delay=0.02,
            tokens=tokens,
            pressed=True,
        )
        assert_edge_count_stable(matrix_down, matrix_still_down, "pressEdges", f"{name} repeated hold")
        assert_edge_count_stable(matrix_down, matrix_still_down, "releaseEdges", f"{name} repeated hold")
        write_input_websocket_message(sock, "")

    after_status = wait_status_counters(
        base_url,
        stdin_before + 6,
        stamp_before + 6,
        initial_delay=0.25,
        timeout_s=2.0,
    )
    matrix_up = wait_for_matrix_state(
        base_url,
        tokens,
        pressed=False,
        label=f"{name} release",
        timeout_s=1.5,
        delay=0.02,
    )
    assert_edge_count_delta(key_state_before, matrix_up, "pressEdges", len(tokens), f"{name} release")
    assert_edge_count_delta(key_state_before, matrix_up, "releaseEdges", len(tokens), f"{name} release")
    assert_last_edge(matrix_up, tokens, False, f"{name} release")

    after_server = read_json(base_url, "/metrics")
    event_after = int(after_server.get("input", {}).get("eventCount") or 0)
    input_ws_after = int(after_server.get("input", {}).get("webSocket", {}).get("receiveCount") or 0)
    stdin_after = int(after_status.get("stdinInputEventCount") or 0)
    stamp_after = int(after_status.get("inputStampCount") or 0)
    stdin_error = after_server.get("input", {}).get("stdinError")
    if stdin_error:
        raise CheckFailure(f"{name} stdin error: {stdin_error}")
    if input_ws_after - input_ws_before < 6 or event_after - event_before < 6:
        raise CheckFailure(
            f"{name} expected repeated websocket inputs to arrive, "
            f"wsDelta={input_ws_after - input_ws_before} eventDelta={event_after - event_before}"
        )
    return {
        "ok": True,
        "body": body,
        "repeatMessages": 5,
        "releaseMessages": 1,
        "webSocketReceiveDelta": input_ws_after - input_ws_before,
        "serverEventDelta": event_after - event_before,
        "stdinEventDelta": stdin_after - stdin_before,
        "stampDelta": stamp_after - stamp_before,
        "pressEdgesBefore": key_state_before.get("pressEdges"),
        "pressEdgesDown": matrix_down.get("pressEdges"),
        "pressEdgesAfterRepeatedHold": matrix_still_down.get("pressEdges"),
        "pressEdgesUp": matrix_up.get("pressEdges"),
        "releaseEdgesBefore": key_state_before.get("releaseEdges"),
        "releaseEdgesAfterRepeatedHold": matrix_still_down.get("releaseEdges"),
        "releaseEdgesUp": matrix_up.get("releaseEdges"),
        "sampleReadsDown": matrix_down.get("sampleReads"),
        "sampleReadsAfterRepeatedHold": matrix_still_down.get("sampleReads"),
        "matrixDownRows": matrix_down.get("rows"),
        "matrixStillDownRows": matrix_still_down.get("rows"),
        "matrixUpRows": matrix_up.get("rows"),
    }


def check_input_ws_release_on_close(base_url):
    name = "input_ws_release_on_close"
    body = "7:7"
    tokens = parse_matrix_tokens(body)
    key_state_before = wait_for_key_matrix_idle(base_url, f"{name} precondition")
    before_server = read_json(base_url, "/metrics")
    before_status = metrics_from_status(base_url)
    event_before = int(before_server.get("input", {}).get("eventCount") or 0)
    input_ws_before = int(before_server.get("input", {}).get("webSocket", {}).get("receiveCount") or 0)
    release_on_close_before = int(
        before_server.get("input", {}).get("webSocket", {}).get("releaseOnCloseCount") or 0
    )
    stdin_before = int(before_status.get("stdinInputEventCount") or 0)
    stamp_before = int(before_status.get("inputStampCount") or 0)

    sock = connect_websocket(base_url, "/input.ws", name)
    try:
        write_input_websocket_message(sock, body, release_on_close=True)
        matrix_down = wait_for_matrix_state(
            base_url,
            tokens,
            pressed=True,
            label=f"{name} hold",
            timeout_s=1.0,
            delay=0.02,
        )
        assert_edge_count_delta(key_state_before, matrix_down, "pressEdges", len(tokens), f"{name} hold")
        assert_last_edge(matrix_down, tokens, True, f"{name} hold")
    finally:
        sock.close()

    after_status = wait_status_counters(
        base_url,
        stdin_before + 2,
        stamp_before + 2,
        initial_delay=0.25,
        timeout_s=2.0,
    )
    matrix_up = wait_for_matrix_state(
        base_url,
        tokens,
        pressed=False,
        label=f"{name} disconnect release",
        timeout_s=1.5,
        delay=0.02,
    )
    assert_edge_count_delta(key_state_before, matrix_up, "pressEdges", len(tokens), f"{name} disconnect release")
    assert_edge_count_delta(key_state_before, matrix_up, "releaseEdges", len(tokens), f"{name} disconnect release")
    assert_last_edge(matrix_up, tokens, False, f"{name} disconnect release")

    after_server = read_json(base_url, "/metrics")
    event_after = int(after_server.get("input", {}).get("eventCount") or 0)
    input_ws_after = int(after_server.get("input", {}).get("webSocket", {}).get("receiveCount") or 0)
    release_on_close_after = int(
        after_server.get("input", {}).get("webSocket", {}).get("releaseOnCloseCount") or 0
    )
    stdin_after = int(after_status.get("stdinInputEventCount") or 0)
    stamp_after = int(after_status.get("inputStampCount") or 0)
    stdin_error = after_server.get("input", {}).get("stdinError")
    if stdin_error:
        raise CheckFailure(f"{name} stdin error: {stdin_error}")
    if input_ws_after - input_ws_before < 1:
        raise CheckFailure(f"{name} websocket press was not received")
    if release_on_close_after - release_on_close_before != 1:
        raise CheckFailure(
            f"{name} releaseOnClose delta expected 1, got {release_on_close_after - release_on_close_before}"
        )
    if event_after - event_before < 2:
        raise CheckFailure(f"{name} server event delta expected >=2, got {event_after - event_before}")
    if stdin_after - stdin_before < 2:
        raise CheckFailure(f"{name} stdin delta expected >=2, got {stdin_after - stdin_before}")
    if stamp_after - stamp_before < 2:
        raise CheckFailure(f"{name} stamp delta expected >=2, got {stamp_after - stamp_before}")

    return {
        "ok": True,
        "body": body,
        "webSocketReceiveDelta": input_ws_after - input_ws_before,
        "releaseOnCloseDelta": release_on_close_after - release_on_close_before,
        "serverEventDelta": event_after - event_before,
        "stdinEventDelta": stdin_after - stdin_before,
        "stampDelta": stamp_after - stamp_before,
        "pressEdgesBefore": key_state_before.get("pressEdges"),
        "pressEdgesDown": matrix_down.get("pressEdges"),
        "pressEdgesUp": matrix_up.get("pressEdges"),
        "releaseEdgesBefore": key_state_before.get("releaseEdges"),
        "releaseEdgesUp": matrix_up.get("releaseEdges"),
        "matrixDownRows": matrix_down.get("rows"),
        "matrixUpRows": matrix_up.get("rows"),
        "lastInputQueueUs": after_status.get("lastInputQueueUs"),
        "lastInputServerToMatrixUs": after_status.get("lastInputServerToMatrixUs"),
        "lastInputBrowserToMatrixUs": after_status.get("lastInputBrowserToMatrixUs"),
    }


def check_short_key_tap_min_hold(base_url):
    name = "short_key_tap_min_hold"
    # Use the one-shot protocol used by synthesized App button clicks.  The
    # explicit latch holds for at least 100 ms and, if the sleeping firmware
    # has not sampled the selected row yet, keeps the electrical key down for
    # a bounded 700 ms.  That makes this check independent of the 500 ms
    # diagnostics publication interval while an immediate release still
    # exercises the short-tap path.
    body = f"key:{now_us()}:7:7:100"
    tokens = parse_matrix_tokens(body)
    key_state_before = wait_for_key_matrix_idle(base_url, f"{name} precondition")
    before_server = read_json(base_url, "/metrics")
    before_status = metrics_from_status(base_url)
    event_before = int(before_server.get("input", {}).get("eventCount") or 0)
    input_ws_before = int(before_server.get("input", {}).get("webSocket", {}).get("receiveCount") or 0)
    stdin_before = int(before_status.get("stdinInputEventCount") or 0)
    stamp_before = int(before_status.get("inputStampCount") or 0)

    with connect_websocket(base_url, "/input.ws", name) as sock:
        write_input_websocket_message(sock, body)
        write_input_websocket_message(sock, "")

    observed_down = None
    evidence_state = None
    deadline = time.monotonic() + 0.8
    while time.monotonic() < deadline:
        state = key_state_from_status(base_url)
        evidence_state = state
        rows = state.get("rows") or []
        is_pressed = (
            len(rows) >= 8 and
            all((rows[row] & (1 << column)) == 0 for row, column in tokens)
        )
        if is_pressed:
            observed_down = state
        press_delta = int(state.get("pressEdges") or 0) - int(key_state_before.get("pressEdges") or 0)
        release_delta = int(state.get("releaseEdges") or 0) - int(key_state_before.get("releaseEdges") or 0)
        sample_read_delta = int(state.get("sampleReads") or 0) - int(key_state_before.get("sampleReads") or 0)
        sample_change_delta = (
            int(state.get("sampleChanges") or 0) - int(key_state_before.get("sampleChanges") or 0)
        )
        if observed_down is not None and sample_read_delta > 0:
            break
        if press_delta >= len(tokens) and release_delta >= len(tokens) and sample_change_delta >= len(tokens) * 2:
            break
        time.sleep(0.01)

    if evidence_state is None:
        evidence_state = key_state_from_status(base_url)
    if observed_down is not None:
        assert_edge_count_delta(key_state_before, observed_down, "pressEdges", len(tokens), f"{name} press")
        assert_last_edge(observed_down, tokens, True, f"{name} press")
        assert_counter_advanced(key_state_before, observed_down, "sampleReads", f"{name} sampled hold")
    else:
        press_delta = int(evidence_state.get("pressEdges") or 0) - int(key_state_before.get("pressEdges") or 0)
        release_delta = int(evidence_state.get("releaseEdges") or 0) - int(key_state_before.get("releaseEdges") or 0)
        sample_change_delta = (
            int(evidence_state.get("sampleChanges") or 0) - int(key_state_before.get("sampleChanges") or 0)
        )
        if press_delta < len(tokens) or release_delta < len(tokens) or sample_change_delta < len(tokens) * 2:
            rows = evidence_state.get("rows")
            raise CheckFailure(
                f"{name} expected sampled short tap evidence; "
                f"pressDelta={press_delta} releaseDelta={release_delta} "
                f"sampleChangeDelta={sample_change_delta} rows={rows}"
            )

    matrix_up = wait_for_matrix_state(
        base_url,
        tokens,
        pressed=False,
        label=f"{name} release",
        timeout_s=1.5,
        delay=0.02,
    )
    assert_edge_count_delta(key_state_before, matrix_up, "pressEdges", len(tokens), f"{name} final press")
    assert_edge_count_delta(key_state_before, matrix_up, "releaseEdges", len(tokens), f"{name} final release")
    assert_last_edge(matrix_up, tokens, False, f"{name} release")

    after_status = wait_status_counters(
        base_url,
        stdin_before + 2,
        stamp_before + 2,
        initial_delay=0.05,
        timeout_s=2.0,
    )
    after_server = read_json(base_url, "/metrics")
    event_after = int(after_server.get("input", {}).get("eventCount") or 0)
    input_ws_after = int(after_server.get("input", {}).get("webSocket", {}).get("receiveCount") or 0)
    stdin_after = int(after_status.get("stdinInputEventCount") or 0)
    stamp_after = int(after_status.get("inputStampCount") or 0)
    stdin_error = after_server.get("input", {}).get("stdinError")
    if stdin_error:
        raise CheckFailure(f"{name} stdin error: {stdin_error}")
    if input_ws_after - input_ws_before < 2:
        raise CheckFailure(f"{name} websocket receive delta expected >= 2, got {input_ws_after - input_ws_before}")
    if event_after - event_before < 2:
        raise CheckFailure(f"{name} server event delta expected >= 2, got {event_after - event_before}")
    if stdin_after - stdin_before < 2:
        raise CheckFailure(f"{name} stdin delta expected >= 2, got {stdin_after - stdin_before}")
    if stamp_after - stamp_before < 2:
        raise CheckFailure(f"{name} stamp delta expected >= 2, got {stamp_after - stamp_before}")

    return {
        "ok": True,
        "body": body,
        "releaseBody": "",
        "webSocketReceiveDelta": input_ws_after - input_ws_before,
        "serverEventDelta": event_after - event_before,
        "stdinEventDelta": stdin_after - stdin_before,
        "stampDelta": stamp_after - stamp_before,
        "observedPressed": observed_down is not None,
        "pressEdgesBefore": key_state_before.get("pressEdges"),
        "pressEdgesDown": observed_down.get("pressEdges") if observed_down else None,
        "pressEdgesUp": matrix_up.get("pressEdges"),
        "releaseEdgesBefore": key_state_before.get("releaseEdges"),
        "releaseEdgesUp": matrix_up.get("releaseEdges"),
        "sampleReadsBefore": key_state_before.get("sampleReads"),
        "sampleReadsDown": observed_down.get("sampleReads") if observed_down else None,
        "sampleReadsEvidence": evidence_state.get("sampleReads"),
        "sampleChangesBefore": key_state_before.get("sampleChanges"),
        "sampleChangesEvidence": evidence_state.get("sampleChanges"),
        "matrixDownRows": observed_down.get("rows") if observed_down else None,
        "matrixEvidenceRows": evidence_state.get("rows"),
        "matrixUpRows": matrix_up.get("rows"),
        "lastInputQueueUs": after_status.get("lastInputQueueUs"),
        "lastInputServerToMatrixUs": after_status.get("lastInputServerToMatrixUs"),
        "lastInputBrowserToMatrixUs": after_status.get("lastInputBrowserToMatrixUs"),
    }


def check_rapid_key_burst(base_url):
    name = "rapid_key_burst"
    bodies = [
        "0:4", "",
        "1:4", "",
        "2:4", "",
        "3:4", "",
        "5:4", "",
        "6:4", "",
        "7:7", "",
        "6:5", "",
        "7:4", "",
        "2:2", "",
        "3:2", "",
    ]
    press_bodies = [body for body in bodies if body]
    press_count = sum(len(parse_matrix_tokens(body)) for body in press_bodies)
    key_state_before = wait_for_key_matrix_idle(base_url, f"{name} precondition")
    before_server = read_json(base_url, "/metrics")
    before_status = metrics_from_status(base_url)
    event_before = int(before_server.get("input", {}).get("eventCount") or 0)
    input_ws_before = int(before_server.get("input", {}).get("webSocket", {}).get("receiveCount") or 0)
    stdin_before = int(before_status.get("stdinInputEventCount") or 0)
    stamp_before = int(before_status.get("inputStampCount") or 0)

    with connect_websocket(base_url, "/input.ws", name) as sock:
        for body in bodies:
            write_input_websocket_message(sock, body)
            time.sleep(0.035)

    after_status = wait_status_counters(
        base_url,
        stdin_before + len(bodies),
        stamp_before + len(bodies),
        initial_delay=0.25,
        timeout_s=2.0,
    )
    final_matrix = wait_for_key_matrix_idle(base_url, f"{name} final release", timeout_s=1.5)
    after_server = read_json(base_url, "/metrics")
    event_after = int(after_server.get("input", {}).get("eventCount") or 0)
    input_ws_after = int(after_server.get("input", {}).get("webSocket", {}).get("receiveCount") or 0)
    stdin_after = int(after_status.get("stdinInputEventCount") or 0)
    stamp_after = int(after_status.get("inputStampCount") or 0)
    stdin_error = after_server.get("input", {}).get("stdinError")
    if stdin_error:
        raise CheckFailure(f"{name} stdin error: {stdin_error}")
    if input_ws_after - input_ws_before < len(bodies):
        raise CheckFailure(
            f"{name} websocket receive delta expected >= {len(bodies)}, got {input_ws_after - input_ws_before}"
        )
    if event_after - event_before < len(bodies):
        raise CheckFailure(f"{name} server event delta expected >= {len(bodies)}, got {event_after - event_before}")
    if stdin_after - stdin_before < len(bodies):
        raise CheckFailure(f"{name} stdin delta expected >= {len(bodies)}, got {stdin_after - stdin_before}")
    if stamp_after - stamp_before < len(bodies):
        raise CheckFailure(f"{name} stamp delta expected >= {len(bodies)}, got {stamp_after - stamp_before}")
    assert_edge_count_delta(key_state_before, final_matrix, "pressEdges", press_count, name)
    assert_edge_count_delta(key_state_before, final_matrix, "releaseEdges", press_count, name)

    return {
        "ok": True,
        "pressCount": press_count,
        "messageCount": len(bodies),
        "pressBodies": press_bodies,
        "intervalMs": 35,
        "webSocketReceiveDelta": input_ws_after - input_ws_before,
        "serverEventDelta": event_after - event_before,
        "stdinEventDelta": stdin_after - stdin_before,
        "stampDelta": stamp_after - stamp_before,
        "pressEdgesBefore": key_state_before.get("pressEdges"),
        "pressEdgesAfter": final_matrix.get("pressEdges"),
        "releaseEdgesBefore": key_state_before.get("releaseEdges"),
        "releaseEdgesAfter": final_matrix.get("releaseEdges"),
        "sampleReadsBefore": key_state_before.get("sampleReads"),
        "sampleReadsAfter": final_matrix.get("sampleReads"),
        "sampleReadDelta": int(final_matrix.get("sampleReads") or 0) - int(key_state_before.get("sampleReads") or 0),
        "matrixFinalRows": final_matrix.get("rows"),
        "lastInputQueueUs": after_status.get("lastInputQueueUs"),
        "lastInputServerToMatrixUs": after_status.get("lastInputServerToMatrixUs"),
        "lastInputBrowserToMatrixUs": after_status.get("lastInputBrowserToMatrixUs"),
    }


def check_hardware_hold_rhythm(base_url, name="hardware_hold_right", body="7:7", hold_s=1.0,
                               sample_count=4, scene="hardware_hold_rhythm"):
    tokens = parse_matrix_tokens(body)
    if not tokens:
        raise CheckFailure(f"{name} requires at least one matrix token")
    key_state_before = wait_for_key_matrix_idle(base_url, f"{name} precondition")
    assert_matrix_released(key_state_before, tokens, f"{name} precondition")
    frame_before = raw_frame_capture(base_url)
    before_server = read_json(base_url, "/metrics")
    before_status = metrics_from_status(base_url)
    event_before = int(before_server.get("input", {}).get("eventCount") or 0)
    input_ws_before = int(before_server.get("input", {}).get("webSocket", {}).get("receiveCount") or 0)
    stdin_before = int(before_status.get("stdinInputEventCount") or 0)
    stamp_before = int(before_status.get("inputStampCount") or 0)

    response = send_input(base_url, body)
    if not response.get("ok") or not response.get("stdin"):
        raise CheckFailure(f"{name} input send failed: {response}")

    time.sleep(0.08)
    matrix_down = wait_for_matrix_state(
        base_url,
        tokens,
        pressed=True,
        label=f"{name} initial hold",
        timeout_s=max(0.6, hold_s),
        delay=0.02,
    )
    frame_down = raw_frame_capture(base_url)
    matrix_down = wait_for_counter_advance(
        base_url,
        key_state_before,
        "sampleReads",
        f"{name} initial hold",
        timeout_s=max(0.8, hold_s),
        delay=0.02,
        tokens=tokens,
        pressed=True,
        initial_state=matrix_down,
    )
    assert_matrix_pressed(matrix_down, tokens, f"{name} initial hold")
    assert_edge_count_delta(key_state_before, matrix_down, "pressEdges", len(tokens), f"{name} initial hold")
    assert_edge_count_stable(key_state_before, matrix_down, "releaseEdges", f"{name} initial hold")
    assert_last_edge(matrix_down, tokens, True, f"{name} initial hold")

    sample_count = max(1, int(sample_count))
    # Interactive status is intentionally persisted at most twice per second
    # to avoid continuous disk churn. Sample just beyond that publication
    # window so a healthy key scan is not mistaken for a stale status file.
    sample_delay = max(0.6, hold_s / sample_count)
    hold_started = time.monotonic()
    stable_samples = []
    last_matrix = matrix_down
    last_frame = frame_down
    for index in range(sample_count):
        time.sleep(sample_delay)
        last_matrix = key_state_from_status(base_url)
        last_frame = raw_frame_capture(base_url)
        assert_matrix_pressed(last_matrix, tokens, f"{name} stable sample {index + 1}")
        assert_edge_count_stable(matrix_down, last_matrix, "pressEdges", f"{name} stable sample {index + 1}")
        assert_edge_count_stable(matrix_down, last_matrix, "releaseEdges", f"{name} stable sample {index + 1}")
        assert_counter_advanced(matrix_down, last_matrix, "sampleReads", f"{name} stable sample {index + 1}")
        stable_samples.append({
            "sample": index + 1,
            "scanWrites": last_matrix.get("scanWrites"),
            "sampleReads": last_matrix.get("sampleReads"),
            "pressEdges": last_matrix.get("pressEdges"),
            "releaseEdges": last_matrix.get("releaseEdges"),
            "frame": last_frame[0].get("frame"),
        })
    hold_elapsed_s = max(0.001, time.monotonic() - hold_started)
    hold_frame_delta = int(last_frame[0].get("frame") or 0) - int(frame_down[0].get("frame") or 0)
    hold_lcd_fps = hold_frame_delta / hold_elapsed_s
    if not (45.0 <= hold_lcd_fps <= 80.0):
        release_input_safely(base_url)
        raise CheckFailure(f"{name} hold LCD fps expected 45..80, got {hold_lcd_fps:.3f}")
    assert_counter_advanced(matrix_down, last_matrix, "sampleReads", f"{name} stable hold")

    release_response = send_input(base_url, "")
    after_status = wait_status_counters(base_url, stdin_before + 2, stamp_before + 2, initial_delay=0.35)
    matrix_up = key_state_from_status(base_url)
    frame_after = raw_frame_capture(base_url)
    assert_matrix_released(matrix_up, tokens, f"{name} release")
    assert_edge_count_delta(key_state_before, matrix_up, "pressEdges", len(tokens), f"{name} release")
    assert_edge_count_delta(key_state_before, matrix_up, "releaseEdges", len(tokens), f"{name} release")
    assert_last_edge(matrix_up, tokens, False, f"{name} release")

    after_server = read_json(base_url, "/metrics")
    event_after = int(after_server.get("input", {}).get("eventCount") or 0)
    input_ws_after = int(after_server.get("input", {}).get("webSocket", {}).get("receiveCount") or 0)
    stdin_after = int(after_status.get("stdinInputEventCount") or 0)
    stamp_after = int(after_status.get("inputStampCount") or 0)
    if input_ws_after - input_ws_before < 2:
        raise CheckFailure(
            f"{name} input websocket receive count expected +2, got +{input_ws_after - input_ws_before}"
        )
    if event_after <= event_before:
        raise CheckFailure(f"{name} server event count did not advance")
    if stdin_after <= stdin_before:
        raise CheckFailure(f"{name} emulator stdin event count did not advance")
    if stamp_after <= stamp_before:
        raise CheckFailure(f"{name} input stamp count did not advance")
    assert_le(float(after_status.get("lastInputServerToMatrixUs") or 0), SERVER_TO_MATRIX_US_MAX,
              f"{name} server-to-matrix us")
    stdin_error = after_server.get("input", {}).get("stdinError")
    if stdin_error:
        raise CheckFailure(f"{name} stdin error: {stdin_error}")

    hold_diff = raw_frame_diff(frame_before, frame_down)
    final_diff = raw_frame_diff(frame_before, frame_after)
    return {
        "scene": scene,
        "expectation": {
            "matrix": True,
            "visualRequired": False,
            "release": True,
            "hardwareHold": True,
        },
        "body": body,
        "inputTransport": response.get("transport"),
        "releaseTransport": release_response.get("transport"),
        "inputWebSocketReceiveDelta": input_ws_after - input_ws_before,
        "inputWebSocketError": response.get("webSocketError"),
        "serverEvents": event_after - event_before,
        "stdinEvents": stdin_after - stdin_before,
        "stampEvents": stamp_after - stamp_before,
        "lastInputQueueUs": after_status.get("lastInputQueueUs"),
        "lastInputServerToMatrixUs": after_status.get("lastInputServerToMatrixUs"),
        "lastInputBrowserToMatrixUs": after_status.get("lastInputBrowserToMatrixUs"),
        "keyScanWritesPerSec": after_status.get("keyScanWritesPerSec"),
        "keySampleReadsPerSec": after_status.get("keySampleReadsPerSec"),
        "keySampleChangesPerSec": after_status.get("keySampleChangesPerSec"),
        "lastActiveKeyScanWritesPerSec": after_status.get("lastActiveKeyScanWritesPerSec"),
        "lastActiveKeySampleReadsPerSec": after_status.get("lastActiveKeySampleReadsPerSec"),
        "lastActiveKeySampleChangesPerSec": after_status.get("lastActiveKeySampleChangesPerSec"),
        "maxKeySampleReadsPerSec": after_status.get("maxKeySampleReadsPerSec"),
        "hardwareRhythm": {
            "stableSamples": len(stable_samples),
            "holdWallMs": round(hold_elapsed_s * 1000.0, 3),
            "holdFrameDelta": hold_frame_delta,
            "holdLcdFps": round(hold_lcd_fps, 3),
            "pressEdgeDeltaDuringHold": int(last_matrix.get("pressEdges") or 0) -
                                        int(matrix_down.get("pressEdges") or 0),
            "releaseEdgeDeltaDuringHold": int(last_matrix.get("releaseEdges") or 0) -
                                          int(matrix_down.get("releaseEdges") or 0),
            "scanWriteDeltaDuringHold": int(last_matrix.get("scanWrites") or 0) -
                                        int(matrix_down.get("scanWrites") or 0),
            "sampleReadDeltaDuringHold": int(last_matrix.get("sampleReads") or 0) -
                                         int(matrix_down.get("sampleReads") or 0),
            "samples": stable_samples,
        },
        "visual": {
            "before": frame_before[0],
            "hold": frame_down[0],
            "after": frame_after[0],
            "holdDiff": hold_diff,
            "finalDiff": final_diff,
            "maxByteDiff": max(hold_diff.get("byteDiff", 0), final_diff.get("byteDiff", 0)),
            "finalByteDiff": int(final_diff.get("byteDiff") or 0),
        },
        "pressEdgesBefore": key_state_before.get("pressEdges"),
        "pressEdgesDown": matrix_down.get("pressEdges"),
        "releaseEdgesBefore": key_state_before.get("releaseEdges"),
        "releaseEdgesUp": matrix_up.get("releaseEdges"),
        "scanWritesBefore": key_state_before.get("scanWrites"),
        "scanWritesDown": matrix_down.get("scanWrites"),
        "scanWritesUp": matrix_up.get("scanWrites"),
        "sampleReadsBefore": key_state_before.get("sampleReads"),
        "sampleReadsDown": matrix_down.get("sampleReads"),
        "sampleReadsUp": matrix_up.get("sampleReads"),
        "sampleChangesBefore": key_state_before.get("sampleChanges"),
        "sampleChangesUp": matrix_up.get("sampleChanges"),
        "lastEdge": {
            "row": matrix_up.get("lastEdgeRow"),
            "column": matrix_up.get("lastEdgeColumn"),
            "pressed": matrix_up.get("lastEdgePressed"),
        },
        "matrixDownRows": matrix_down.get("rows"),
        "matrixUpRows": matrix_up.get("rows"),
    }


def check_realistic_operation_flow(base_url):
    name = "realistic_operation_flow"
    steps = [
        {"name": "start", "body": "0:7", "hold_s": 0.18, "settle_s": 0.12},
        {"name": "enter", "body": "5:4", "hold_s": 0.18, "settle_s": 0.12},
        {"name": "right_short", "body": "7:7", "hold_s": 0.14, "settle_s": 0.08},
        {
            "name": "right_hold",
            "body": "7:7",
            "hold_s": 0.9,
            "settle_s": 0.12,
            "stable_samples": 4,
        },
        {"name": "down_short", "body": "7:4", "hold_s": 0.14, "settle_s": 0.08},
        {"name": "up_short", "body": "6:5", "hold_s": 0.14, "settle_s": 0.08},
        {"name": "left_short", "body": "6:4", "hold_s": 0.14, "settle_s": 0.08},
        {"name": "text_a", "body": "2:2", "hold_s": 0.12, "settle_s": 0.08},
        {"name": "text_s", "body": "3:2", "hold_s": 0.12, "settle_s": 0.08},
        {"name": "text_d", "body": "4:2", "hold_s": 0.12, "settle_s": 0.08},
        {"name": "delete", "body": "1:4", "hold_s": 0.16, "settle_s": 0.10},
        {"name": "shift_right_combo", "body": "key6:4 7:7", "hold_s": 0.22, "settle_s": 0.14},
        {"name": "shift_left_combo", "body": "key6:4 6:4", "hold_s": 0.22, "settle_s": 0.14},
        {"name": "menu", "body": "0:4", "hold_s": 0.18, "settle_s": 0.12},
        {"name": "exit", "body": "4:4", "hold_s": 0.18, "settle_s": 0.12},
    ]
    key_state_before = wait_for_key_matrix_idle(base_url, f"{name} precondition")
    frame_before = raw_frame_capture(base_url)
    before_server = read_json(base_url, "/metrics")
    before_status = metrics_from_status(base_url)
    event_before = int(before_server.get("input", {}).get("eventCount") or 0)
    input_ws_before = int(before_server.get("input", {}).get("webSocket", {}).get("receiveCount") or 0)
    stdin_before = int(before_status.get("stdinInputEventCount") or 0)
    stamp_before = int(before_status.get("inputStampCount") or 0)

    started = time.monotonic()
    messages_sent = 0
    expected_matrix_edges = 0
    key6_steps = 0
    step_results = []
    status_samples = []
    latency_server_us = []
    latency_browser_us = []
    queue_us = []
    first_matrix_down = None
    last_matrix_up = None
    first_key6_down = None
    last_key6_up = None
    max_step_visual_diff = 0
    frame_after = frame_before
    sock = None
    try:
        sock = connect_websocket(base_url, "/input.ws", name)
        for index, step in enumerate(steps):
            step_name = step["name"]
            body = step["body"]
            tokens = parse_matrix_tokens(body)
            key6_bits = parse_key6_tokens(body)
            if not tokens:
                raise CheckFailure(f"{name} step {step_name} must include a matrix key")
            if key6_bits:
                key6_steps += 1
            expected_matrix_edges += len(tokens)
            step_before = wait_for_key_matrix_idle(base_url, f"{name} {step_name} precondition")
            frame_step_before = raw_frame_capture(base_url)
            write_input_websocket_message(sock, body, release_on_close=True)
            messages_sent += 1

            hold_s = max(0.08, float(step.get("hold_s", 0.16)))
            first_probe_delay = min(max(hold_s * 0.45, 0.05), 0.18)
            time.sleep(first_probe_delay)
            matrix_down = wait_for_matrix_state(
                base_url,
                tokens,
                pressed=True,
                label=f"{name} {step_name} hold",
                timeout_s=max(0.7, hold_s),
                delay=0.015,
            )
            matrix_down = wait_for_counter_advance(
                base_url,
                step_before,
                "sampleReads",
                f"{name} {step_name} hold",
                timeout_s=max(0.8, hold_s),
                delay=0.015,
                tokens=tokens,
                pressed=True,
                initial_state=matrix_down,
            )
            assert_edge_count_delta(step_before, matrix_down, "pressEdges", len(tokens), f"{name} {step_name} hold")
            assert_edge_count_stable(step_before, matrix_down, "releaseEdges", f"{name} {step_name} hold")
            assert_last_edge(matrix_down, tokens, True, f"{name} {step_name} hold")
            if first_matrix_down is None:
                first_matrix_down = matrix_down

            key6_down = None
            if key6_bits:
                key6_down = wait_for_key6_state(
                    base_url,
                    key6_bits,
                    pressed=True,
                    label=f"{name} {step_name} key6 hold",
                    timeout_s=max(0.8, hold_s),
                    delay=0.015,
                )
                if first_key6_down is None:
                    first_key6_down = key6_down

            stable_samples = []
            sample_count = max(0, int(step.get("stable_samples", 0)))
            if sample_count:
                sample_delay = max(0.6, (hold_s - first_probe_delay) / max(1, sample_count))
                for sample_index in range(sample_count):
                    time.sleep(sample_delay)
                    stable = key_state_from_status(base_url)
                    assert_matrix_pressed(stable, tokens, f"{name} {step_name} stable {sample_index + 1}")
                    assert_edge_count_stable(matrix_down, stable, "pressEdges", f"{name} {step_name} stable")
                    assert_edge_count_stable(matrix_down, stable, "releaseEdges", f"{name} {step_name} stable")
                    assert_counter_advanced(matrix_down, stable, "sampleReads", f"{name} {step_name} stable")
                    stable_samples.append({
                        "sample": sample_index + 1,
                        "scanWrites": stable.get("scanWrites"),
                        "sampleReads": stable.get("sampleReads"),
                        "pressEdges": stable.get("pressEdges"),
                        "releaseEdges": stable.get("releaseEdges"),
                    })
            else:
                time.sleep(max(0.0, hold_s - first_probe_delay))

            write_input_websocket_message(sock, "", release_on_close=True)
            messages_sent += 1
            after_status = wait_status_counters(
                base_url,
                stdin_before + messages_sent,
                stamp_before + messages_sent,
                initial_delay=float(step.get("settle_s", 0.1)),
                timeout_s=2.0,
            )
            status_samples.append(after_status)
            if after_status:
                latency_server_us.append(after_status.get("lastInputServerToMatrixUs"))
                latency_browser_us.append(after_status.get("lastInputBrowserToMatrixUs"))
                queue_us.append(after_status.get("lastInputQueueUs"))
                assert_le(
                    float(after_status.get("lastInputServerToMatrixUs") or 0),
                    SERVER_TO_MATRIX_US_MAX,
                    f"{name} {step_name} server-to-matrix us",
                )

            matrix_up = wait_for_matrix_state(
                base_url,
                tokens,
                pressed=False,
                label=f"{name} {step_name} release",
                timeout_s=1.0,
                delay=0.015,
            )
            assert_edge_count_delta(step_before, matrix_up, "pressEdges", len(tokens), f"{name} {step_name} release")
            assert_edge_count_delta(step_before, matrix_up, "releaseEdges", len(tokens), f"{name} {step_name} release")
            assert_last_edge(matrix_up, tokens, False, f"{name} {step_name} release")
            last_matrix_up = matrix_up

            key6_up = None
            if key6_bits:
                key6_up = wait_for_key6_state(
                    base_url,
                    key6_bits,
                    pressed=False,
                    label=f"{name} {step_name} key6 release",
                    timeout_s=1.0,
                    delay=0.015,
                )
                last_key6_up = key6_up

            frame_step_after = raw_frame_capture(base_url)
            frame_after = frame_step_after
            step_diff = raw_frame_diff(frame_step_before, frame_step_after)
            max_step_visual_diff = max(max_step_visual_diff, int(step_diff.get("byteDiff") or 0))
            if int(step_diff.get("frameDelta") or 0) <= 0:
                raise CheckFailure(f"{name} {step_name} raw frame did not advance")

            step_results.append({
                "index": index,
                "name": step_name,
                "body": body,
                "tokens": [f"{row}:{column}" for row, column in tokens],
                "key6Bits": key6_bits,
                "holdMs": round(hold_s * 1000.0, 3),
                "stableSampleCount": len(stable_samples),
                "stableSamples": stable_samples,
                "pressEdgeDelta": int(matrix_down.get("pressEdges") or 0) - int(step_before.get("pressEdges") or 0),
                "releaseEdgeDelta": int(matrix_up.get("releaseEdges") or 0) - int(step_before.get("releaseEdges") or 0),
                "sampleReadDelta": int(matrix_up.get("sampleReads") or 0) - int(step_before.get("sampleReads") or 0),
                "frameDelta": step_diff.get("frameDelta"),
                "byteDiff": step_diff.get("byteDiff"),
                "lastInputServerToMatrixUs": after_status.get("lastInputServerToMatrixUs"),
                "lastInputBrowserToMatrixUs": after_status.get("lastInputBrowserToMatrixUs"),
                "lastInputQueueUs": after_status.get("lastInputQueueUs"),
                "matrixDownRows": matrix_down.get("rows"),
                "matrixUpRows": matrix_up.get("rows"),
                "key6DataDown": key6_down.get("key6Data") if key6_down else None,
                "key6DataUp": key6_up.get("key6Data") if key6_up else None,
            })
    except Exception:
        release_input_safely(base_url)
        raise
    finally:
        if sock is not None:
            try:
                sock.close()
            except OSError:
                pass

    final_status = wait_status_counters(
        base_url,
        stdin_before + messages_sent,
        stamp_before + messages_sent,
        initial_delay=0.2,
        timeout_s=2.0,
    )
    final_matrix = wait_for_key_matrix_idle(base_url, f"{name} final release", timeout_s=2.0)
    after_server = read_json(base_url, "/metrics")
    event_after = int(after_server.get("input", {}).get("eventCount") or 0)
    input_ws_after = int(after_server.get("input", {}).get("webSocket", {}).get("receiveCount") or 0)
    stdin_after = int(final_status.get("stdinInputEventCount") or 0)
    stamp_after = int(final_status.get("inputStampCount") or 0)
    stdin_error = after_server.get("input", {}).get("stdinError")
    if stdin_error:
        raise CheckFailure(f"{name} stdin error: {stdin_error}")
    if input_ws_after - input_ws_before < messages_sent:
        raise CheckFailure(
            f"{name} websocket receive delta expected >= {messages_sent}, got {input_ws_after - input_ws_before}"
        )
    if event_after - event_before < messages_sent:
        raise CheckFailure(f"{name} server event delta expected >= {messages_sent}, got {event_after - event_before}")
    if stdin_after - stdin_before < messages_sent:
        raise CheckFailure(f"{name} stdin delta expected >= {messages_sent}, got {stdin_after - stdin_before}")
    if stamp_after - stamp_before < messages_sent:
        raise CheckFailure(f"{name} stamp delta expected >= {messages_sent}, got {stamp_after - stamp_before}")
    assert_edge_count_delta(key_state_before, final_matrix, "pressEdges", expected_matrix_edges, name)
    assert_edge_count_delta(key_state_before, final_matrix, "releaseEdges", expected_matrix_edges, name)

    elapsed_s = max(0.001, time.monotonic() - started)
    flow_frame_delta = int(frame_after[0].get("frame") or 0) - int(frame_before[0].get("frame") or 0)
    flow_lcd_fps = flow_frame_delta / elapsed_s
    if not (45.0 <= flow_lcd_fps <= 80.0):
        raise CheckFailure(f"{name} flow LCD fps expected 45..80, got {flow_lcd_fps:.3f}")
    final_diff = raw_frame_diff(frame_before, frame_after)

    return {
        "ok": True,
        "scene": name,
        "expectation": {
            "matrix": True,
            "key6": key6_steps > 0,
            "visualRequired": False,
            "release": True,
            "continuousFlow": True,
        },
        "stepCount": len(steps),
        "messageCount": messages_sent,
        "expectedMatrixEdges": expected_matrix_edges,
        "key6StepCount": key6_steps,
        "webSocketReceiveDelta": input_ws_after - input_ws_before,
        "serverEvents": event_after - event_before,
        "stdinEvents": stdin_after - stdin_before,
        "stampEvents": stamp_after - stamp_before,
        "flowWallMs": round(elapsed_s * 1000.0, 3),
        "flowFrameDelta": flow_frame_delta,
        "flowLcdFps": round(flow_lcd_fps, 3),
        "lcdcFramesPerSec": metric_stats(status_samples, "lcdcFramesPerSec"),
        "peripheralTimeScale": metric_stats(status_samples, "peripheralTimeScale"),
        "lastInputQueueUs": final_status.get("lastInputQueueUs"),
        "lastInputServerToMatrixUs": final_status.get("lastInputServerToMatrixUs"),
        "lastInputBrowserToMatrixUs": final_status.get("lastInputBrowserToMatrixUs"),
        "latency": {
            "serverToMatrixUs": numeric_stats(latency_server_us),
            "browserToMatrixUs": numeric_stats(latency_browser_us),
            "queueUs": numeric_stats(queue_us),
        },
        "pressEdgesBefore": key_state_before.get("pressEdges"),
        "pressEdgesDown": first_matrix_down.get("pressEdges") if first_matrix_down else None,
        "pressEdgesAfter": final_matrix.get("pressEdges"),
        "releaseEdgesBefore": key_state_before.get("releaseEdges"),
        "releaseEdgesUp": final_matrix.get("releaseEdges"),
        "scanWritesBefore": key_state_before.get("scanWrites"),
        "scanWritesDown": first_matrix_down.get("scanWrites") if first_matrix_down else None,
        "scanWritesUp": final_matrix.get("scanWrites"),
        "sampleReadsBefore": key_state_before.get("sampleReads"),
        "sampleReadsDown": first_matrix_down.get("sampleReads") if first_matrix_down else None,
        "sampleReadsUp": final_matrix.get("sampleReads"),
        "sampleChangesBefore": key_state_before.get("sampleChanges"),
        "sampleChangesUp": final_matrix.get("sampleChanges"),
        "key6Bits": [4] if key6_steps else [],
        "key6DataDown": first_key6_down.get("key6Data") if first_key6_down else None,
        "key6DataUp": last_key6_up.get("key6Data") if last_key6_up else None,
        "visual": {
            "before": frame_before[0],
            "after": frame_after[0],
            "finalDiff": final_diff,
            "maxByteDiff": max(max_step_visual_diff, int(final_diff.get("byteDiff") or 0)),
            "finalByteDiff": int(final_diff.get("byteDiff") or 0),
        },
        "matrixDownRows": first_matrix_down.get("rows") if first_matrix_down else None,
        "matrixUpRows": final_matrix.get("rows"),
        "steps": step_results,
    }


def check_dictionary_search_responsiveness(base_url):
    name = "dictionary_search_responsiveness"
    reset_ready = reset_preview(base_url, startup_timeout_s=60.0)
    reset_ready["bootPromptAutoClear"] = wait_for_boot_prompt_auto_clear(base_url, timeout_s=60.0)
    wait_for_key_matrix_idle(base_url, f"{name} reset idle", timeout_s=3.0)
    steps = [
        {"name": "translate", "body": "1:7", "hold_s": 0.22, "settle_s": 3.0},
        {"name": "text_a", "body": "2:2", "hold_s": 0.12, "settle_s": 0.18},
        {"name": "text_s", "body": "3:2", "hold_s": 0.12, "settle_s": 0.18},
        {"name": "text_d", "body": "4:2", "hold_s": 0.12, "settle_s": 0.18},
        {"name": "enter_search", "body": "5:4", "hold_s": 0.20, "settle_s": 1.0},
    ]
    step_results = []
    for step in steps:
        step_results.append(check_input_scenario(
            base_url,
            f"{name}_{step['name']}",
            step["body"],
            hold_s=step["hold_s"],
            after_release_s=step["settle_s"],
            scene=name,
            visual_required=False,
        ))

    search_samples = collect_status_samples(base_url, count=16, delay=0.25)
    search_metrics = median_status_metrics(search_samples)
    search_sleeping = search_metrics.get("status") == "halted"
    if not status_window_is_realtime(search_metrics) and not search_sleeping:
        raise CheckFailure(
            f"{name} search window neither realtime nor firmware sleep: "
            f"timeScale={search_metrics.get('peripheralTimeScale')} "
            f"fps={search_metrics.get('lcdcFramesPerSec')}"
        )

    post_search_input = check_input_scenario(
        base_url,
        f"{name}_post_search_right",
        "7:7",
        hold_s=0.16,
        after_release_s=0.25,
        scene=name,
        visual_required=False,
    )
    sample_delta = sum(input_sample_read_delta(result) for result in step_results)
    sample_delta += input_sample_read_delta(post_search_input)
    visual_max = max(
        [int(result.get("visual", {}).get("maxByteDiff") or 0) for result in step_results]
        + [int(post_search_input.get("visual", {}).get("maxByteDiff") or 0)]
    )
    visual_final = int(post_search_input.get("visual", {}).get("finalByteDiff") or 0)
    return {
        "ok": True,
        "scene": name,
        "expectation": {
            "matrix": True,
            "key6": False,
            "visualRequired": False,
            "release": True,
            "dictionarySearch": True,
            "postSearchResponsive": True,
        },
        "resetReadyMs": reset_ready.get("readyMs"),
        "stepCount": len(steps),
        "searchWindowSamples": len(search_samples),
        "searchWindow": {
            "firmwareSleeping": search_sleeping,
            "peripheralTimeScale": search_metrics.get("peripheralTimeScale"),
            "lcdcFramesPerSec": search_metrics.get("lcdcFramesPerSec"),
            "stepsPerSec": search_metrics.get("stepsPerSec"),
            "cyclesPerSec": search_metrics.get("cyclesPerSec"),
        },
        "peripheralTimeScale": metric_stats(search_samples, "peripheralTimeScale"),
        "lcdcFramesPerSec": metric_stats(search_samples, "lcdcFramesPerSec"),
        "sampleReadDelta": sample_delta,
        "lastInputServerToMatrixUs": post_search_input.get("lastInputServerToMatrixUs"),
        "lastInputBrowserToMatrixUs": post_search_input.get("lastInputBrowserToMatrixUs"),
        "lastInputQueueUs": post_search_input.get("lastInputQueueUs"),
        "lastActiveKeySampleReadsPerSec": post_search_input.get("lastActiveKeySampleReadsPerSec"),
        "matrixDownRows": post_search_input.get("matrixDownRows"),
        "matrixUpRows": post_search_input.get("matrixUpRows"),
        "visual": {
            "maxByteDiff": visual_max,
            "finalByteDiff": visual_final,
        },
        "steps": step_results,
        "postSearchInput": post_search_input,
    }


def summarize_scene_coverage(startup, baseline, input_scenarios, visual_threshold):
    coverage = {
        "boot": {
            "checked": startup is not None,
            "readyMs": startup.get("readyMs") if startup else None,
            "firstRawFrameMs": startup.get("firstRawFrameMs") if startup else None,
            "firstStableClockMs": startup.get("firstStableClockMs") if startup else None,
        },
        "idleDisplay": {
            "checked": True,
            "frameDelta": baseline.get("idleVisual", {}).get("diff", {}).get("frameDelta"),
            "byteDiff": baseline.get("idleVisual", {}).get("diff", {}).get("byteDiff"),
        },
        "thresholds": {
            "visualByteDiff": visual_threshold,
        },
        "inputScenes": [],
    }
    required_visual = 0
    passed_visual = 0
    matrix_checked = 0
    sample_checked = 0
    hardware_checked = 0
    key6_checked = 0
    scenes = set()
    for name, result in input_scenarios:
        visual = result.get("visual", {})
        expectation = result.get("expectation", {})
        hardware_rhythm = result.get("hardwareRhythm", {})
        max_byte_diff = int(visual.get("maxByteDiff") or 0)
        final_byte_diff = int(visual.get("finalByteDiff") or visual.get("finalDiff", {}).get("byteDiff") or 0)
        visual_required = bool(expectation.get("visualRequired"))
        matrix_ok = bool(result.get("matrixDownRows") and result.get("matrixUpRows"))
        key6_ok = bool(result.get("key6Bits") and result.get("key6DataDown") and result.get("key6DataUp"))
        sample_delta = input_sample_read_delta(result)
        scene = result.get("scene") or "input"
        scenes.add(scene)
        if visual_required:
            required_visual += 1
            if max_byte_diff > visual_threshold:
                passed_visual += 1
        if matrix_ok:
            matrix_checked += 1
        if sample_delta > 0:
            sample_checked += 1
        if hardware_rhythm:
            hardware_checked += 1
        if key6_ok:
            key6_checked += 1
        coverage["inputScenes"].append({
            "name": name,
            "scene": scene,
            "matrixChecked": matrix_ok,
            "key6Checked": key6_ok,
            "sampleReadDelta": sample_delta,
            "visualRequired": visual_required,
            "visualPassed": (not visual_required) or max_byte_diff > visual_threshold,
            "maxByteDiff": max_byte_diff,
            "finalByteDiff": final_byte_diff,
            "serverToMatrixUs": result.get("lastInputServerToMatrixUs"),
            "browserToMatrixUs": result.get("lastInputBrowserToMatrixUs"),
            "lastActiveKeySampleReadsPerSec": result.get("lastActiveKeySampleReadsPerSec"),
            "hardwareRhythm": {
                "checked": bool(hardware_rhythm),
                "holdLcdFps": hardware_rhythm.get("holdLcdFps"),
                "pressEdgeDeltaDuringHold": hardware_rhythm.get("pressEdgeDeltaDuringHold"),
                "releaseEdgeDeltaDuringHold": hardware_rhythm.get("releaseEdgeDeltaDuringHold"),
                "scanWriteDeltaDuringHold": hardware_rhythm.get("scanWriteDeltaDuringHold"),
                "sampleReadDeltaDuringHold": hardware_rhythm.get("sampleReadDeltaDuringHold"),
            },
        })
    coverage["summary"] = {
        "scenes": sorted(scenes),
        "inputScenarioCount": len(input_scenarios),
        "matrixChecked": matrix_checked,
        "sampleChecked": sample_checked,
        "hardwareRhythmChecked": hardware_checked,
        "key6Checked": key6_checked,
        "visualRequired": required_visual,
        "visualPassed": passed_visual,
    }
    required_scenes = {
        "menu_transition",
        "long_direction_hold",
        "combo_key",
        "text_input_key",
        "timestamped_input_event",
        "hardware_hold_rhythm",
        "realistic_operation_flow",
        "dictionary_search_responsiveness",
    }
    missing = sorted(required_scenes - scenes)
    if missing:
        raise CheckFailure(f"fixed scene coverage missing: {', '.join(missing)}")
    if matrix_checked != len(input_scenarios) or sample_checked != len(input_scenarios):
        raise CheckFailure(
            f"input scene coverage incomplete: matrix={matrix_checked}/{len(input_scenarios)} "
            f"sample={sample_checked}/{len(input_scenarios)}"
        )
    if passed_visual != required_visual:
        raise CheckFailure(f"visual scene coverage incomplete: {passed_visual}/{required_visual}")
    if hardware_checked <= 0:
        raise CheckFailure("hardware hold rhythm coverage missing")
    if key6_checked <= 0:
        raise CheckFailure("KEY6 combo coverage missing")
    return coverage


def summarize_performance(startup, baseline, input_scenarios, final_status, visual_threshold):
    status_samples = baseline.get("statusSamples", [])
    input_results = [result for _, result in input_scenarios]
    hardware_results = [
        result.get("hardwareRhythm", {})
        for result in input_results
        if result.get("hardwareRhythm")
    ]
    server_to_matrix = numeric_metric_values(input_results, "lastInputServerToMatrixUs")
    browser_to_matrix = numeric_metric_values(input_results, "lastInputBrowserToMatrixUs")
    input_queue = numeric_metric_values(input_results, "lastInputQueueUs")
    visual_diffs = [
        int(result.get("visual", {}).get("maxByteDiff") or 0)
        for result in input_results
    ]
    final_visual_diffs = [
        int(result.get("visual", {}).get("finalByteDiff") or
            result.get("visual", {}).get("finalDiff", {}).get("byteDiff") or 0)
        for result in input_results
    ]
    sample_deltas = [input_sample_read_delta(result) for result in input_results]
    active_sample_rates = numeric_metric_values(input_results, "lastActiveKeySampleReadsPerSec")

    thresholds = {
        "startupReadyMsMax": 45000,
        "firstRawFrameMsMax": 30000,
        "firstStableClockMsMax": 30000,
        "lcdcFramesPerSecMin": 50.0,
        "lcdcFramesPerSecMax": 75.0,
        "webSocketFrameIntervalP95MsMax": 35.0,
        "webSocketFrameIntervalMaxMsMax": 120.0,
        "webSocketFrameLateRatioMax": 0.2,
        "webSocketDuplicateFrameCountMax": 0,
        "rawFrameWriteUsMax": 20000,
        "serverToMatrixUsMax": SERVER_TO_MATRIX_US_MAX,
        "browserToMatrixUsMax": 100000,
        "keySampleReadDeltaMin": 1,
        "busAccessesPerSecMin": 0.0,
        "visualByteDiffThreshold": visual_threshold,
        "holdLcdFpsMin": 45.0,
        "holdLcdFpsMax": 80.0,
        "holdScanWriteDeltaMin": 0,
        "holdSampleReadDeltaMin": 1,
        "holdEdgeDeltaMax": 0,
    }

    summary = {
        "thresholds": thresholds,
        "startup": {
            "readyMs": startup.get("readyMs") if startup else None,
            "firstRawFrameMs": startup.get("firstRawFrameMs") if startup else None,
            "firstStableClockMs": startup.get("firstStableClockMs") if startup else None,
            "resetTotalMs": startup.get("resetTotalMs") if startup else None,
            "survivalReset": startup.get("survivalReset") if startup else None,
            "frameWebSocketResetSurvival": startup.get("frameWebSocketResetSurvival") if startup else None,
            "inputWebSocketResetSurvival": startup.get("inputWebSocketResetSurvival") if startup else None,
        },
        "cpu": {
            "cyclesPerSec": metric_stats(status_samples, "cyclesPerSec"),
            "stepsPerSec": metric_stats(status_samples, "stepsPerSec"),
            "avgCpuStepUs": metric_stats(status_samples, "avgCpuStepUs"),
            "avgPeripheralAdvanceUs": metric_stats(status_samples, "avgPeripheralAdvanceUs"),
            "busAccessesPerSec": metric_stats(status_samples, "busAccessesPerSec"),
            "busFetchesPerSec": metric_stats(status_samples, "busFetchesPerSec"),
            "busReadsPerSec": metric_stats(status_samples, "busReadsPerSec"),
            "busWritesPerSec": metric_stats(status_samples, "busWritesPerSec"),
            "busRegionsPerSec": {
                "ram": metric_stats(status_samples, "busRamAccessesPerSec"),
                "vram": metric_stats(status_samples, "busVramAccessesPerSec"),
                "sdram": metric_stats(status_samples, "busSdramAccessesPerSec"),
                "externalLow": metric_stats(status_samples, "busExternalLowAccessesPerSec"),
                "rom": metric_stats(status_samples, "busRomAccessesPerSec"),
                "io": metric_stats(status_samples, "busIoAccessesPerSec"),
                "unknown": metric_stats(status_samples, "busUnknownRegionAccessesPerSec"),
            },
            "waitSkipCount": final_status.get("waitSkipCount"),
            "waitSkipInstructions": final_status.get("waitSkipInstructions"),
            "waitSkipCompressionRatio": final_status.get("waitSkipCompressionRatio"),
            "waitSkipKindCounts": final_status.get("waitSkipKindCounts"),
            "waitSkipKindInstructions": final_status.get("waitSkipKindInstructions"),
            "waitSkipKindMaxInstructions": final_status.get("waitSkipKindMaxInstructions"),
            "idleBoostCount": final_status.get("idleBoostCount"),
        },
        "display": {
            "lcdcFramesPerSec": metric_stats(status_samples, "lcdcFramesPerSec"),
            "peripheralTimeScale": metric_stats(status_samples, "peripheralTimeScale"),
            "rawFrameWriteUs": metric_stats(status_samples, "lastRawFrameWriteUs"),
            "maxRawFrameWriteUs": final_status.get("maxRawFrameWriteUs"),
            "webSocketFrameIntervalMs": baseline.get("webSocketFrameInterval", {}).get("intervalMs"),
            "webSocketFrameLateCount": baseline.get("webSocketFrameInterval", {}).get("lateCount"),
            "webSocketFrameCount": baseline.get("webSocketFrameInterval", {}).get("frameCount"),
            "webSocketDuplicateFrameCount": baseline.get("webSocketFrameInterval", {}).get("duplicateFrameCount"),
            "webSocketSlowClientCloseCount": (
                baseline.get("server", {})
                .get("frame", {})
                .get("raw", {})
                .get("webSocket", {})
                .get("slowClientCloseCount")
            ),
            "bmpWriteCount": final_status.get("bmpWriteCount"),
            "rawFrameWriteCount": final_status.get("rawFrameWriteCount"),
        },
        "input": {
            "serverToMatrixUs": {
                "p50": median(server_to_matrix),
                "p95": percentile(server_to_matrix, 0.95),
                "p99": percentile(server_to_matrix, 0.99),
                "p999": percentile(server_to_matrix, 0.999),
                "max": max(server_to_matrix) if server_to_matrix else None,
            },
            "browserToMatrixUs": {
                "p50": median(browser_to_matrix),
                "p95": percentile(browser_to_matrix, 0.95),
                "p99": percentile(browser_to_matrix, 0.99),
                "p999": percentile(browser_to_matrix, 0.999),
                "max": max(browser_to_matrix) if browser_to_matrix else None,
            },
            "queueUs": {
                "p50": median(input_queue),
                "p95": percentile(input_queue, 0.95),
                "p99": percentile(input_queue, 0.99),
                "p999": percentile(input_queue, 0.999),
                "max": max(input_queue) if input_queue else None,
            },
            "scenarioCount": len(input_results),
            "stdinEvents": final_status.get("stdinInputEventCount"),
            "inputStampCount": final_status.get("inputStampCount"),
        },
        "keyHardware": {
            "sampleReadDelta": {
                "min": min(sample_deltas) if sample_deltas else None,
                "p50": median(sample_deltas),
                "max": max(sample_deltas) if sample_deltas else None,
            },
            "lastActiveSampleReadsPerSec": {
                "p50": median(active_sample_rates),
                "p95": percentile(active_sample_rates, 0.95),
                "max": max(active_sample_rates) if active_sample_rates else None,
            },
            "maxKeySampleReadsPerSec": final_status.get("maxKeySampleReadsPerSec"),
            "maxKeyScanWritesPerSec": final_status.get("maxKeyScanWritesPerSec"),
            "holdRhythm": {
                "scenarioCount": len(hardware_results),
                "holdLcdFps": metric_stats(hardware_results, "holdLcdFps"),
                "stableSamples": metric_stats(hardware_results, "stableSamples"),
                "scanWriteDeltaDuringHold": metric_stats(hardware_results, "scanWriteDeltaDuringHold"),
                "sampleReadDeltaDuringHold": metric_stats(hardware_results, "sampleReadDeltaDuringHold"),
                "pressEdgeDeltaDuringHold": metric_stats(hardware_results, "pressEdgeDeltaDuringHold"),
                "releaseEdgeDeltaDuringHold": metric_stats(hardware_results, "releaseEdgeDeltaDuringHold"),
            },
        },
        "visual": {
            "maxInputByteDiff": max(visual_diffs) if visual_diffs else None,
            "maxFinalInputByteDiff": max(final_visual_diffs) if final_visual_diffs else None,
            "requiredThreshold": visual_threshold,
        },
    }

    failures = []
    startup_metrics = summary["startup"]
    if startup_metrics["readyMs"] is not None and startup_metrics["readyMs"] > thresholds["startupReadyMsMax"]:
        failures.append(f"startup readyMs {startup_metrics['readyMs']} > {thresholds['startupReadyMsMax']}")
    if startup_metrics["firstRawFrameMs"] is not None and startup_metrics["firstRawFrameMs"] > thresholds["firstRawFrameMsMax"]:
        failures.append(
            f"firstRawFrameMs {startup_metrics['firstRawFrameMs']} > {thresholds['firstRawFrameMsMax']}"
        )
    if (
        startup_metrics["firstStableClockMs"] is not None
        and startup_metrics["firstStableClockMs"] > thresholds["firstStableClockMsMax"]
    ):
        failures.append(
            f"firstStableClockMs {startup_metrics['firstStableClockMs']} > {thresholds['firstStableClockMsMax']}"
        )
    lcdc_stats = summary["display"]["lcdcFramesPerSec"]
    if lcdc_stats["p50"] is None or not (
        thresholds["lcdcFramesPerSecMin"] <= lcdc_stats["p50"] <= thresholds["lcdcFramesPerSecMax"]
    ):
        failures.append(f"lcdcFramesPerSec p50 out of range: {lcdc_stats['p50']}")
    frame_interval = summary["display"]["webSocketFrameIntervalMs"] or {}
    if frame_interval.get("p95") is None or frame_interval["p95"] > thresholds["webSocketFrameIntervalP95MsMax"]:
        failures.append(
            f"websocket frame interval p95 {frame_interval.get('p95')} > "
            f"{thresholds['webSocketFrameIntervalP95MsMax']}"
        )
    if frame_interval.get("max") is None or frame_interval["max"] > thresholds["webSocketFrameIntervalMaxMsMax"]:
        failures.append(
            f"websocket frame interval max {frame_interval.get('max')} > "
            f"{thresholds['webSocketFrameIntervalMaxMsMax']}"
        )
    frame_count = int(summary["display"]["webSocketFrameCount"] or 0)
    frame_late_count = int(summary["display"]["webSocketFrameLateCount"] or 0)
    if frame_count <= 0 or frame_late_count / max(1, frame_count) > thresholds["webSocketFrameLateRatioMax"]:
        failures.append(
            f"websocket late frame ratio {frame_late_count}/{frame_count} > "
            f"{thresholds['webSocketFrameLateRatioMax']}"
        )
    duplicate_frame_count = int(summary["display"]["webSocketDuplicateFrameCount"] or 0)
    if duplicate_frame_count > thresholds["webSocketDuplicateFrameCountMax"]:
        failures.append(
            f"websocket duplicate frame count {duplicate_frame_count} > "
            f"{thresholds['webSocketDuplicateFrameCountMax']}"
        )
    raw_write_p95 = summary["display"]["rawFrameWriteUs"]["p95"]
    if raw_write_p95 is None or raw_write_p95 > thresholds["rawFrameWriteUsMax"]:
        failures.append(f"rawFrameWriteUs p95 {raw_write_p95} > {thresholds['rawFrameWriteUsMax']}")
    server_max = summary["input"]["serverToMatrixUs"]["max"]
    if server_max is None or server_max > thresholds["serverToMatrixUsMax"]:
        failures.append(f"serverToMatrixUs max {server_max} > {thresholds['serverToMatrixUsMax']}")
    browser_max = summary["input"]["browserToMatrixUs"]["max"]
    if browser_max is None or browser_max > thresholds["browserToMatrixUsMax"]:
        failures.append(f"browserToMatrixUs max {browser_max} > {thresholds['browserToMatrixUsMax']}")
    bus_access_p50 = summary["cpu"]["busAccessesPerSec"]["p50"]
    if bus_access_p50 is None or bus_access_p50 < thresholds["busAccessesPerSecMin"]:
        failures.append(f"busAccessesPerSec p50 {bus_access_p50} < {thresholds['busAccessesPerSecMin']}")
    sample_min = summary["keyHardware"]["sampleReadDelta"]["min"]
    if sample_min is None or sample_min < thresholds["keySampleReadDeltaMin"]:
        failures.append(f"key sampleReadDelta min {sample_min} < {thresholds['keySampleReadDeltaMin']}")
    hold_rhythm = summary["keyHardware"]["holdRhythm"]
    if hold_rhythm["scenarioCount"] <= 0:
        failures.append("hardware hold rhythm scenario missing")
    hold_lcd = hold_rhythm["holdLcdFps"]
    if hold_lcd["min"] is None or hold_lcd["min"] < thresholds["holdLcdFpsMin"] or hold_lcd["max"] > thresholds["holdLcdFpsMax"]:
        failures.append(f"hardware hold LCD fps out of range: {hold_lcd}")
    hold_scan = hold_rhythm["scanWriteDeltaDuringHold"]["min"]
    if hold_scan is None or hold_scan < thresholds["holdScanWriteDeltaMin"]:
        failures.append(f"hardware hold scan write delta {hold_scan} < {thresholds['holdScanWriteDeltaMin']}")
    hold_sample = hold_rhythm["sampleReadDeltaDuringHold"]["min"]
    if hold_sample is None or hold_sample < thresholds["holdSampleReadDeltaMin"]:
        failures.append(f"hardware hold sample read delta {hold_sample} < {thresholds['holdSampleReadDeltaMin']}")
    hold_press_edge = hold_rhythm["pressEdgeDeltaDuringHold"]["max"]
    if hold_press_edge is None or hold_press_edge > thresholds["holdEdgeDeltaMax"]:
        failures.append(f"hardware hold press edge delta {hold_press_edge} > {thresholds['holdEdgeDeltaMax']}")
    hold_release_edge = hold_rhythm["releaseEdgeDeltaDuringHold"]["max"]
    if hold_release_edge is None or hold_release_edge > thresholds["holdEdgeDeltaMax"]:
        failures.append(f"hardware hold release edge delta {hold_release_edge} > {thresholds['holdEdgeDeltaMax']}")
    if summary["display"]["bmpWriteCount"] != 0:
        failures.append(f"interactive bmpWriteCount expected 0, got {summary['display']['bmpWriteCount']}")

    summary["ok"] = not failures
    summary["failures"] = failures
    if failures:
        raise CheckFailure("performance summary failed: " + "; ".join(failures))
    return summary


def run_regression(base_url, visual_assert=True, reset_first=False, startup_timeout_s=60.0,
                   visual_baseline_path=None, update_visual_baseline=False,
                   sustained_seconds=4.0):
    regression_progress("enable live status")
    set_live_status_enabled(base_url, True)
    regression_progress("startup/reset survival" if reset_first else "reuse current startup")
    startup = (
        reset_preview_with_frame_websocket_survival(base_url, startup_timeout_s=startup_timeout_s)
        if reset_first else None
    )
    scenarios = []
    key_id = int(time.time() * 1000000)
    regression_progress("baseline transport and realtime checks")
    baseline = check_baseline(base_url)
    regression_progress("standalone App transport check")
    standalone_preview = check_standalone_preview(base_url)
    scenarios.append(("baseline", baseline))
    idle_byte_diff = int(baseline.get("idleVisual", {}).get("diff", {}).get("byteDiff") or 0)
    visual_threshold = max(512, idle_byte_diff + 256)
    input_specs = [
        {
            "name": "single_key_enter_matrix",
            "scene": "menu_transition",
            "body": "5:4",
            "hold_s": 0.6,
            "after_release_s": 1.0,
            "visual_required": False,
        },
        {
            "name": "long_hold_right",
            "scene": "long_direction_hold",
            "body": "7:7",
            "hold_s": 0.8,
            "visual_required": False,
        },
        {
            "name": "combo_shift_right",
            "scene": "combo_key",
            "body": "key6:4 7:7",
            "hold_s": 0.25,
            "visual_required": False,
        },
        {
            "name": "text_keys_a_s",
            "scene": "text_input_key",
            "body": "2:2",
            "hold_s": 0.12,
            "visual_required": False,
        },
        {
            "name": "text_keys_s",
            "scene": "text_input_key",
            "body": "3:2",
            "hold_s": 0.12,
            "visual_required": False,
        },
        {
            "name": "explicit_key_token_enter",
            "scene": "timestamped_input_event",
            "body": f"key:{key_id}:5:4:240",
            "hold_s": 0.24,
            "visual_required": False,
        },
    ]
    input_scenarios = []
    for spec in input_specs:
        name = spec["name"]
        regression_progress(f"input scenario: {name}")
        input_scenarios.append((
            name,
            check_input_scenario(
                base_url,
                name,
                spec["body"],
                hold_s=spec.get("hold_s", 0.15),
                release=spec.get("release", True),
                check_matrix=spec.get("check_matrix", True),
                after_release_s=spec.get("after_release_s", 0.45),
                scene=spec["scene"],
                visual_required=spec.get("visual_required", False),
                min_visual_byte_diff=visual_threshold,
            ),
        ))
    regression_progress("input scenario: hardware_hold_right_rhythm")
    input_scenarios.append((
        "hardware_hold_right_rhythm",
        check_hardware_hold_rhythm(
            base_url,
            name="hardware_hold_right_rhythm",
            body="7:7",
            hold_s=1.0,
            sample_count=4,
            scene="hardware_hold_rhythm",
        ),
    ))
    regression_progress("input scenario: realistic_operation_flow")
    realistic_operation_flow = check_realistic_operation_flow(base_url)
    input_scenarios.append(("realistic_operation_flow", realistic_operation_flow))
    regression_progress("input scenario: dictionary_search_responsiveness")
    dictionary_search_responsiveness = check_dictionary_search_responsiveness(base_url)
    input_scenarios.append(("dictionary_search_responsiveness", dictionary_search_responsiveness))
    scenarios.extend(input_scenarios)
    regression_progress("transport edge cases")
    http_release_path = check_http_release_path(base_url)
    repeated_hold_resend = check_repeated_hold_resend_idempotency(base_url)
    input_ws_release_on_close = check_input_ws_release_on_close(base_url)
    short_key_tap_min_hold = check_short_key_tap_min_hold(base_url)
    rapid_key_burst = check_rapid_key_burst(base_url)
    visual_states = collect_visual_states(startup, scenarios)
    visual_baseline = None
    visual_baseline_result = {"enabled": False, "checked": 0}
    if visual_baseline_path:
        if update_visual_baseline:
            write_visual_baseline(visual_baseline_path, visual_states)
            visual_baseline_result = {"enabled": True, "updated": True, "checked": len(visual_states)}
        else:
            visual_baseline = load_visual_baseline(visual_baseline_path)
            if visual_baseline is not None:
                visual_baseline_result = assert_visual_baseline(
                    visual_states,
                    visual_baseline,
                    strict_crc=False,
                )
    visual_max = max(int(result.get("visual", {}).get("maxByteDiff") or 0) for _, result in input_scenarios)
    visual_required_scene_count = sum(
        1 for _, result in input_scenarios
        if result.get("expectation", {}).get("visualRequired")
    )
    visual_assert_required = bool(visual_assert and (reset_first or visual_required_scene_count > 0))
    visual_assert_skipped_reason = None
    if visual_assert and not visual_assert_required:
        visual_assert_skipped_reason = "not reset-controlled and no scenario requires visible frame changes"
    if visual_assert_required and visual_max <= visual_threshold:
        raise CheckFailure(
            f"input scenarios did not produce visible frame change above threshold {visual_threshold}, got {visual_max}"
        )
    sustained_ready = None
    if float(sustained_seconds) > 0:
        regression_progress("reset to active menu for sustained frame/input load")
        sustained_ready = reset_preview(base_url, startup_timeout_s=startup_timeout_s)
    regression_progress("sustained frame/input load")
    sustained_stability = check_sustained_interactive_stability(
        base_url,
        duration_s=sustained_seconds,
    )
    final_status_samples, final_status, final_status_windows = collect_realtime_status_window(
        base_url,
        attempts=4,
        count=5,
        delay=0.2,
        retry_delay=0.25,
    )
    final_server = read_json(base_url, "/metrics")
    scene_coverage = summarize_scene_coverage(startup, baseline, input_scenarios, visual_threshold)
    performance_summary = summarize_performance(startup, baseline, input_scenarios, final_status, visual_threshold)
    return {
        "ok": True,
        "baseUrl": base_url,
        "timestampUs": now_us(),
        "startup": startup,
        "sustainedReady": sustained_ready,
        "visualAssert": {
            "enabled": visual_assert,
            "required": visual_assert_required,
            "resetControlled": bool(reset_first),
            "requiredSceneCount": visual_required_scene_count,
            "skippedReason": visual_assert_skipped_reason,
            "idleByteDiff": idle_byte_diff,
            "threshold": visual_threshold,
            "maxInputByteDiff": visual_max,
        },
        "sceneCoverage": scene_coverage,
        "performanceSummary": performance_summary,
        "visualBaseline": {
            **visual_baseline_result,
            "path": str(visual_baseline_path) if visual_baseline_path else None,
            "states": visual_states,
        },
        "layoutContract": baseline.get("layoutContract"),
        "standalonePreview": standalone_preview,
        "realisticOperationFlow": realistic_operation_flow,
        "dictionarySearchResponsiveness": dictionary_search_responsiveness,
        "httpReleasePath": http_release_path,
        "repeatedHoldResend": repeated_hold_resend,
        "inputWsReleaseOnClose": input_ws_release_on_close,
        "shortKeyTapMinHold": short_key_tap_min_hold,
        "rapidKeyBurst": rapid_key_burst,
        "sustainedStability": sustained_stability,
        "finalStatusWindows": final_status_windows,
        "finalStatusSampleCount": len(final_status_samples),
        "scenarios": [{"name": name, "result": result} for name, result in scenarios],
        "final": {
            "server": final_server,
            "status": final_status,
        },
    }


def main():
    parser = argparse.ArgumentParser(description="Run Dream9288T interactive preview regression checks.")
    parser.add_argument("--base-url", default=DEFAULT_BASE_URL)
    parser.add_argument("--report", default=str(DEFAULT_REPORT))
    parser.add_argument("--no-write-report", action="store_true")
    parser.add_argument("--no-visual-assert", action="store_true")
    parser.add_argument("--reset-first", action="store_true")
    parser.add_argument("--startup-timeout", type=float, default=60.0)
    parser.add_argument("--visual-baseline", default=str(DEFAULT_VISUAL_BASELINE))
    parser.add_argument("--no-visual-baseline", action="store_true")
    parser.add_argument("--update-visual-baseline", action="store_true")
    parser.add_argument(
        "--sustained-seconds",
        type=float,
        default=4.0,
        help="continuous frame/input stability sample length; use 0 to disable",
    )
    parser.add_argument(
        "--endurance-seconds",
        type=float,
        default=None,
        help="alias for --sustained-seconds when running longer operator-style stability checks",
    )
    args = parser.parse_args()
    visual_baseline_path = None if args.no_visual_baseline else args.visual_baseline
    sustained_seconds = args.sustained_seconds if args.endurance_seconds is None else args.endurance_seconds

    try:
        report = run_regression(
            args.base_url,
            visual_assert=not args.no_visual_assert,
            reset_first=args.reset_first,
            startup_timeout_s=args.startup_timeout,
            visual_baseline_path=visual_baseline_path,
            update_visual_baseline=args.update_visual_baseline,
            sustained_seconds=sustained_seconds,
        )
    except (CheckFailure, OSError, urllib.error.URLError, TimeoutError) as exc:
        report = {
            "ok": False,
            "baseUrl": args.base_url,
            "timestampUs": now_us(),
            "error": str(exc),
        }
        print(json.dumps(report, ensure_ascii=False, indent=2), file=sys.stderr)
        if not args.no_write_report:
            path = Path(args.report)
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        return 1

    text = json.dumps(report, ensure_ascii=False, indent=2)
    print(text)
    if not args.no_write_report:
        path = Path(args.report)
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
