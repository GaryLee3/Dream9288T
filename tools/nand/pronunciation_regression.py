#!/usr/bin/env python3
"""End-to-end regression for a complete long-word pronunciation path.

Run the interactive preview server with browser VS1003 audio enabled, then run:

    python tools/nand/pronunciation_regression.py

The check drives the real firmware UI, captures the browser C3AU stream, validates
the WAV payload, and rejects the old rail-to-rail periodic placeholder tone.
"""

import argparse
import base64
import hashlib
import json
import math
import os
import re
import socket
import struct
import time
import urllib.parse
import urllib.request
from pathlib import Path


DEFAULT_BASE_URL = "http://127.0.0.1:8766"
DEFAULT_REPORT = Path(__file__).resolve().parent / "stage" / "pronunciation_regression_report.json"
DEFAULT_WORD = "international"
DEFAULT_WAV = Path(__file__).resolve().parent / "stage" / "pronunciation_regression_international.wav"

LETTER_MATRIX = {
    "Q": "1:1", "W": "2:1", "E": "3:1", "R": "4:1", "T": "5:1", "Y": "6:1", "U": "7:1",
    "I": "4:6", "O": "5:6", "P": "6:6",
    "A": "2:2", "S": "3:2", "D": "4:2", "F": "5:2", "G": "6:2", "H": "7:2",
    "J": "0:5", "K": "1:5", "L": "2:5",
    "Z": "3:3", "X": "4:3", "C": "5:3", "V": "6:3", "B": "7:3",
    "N": "4:5", "M": "5:5",
}


class CheckFailure(RuntimeError):
    pass


# The preview may keep the emulator alive between regression invocations.
# Start from a process-unique monotonic id so a fresh test cannot reuse the
# last scan-confirmed pulse id and have a legitimate key edge discarded.
key_sequence = time.time_ns() // 1000


def url(base_url, path):
    return urllib.parse.urljoin(base_url.rstrip("/") + "/", path.lstrip("/"))


def read_bytes(base_url, path, timeout=5.0):
    request = urllib.request.Request(url(base_url, path), headers={"Cache-Control": "no-store"})
    with urllib.request.urlopen(request, timeout=timeout) as response:
        return response.read()


def read_json(base_url, path="/metrics"):
    return json.loads(read_bytes(base_url, path).decode("utf-8"))


def post(base_url, path, body=b"", timeout=10.0):
    request = urllib.request.Request(
        url(base_url, path),
        data=body,
        method="POST",
        headers={"Content-Type": "application/x-www-form-urlencoded;charset=UTF-8"},
    )
    with urllib.request.urlopen(request, timeout=timeout) as response:
        return json.loads(response.read().decode("utf-8"))


def press_key(base_url, matrix, hold=0.22, settle=0.5):
    global key_sequence
    if not re.fullmatch(r"[0-7]:[0-7]", str(matrix or "")):
        raise CheckFailure(f"invalid key matrix {matrix!r}")
    # Use the browser's scan-confirmed pulse path.  The emulator retains this
    # edge until the requested row has actually been sampled, so a key used to
    # wake a HALTed dictionary task is not silently lost before its next scan.
    row, column = str(matrix).split(":", 1)
    key_sequence += 1
    hold_ms = max(35, min(4000, int(max(hold, 0.035) * 1000)))
    token = f"key:{key_sequence}:{row}:{column}:{hold_ms}"
    result = post(base_url, "/input", token.encode("ascii"), timeout=5.0)
    if not result.get("ok") or not result.get("stdin"):
        raise CheckFailure(f"key {matrix} press was not delivered: {result}")
    time.sleep(max(0.08, hold))
    release = post(base_url, "/input", b"", timeout=5.0)
    if not release.get("ok") or not release.get("stdin"):
        raise CheckFailure(f"key {matrix} release was not delivered: {release}")
    time.sleep(settle)


def rgb_frame(base_url):
    frame = read_bytes(base_url, "/frame.rgb")
    if len(frame) != 240 * 160 * 3:
        raise CheckFailure(f"unexpected LCD RGB size: {len(frame)}")
    return frame


def looks_like_dictionary_index_list(frame):
    gray = 0
    total = 0
    for y in range(38, 46):
        for x in range(240):
            offset = (y * 240 + x) * 3
            lum = sum(frame[offset:offset + 3]) // 3
            total += 1
            gray += 80 <= lum <= 190
    return total > 0 and gray / total > 0.85


def meaningful_dictionary_frame_change(before, after):
    changed = 0
    top_x = []
    body_changed = 0
    for offset in range(0, min(len(before), len(after)), 3):
        if before[offset:offset + 3] != after[offset:offset + 3]:
            changed += 1
            pixel = offset // 3
            x = pixel % 240
            y = pixel // 240
            if 17 <= y <= 34 and x < 196:
                top_x.append(x)
            else:
                body_changed += 1
    # Cursor blinking changes only a two-pixel-wide vertical strip (~30 px).
    # A glyph can be as small as ~40 changed pixels when the indexed results
    # remain identical, but spans a wider horizontal range than that cursor.
    top_glyph_changed = len(top_x) >= 20 and max(top_x) - min(top_x) >= 4 if top_x else False
    return body_changed >= 50 or top_glyph_changed or changed >= 120


def dictionary_input_cursor_x(frame):
    columns = []
    for x in range(39, 194):
        black = 0
        for y in range(17, 34):
            offset = (y * 240 + x) * 3
            black += sum(frame[offset:offset + 3]) // 3 < 32
        if black >= 10:
            columns.append(x)
    # The caret is the rightmost two-column full-height stroke.  Some glyphs
    # also contain adjacent tall columns, so choosing the first pair can pin
    # the detector to an old letter and cause the test itself to type retries.
    for index in range(len(columns) - 1, 0, -1):
        if columns[index] == columns[index - 1] + 1:
            return columns[index - 1]
    return None


def wait_for_dictionary_input_cursor(base_url, timeout=8.0):
    return wait_until(
        "visible Longman input cursor",
        lambda: dictionary_input_cursor_x(rgb_frame(base_url)),
        timeout=timeout,
        delay=0.04,
    )


def wait_for_cursor_off_frame(base_url, timeout=4.0):
    def cursor_off():
        frame = rgb_frame(base_url)
        return frame if dictionary_input_cursor_x(frame) is None else None

    return wait_until("Longman cursor-off frame", cursor_off, timeout=timeout, delay=0.04)


def dictionary_input_text_delta(before, after):
    changed_x = []
    # Exclude the bottom cursor underline (y=30..32); during its horizontal-only
    # blink phase it can look like a second newly typed glyph.
    for y in range(18, 30):
        for x in range(40, 194):
            offset = (y * 240 + x) * 3
            if before[offset:offset + 3] != after[offset:offset + 3]:
                changed_x.append(x)
    if not changed_x:
        return {"pixels": 0, "xSpan": 0, "xMin": None, "xMax": None}
    return {
        "pixels": len(changed_x),
        "xSpan": max(changed_x) - min(changed_x) + 1,
        "xMin": min(changed_x),
        "xMax": max(changed_x),
    }


def dictionary_glyph_ink(frame, character_index):
    x0 = 40 + character_index * 8
    if x0 + 8 > 194:
        return 0
    # Sample only the glyph interior.  The insertion caret draws horizontal
    # strokes at y=18/30 and vertical edges during its on phase; the cursor-off
    # frame plus this interior band excludes both without hiding small glyphs.
    return sum(
        sum(frame[(y * 240 + x) * 3:(y * 240 + x) * 3 + 3]) // 3 < 100
        for y in range(19, 29)
        for x in range(x0, x0 + 8)
    )


def wait_for_new_dictionary_glyph(base_url, character_index, timeout=6.0):
    deadline = time.monotonic() + timeout
    last = {"glyphInk": 0, "nextGlyphInk": 0}
    while time.monotonic() < deadline:
        frame = rgb_frame(base_url)
        if dictionary_input_cursor_x(frame) is not None:
            time.sleep(0.04)
            continue
        last = {
            "glyphInk": dictionary_glyph_ink(frame, character_index),
            "nextGlyphInk": dictionary_glyph_ink(frame, character_index + 1),
        }
        if last["glyphInk"] >= 6 or last["nextGlyphInk"] >= 6:
            return last
        time.sleep(0.06)
    return last


def wait_until(description, predicate, timeout=45.0, delay=0.2):
    deadline = time.monotonic() + timeout
    last = None
    while time.monotonic() < deadline:
        try:
            last = predicate()
            if last:
                return last
        except Exception as exc:  # Keep the last transient startup failure for the report.
            last = str(exc)
        time.sleep(delay)
    raise CheckFailure(f"timed out waiting for {description}: {last!r}")


def wait_for_preview(base_url):
    def ready():
        metrics = read_json(base_url)
        raw = metrics.get("frame", {}).get("raw", {})
        clear = metrics.get("bootPromptAutoClear", {})
        raw_bytes = int(raw.get("bytes") or 0)
        raw_format = str(raw.get("format") or "")
        frame_ready = (
            (raw_format == "gray2" and raw_bytes == 240 * 160 // 4)
            or raw_bytes == 240 * 160 * 3
        )
        if (
            metrics.get("mode") == "interactive"
            and metrics.get("pid")
            and frame_ready
            and int(raw.get("count") or 0) >= 120
            and (clear.get("enabled") is False or clear.get("cleared") is True)
        ):
            return metrics
        return None

    metrics = wait_until("interactive preview readiness", ready, timeout=60.0)
    # The main menu is painted shortly after the one-time boot prompt closes.
    time.sleep(4.0)
    return metrics


def socket_exact(sock, size):
    chunks = []
    while size:
        chunk = sock.recv(size)
        if not chunk:
            raise CheckFailure("audio websocket closed unexpectedly")
        chunks.append(chunk)
        size -= len(chunk)
    return b"".join(chunks)


def socket_until(sock, marker, limit=65536):
    data = bytearray()
    while marker not in data:
        chunk = sock.recv(1024)
        if not chunk:
            break
        data.extend(chunk)
        if len(data) > limit:
            raise CheckFailure("audio websocket handshake response is too large")
    return bytes(data)


def read_websocket_frame(sock):
    header = socket_exact(sock, 2)
    opcode = header[0] & 0x0F
    masked = bool(header[1] & 0x80)
    length = header[1] & 0x7F
    if length == 126:
        length = struct.unpack("!H", socket_exact(sock, 2))[0]
    elif length == 127:
        length = struct.unpack("!Q", socket_exact(sock, 8))[0]
    mask = socket_exact(sock, 4) if masked else b""
    payload = socket_exact(sock, length)
    if masked:
        payload = bytes(value ^ mask[index % 4] for index, value in enumerate(payload))
    return opcode, payload


def connect_audio_websocket(base_url):
    parsed = urllib.parse.urlparse(base_url)
    if parsed.scheme != "http":
        raise CheckFailure(f"unsupported preview URL scheme: {parsed.scheme!r}")
    host = parsed.hostname or "127.0.0.1"
    port = parsed.port or 80
    path = (parsed.path.rstrip("/") + "/audio.ws?browserAudio=1") or "/audio.ws?browserAudio=1"
    key = base64.b64encode(os.urandom(16)).decode("ascii")
    request = (
        f"GET {path} HTTP/1.1\r\n"
        f"Host: {host}:{port}\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        f"Sec-WebSocket-Key: {key}\r\n"
        "Sec-WebSocket-Version: 13\r\n\r\n"
    ).encode("ascii")
    sock = socket.create_connection((host, port), timeout=5.0)
    try:
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        sock.sendall(request)
        response = socket_until(sock, b"\r\n\r\n")
        first_line = response.split(b"\r\n", 1)[0]
        if b" 101 " not in first_line:
            raise CheckFailure(f"audio websocket handshake failed: {first_line!r}")
        sock.settimeout(2.0)
        return sock
    except Exception:
        sock.close()
        raise


def parse_audio_message(payload):
    if len(payload) < 16:
        raise CheckFailure(f"short audio websocket message: {len(payload)} bytes")
    generation, kind, size = struct.unpack_from("<QII", payload)
    data = payload[16:]
    if size != len(data):
        raise CheckFailure(f"audio websocket size mismatch: header={size}, body={len(data)}")
    return generation, kind, data


def collect_wav_stream(base_url, sock, timeout=22.0):
    # Consume the server's one-byte stream-reset message sent on connection.
    opcode, payload = read_websocket_frame(sock)
    if opcode != 2:
        raise CheckFailure(f"expected binary audio reset frame, got opcode {opcode}")
    parse_audio_message(payload)

    press_key(base_url, "3:6", hold=0.24, settle=0.0)
    started = time.monotonic()
    wav_generation = None
    boundary_generation = None
    chunks = []
    chunk_times = []
    while time.monotonic() - started < timeout:
        try:
            opcode, payload = read_websocket_frame(sock)
        except socket.timeout:
            # A real dictionary lookup may pause between the first WAV sector
            # and later NAND sectors.  Only the generation boundary is an
            # authoritative end-of-stream marker; an arbitrary idle gap used
            # to truncate long words at exactly the first 2 KiB.
            continue
        if opcode == 8:
            break
        if opcode != 2:
            continue
        generation, kind, data = parse_audio_message(payload)
        if kind == 0 and chunks:
            boundary_generation = generation
            break
        if kind != 2:
            continue
        if wav_generation is None or generation != wav_generation:
            wav_generation = generation
            chunks = []
            chunk_times = []
        chunks.append(data)
        chunk_times.append(time.monotonic())
    return wav_generation, chunks, started, chunk_times, boundary_generation


def metric_value(status, name, default=None):
    match = re.search(rf"\b{re.escape(name)}\s*:\s*(true|false|-?\d+(?:\.\d+)?|\"[^\"]*\")", status)
    if not match:
        return default
    raw = match.group(1)
    if raw == "true":
        return True
    if raw == "false":
        return False
    if raw.startswith('"'):
        return raw[1:-1]
    return float(raw) if "." in raw else int(raw)


def parse_pcm_wav(raw):
    riff = raw.find(b"RIFF")
    if riff < 0 or len(raw) < riff + 44 or raw[riff + 8:riff + 12] != b"WAVE":
        raise CheckFailure("captured stream is not a RIFF/WAVE file")
    wav = bytearray(raw[riff:])
    fmt = wav.find(b"fmt ", 12)
    data_header = wav.find(b"data", 12)
    if fmt < 0 or data_header < 0 or fmt + 24 > len(wav) or data_header + 8 > len(wav):
        raise CheckFailure("captured WAV is missing fmt or data chunks")
    audio_format, channels, rate = struct.unpack_from("<HHI", wav, fmt + 8)
    bits = struct.unpack_from("<H", wav, fmt + 22)[0]
    if (audio_format, channels, rate, bits) != (1, 1, 8000, 16):
        raise CheckFailure(
            f"unexpected WAV format: format={audio_format} channels={channels} rate={rate} bits={bits}"
        )
    payload = bytes(wav[data_header + 8:])
    if len(payload) < 2048 or len(payload) % 2:
        raise CheckFailure(f"WAV PCM payload is too short or misaligned: {len(payload)} bytes")
    struct.pack_into("<I", wav, 4, len(wav) - 8)
    struct.pack_into("<I", wav, data_header + 4, len(payload))
    samples = struct.unpack("<" + "h" * (len(payload) // 2), payload)
    return bytes(wav), samples, {
        "audioFormat": audio_format,
        "channels": channels,
        "sampleRate": rate,
        "bitsPerSample": bits,
        "pcmBytes": len(payload),
        "samples": len(samples),
        "durationSeconds": len(samples) / rate,
    }


def looks_like_placeholder(samples):
    probe = samples[:2048]
    if len(probe) < 128:
        return False, None
    rail_ratio = sum(abs(value) >= 30000 for value in probe) / len(probe)
    if rail_ratio < 0.85:
        return False, None
    signs = [value >= 0 for value in probe]
    for period in range(8, min(512, len(signs) // 3) + 1):
        compared = len(signs) - period
        allowed = max(2, compared // 100)
        mismatches = sum(signs[index] != signs[index - period] for index in range(period, len(signs)))
        if mismatches <= allowed:
            return True, period
    return False, None


def validate_signal(samples):
    rms = math.sqrt(sum(value * value for value in samples) / len(samples))
    peak = max(abs(value) for value in samples)
    nonzero_ratio = sum(value != 0 for value in samples) / len(samples)
    rail_ratio = sum(abs(value) >= 30000 for value in samples) / len(samples)
    placeholder, period = looks_like_placeholder(samples)
    if rms < 100 or peak < 500 or nonzero_ratio < 0.10:
        raise CheckFailure(
            f"captured pronunciation is effectively silent: rms={rms:.2f} peak={peak} nonzero={nonzero_ratio:.3f}"
        )
    if placeholder:
        raise CheckFailure(f"captured pronunciation matches the periodic rail placeholder (period={period})")
    return {
        "rms": round(rms, 3),
        "peak": peak,
        "nonzeroRatio": round(nonzero_ratio, 6),
        "railRatio": round(rail_ratio, 6),
        "uniqueSamples": len(set(samples)),
        "placeholder": False,
        "placeholderPeriod": None,
    }


def run(base_url, wav_path, word):
    word = word.strip().upper()
    if len(word) < 8 or any(letter not in LETTER_MATRIX for letter in word):
        raise CheckFailure("--word must contain at least eight English letters A-Z")
    reset = post(base_url, "/reset")
    if not reset.get("ok"):
        raise CheckFailure(f"preview reset failed: {reset}")
    live_status = post(base_url, "/api/live-status", b"enabled=1")
    if not live_status.get("ok"):
        raise CheckFailure(f"live status could not be enabled: {live_status}")
    ready = wait_for_preview(base_url)

    before_frame = hashlib.sha256(rgb_frame(base_url)).hexdigest()
    # A clean 9288T NAND legitimately resumes at the calendar/date screen.
    # Follow the physical user flow back to the main menu before selecting
    # Longman; the preview itself must never auto-dismiss or redirect startup.
    # Early boot can still be finishing the saved application task after the
    # first LCD frame appears, so retry the same real key sequence if needed.
    launched = False
    for launch_attempt in range(3):
        press_key(base_url, "0:7", hold=0.24, settle=4.0)  # Start / main menu
        press_key(base_url, "2:7", hold=0.24, settle=8.0)  # Longman
        if looks_like_dictionary_index_list(rgb_frame(base_url)):
            launched = True
            break
        # A persisted last-session state can reopen Longman's landing page.
        # It can need one key to wake the saved task and a second to enter the
        # selected dictionary, so retry Enter without bouncing back to Start.
        for enter_attempt in range(3):
            press_key(base_url, "5:4", hold=0.24, settle=4.0)
            if looks_like_dictionary_index_list(rgb_frame(base_url)):
                launched = True
                break
        if launched:
            break
    if not launched:
        raise CheckFailure("timed out waiting for Longman index list after physical launch retries")
    typed = ""
    input_trace = []
    for letter in word:
        # Incremental Longman lookup performs NAND reads after each character.
        # Wait for that firmware work to settle so the next matrix transition
        # cannot be consumed while the dictionary task is still busy.
        expected = typed + letter
        for attempt in range(3):
            wait_for_cursor_off_frame(base_url)
            # Match the browser's scan-confirmed short pulse.  Longer holds can
            # cross the firmware key-repeat window while the CPU runs ahead.
            press_key(base_url, LETTER_MATRIX[letter], hold=0.035, settle=0.20)
            observed = wait_for_new_dictionary_glyph(base_url, len(typed))
            glyph_ink = observed["glyphInk"]
            next_glyph_ink = observed["nextGlyphInk"]
            input_trace.append({
                "letter": letter,
                "attempt": attempt + 1,
                "glyphInk": glyph_ink,
                "nextGlyphInk": next_glyph_ink,
            })
            if next_glyph_ink >= 6:
                raise CheckFailure(
                    f"firmware repeated {letter} during one key pulse; trace={input_trace}"
                )
            if glyph_ink >= 6:
                break
        else:
            raise CheckFailure(
                f"firmware did not accept {letter} after three key transitions; trace={input_trace}"
            )
        typed = expected
    query = read_json(base_url).get("audio", {}).get("query", {})
    result_source_frame = rgb_frame(base_url)
    for attempt in range(3):
        press_key(base_url, "5:4", hold=0.24, settle=7.0)  # Search/open result
        definition_rgb = rgb_frame(base_url)
        if meaningful_dictionary_frame_change(result_source_frame, definition_rgb):
            break
    else:
        raise CheckFailure("firmware did not open the Longman definition after three Enter transitions")
    definition_frame = hashlib.sha256(definition_rgb).hexdigest()
    if definition_frame == before_frame:
        raise CheckFailure("Longman definition unexpectedly matches the pre-launch LCD frame")

    with connect_audio_websocket(base_url) as sock:
        generation, chunks, speech_started, chunk_times, boundary_generation = collect_wav_stream(base_url, sock)
    if generation is None or not chunks:
        metrics = read_json(base_url)
        raise CheckFailure(
            "no WAV reached the browser audio websocket; "
            f"audio={metrics.get('audio', {})}"
        )
    if boundary_generation is None or boundary_generation == generation:
        raise CheckFailure(
            f"WAV stream did not end with a new-generation boundary: "
            f"audioGeneration={generation} boundary={boundary_generation}"
        )
    raw = b"".join(chunks)
    wav, samples, wav_info = parse_pcm_wav(raw)
    if wav_info["durationSeconds"] < 0.8:
        raise CheckFailure(
            f"long-word pronunciation is unexpectedly short: {wav_info['durationSeconds']:.3f}s"
        )
    signal = validate_signal(samples)
    chunk_gaps = [
        (chunk_times[index] - chunk_times[index - 1]) * 1000.0
        for index in range(1, len(chunk_times))
    ]
    timing = {
        "firstChunkMs": round((chunk_times[0] - speech_started) * 1000.0, 3),
        "activeCaptureMs": round((chunk_times[-1] - chunk_times[0]) * 1000.0, 3),
        "averageChunkGapMs": round(sum(chunk_gaps) / len(chunk_gaps), 3) if chunk_gaps else 0.0,
        "maxChunkGapMs": round(max(chunk_gaps), 3) if chunk_gaps else 0.0,
        "gapsOver50Ms": sum(gap > 50.0 for gap in chunk_gaps),
        "gapsOver100Ms": sum(gap > 100.0 for gap in chunk_gaps),
        "chunks": [
            {
                "bytes": len(chunk),
                "atMs": round((chunk_times[index] - chunk_times[0]) * 1000.0, 3),
                "gapMs": round(chunk_gaps[index - 1], 3) if index else 0.0,
            }
            for index, chunk in enumerate(chunks)
        ],
    }
    wav_path.parent.mkdir(parents=True, exist_ok=True)
    wav_path.write_bytes(wav)

    metrics = read_json(base_url)
    audio = metrics.get("audio", {})
    playback = audio.get("hostPlayback", {})
    ws = audio.get("webSocket", {})
    status = read_bytes(base_url, "/stage/live_status.js").decode("utf-8", "replace")
    accepted = int(metric_value(status, "vs1003SdiAccepted", 0) or 0)
    dropped = int(metric_value(status, "vs1003SdiDropped", 0) or 0)
    sdi_writes = int(metric_value(status, "vs1003SdiWrites", 0) or 0)
    sci_writes = int(metric_value(status, "vs1003SciWrites", 0) or 0)
    dreq_reads = int(metric_value(status, "vs1003DreqReads", 0) or 0)
    if accepted < len(raw) or sdi_writes < len(raw):
        raise CheckFailure(f"VS1003 accepted/write counters are too small: accepted={accepted} writes={sdi_writes}")
    if dropped != 0:
        raise CheckFailure(f"VS1003 dropped {dropped} SDI bytes")
    if sci_writes == 0 or dreq_reads == 0:
        raise CheckFailure(f"VS1003 SCI/DREQ path was not exercised: sci={sci_writes} dreq={dreq_reads}")
    if int(ws.get("skipCount") or 0) != 0:
        raise CheckFailure(f"browser audio websocket skipped chunks: {ws}")
    if int(playback.get("placeholderSuppressCount") or 0) != 0:
        raise CheckFailure(f"server classified the stream as placeholder audio: {playback}")
    # Query tracking is only a web diagnostic and cannot know whether a key
    # used to wake the firmware was accepted.  LCD transitions above are the
    # authoritative input check; do not turn tracker retries into a false test
    # failure for legitimate doubled letters such as INTERNATIONAL's "N".

    return {
        "ok": True,
        "scenario": f"Longman -> {word} -> Enter -> Speech",
        "word": word,
        "pid": metrics.get("pid"),
        "emulator": metrics.get("emulator"),
        "nand": metrics.get("nand"),
        "readyFrameCount": ready.get("frame", {}).get("raw", {}).get("count"),
        "query": audio.get("query"),
        "inputTrace": input_trace,
        "audioGeneration": generation,
        "audioEndBoundaryGeneration": boundary_generation,
        "audioChunks": len(chunks),
        "audioBytes": len(raw),
        "audioSha256": hashlib.sha256(raw).hexdigest(),
        "timing": timing,
        "wav": {**wav_info, "path": str(wav_path.resolve())},
        "signal": signal,
        "vs1003": {
            "sdiAccepted": accepted,
            "sdiDropped": dropped,
            "sdiWrites": sdi_writes,
            "sciWrites": sci_writes,
            "dreqReads": dreq_reads,
            "webSocketSkippedChunks": int(ws.get("skipCount") or 0),
        },
        "definitionFrameSha256": definition_frame,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--base-url", default=DEFAULT_BASE_URL)
    parser.add_argument("--report", type=Path, default=DEFAULT_REPORT)
    parser.add_argument("--wav", type=Path, default=DEFAULT_WAV)
    parser.add_argument("--word", default=DEFAULT_WORD)
    args = parser.parse_args()
    try:
        report = run(args.base_url, args.wav, args.word)
    except Exception as exc:
        report = {"ok": False, "error": str(exc), "type": type(exc).__name__}
    args.report.parent.mkdir(parents=True, exist_ok=True)
    args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report, ensure_ascii=False, indent=2))
    return 0 if report.get("ok") else 1


if __name__ == "__main__":
    raise SystemExit(main())
