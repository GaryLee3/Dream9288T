#!/usr/bin/env python3
"""End-to-end regression for the 9288T Longman `S` pronunciation path.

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
DEFAULT_WAV = Path(__file__).resolve().parent / "stage" / "pronunciation_regression_S.wav"


class CheckFailure(RuntimeError):
    pass


def url(base_url, path):
    return urllib.parse.urljoin(base_url.rstrip("/") + "/", path.lstrip("/"))


def read_bytes(base_url, path, timeout=5.0):
    request = urllib.request.Request(url(base_url, path), headers={"Cache-Control": "no-store"})
    with urllib.request.urlopen(request, timeout=timeout) as response:
        return response.read()


def read_json(base_url, path="/metrics"):
    return json.loads(read_bytes(base_url, path).decode("utf-8"))


def post(base_url, path, body=b"", timeout=10.0):
    request = urllib.request.Request(url(base_url, path), data=body, method="POST")
    with urllib.request.urlopen(request, timeout=timeout) as response:
        return json.loads(response.read().decode("utf-8"))


def press_key(base_url, matrix, hold=0.22, settle=0.5):
    result = post(base_url, "/input", matrix.encode("ascii"), timeout=5.0)
    if not result.get("ok") or not result.get("stdin"):
        raise CheckFailure(f"key {matrix} was not delivered: {result}")
    time.sleep(hold)
    release = post(base_url, "/input", b"", timeout=5.0)
    if not release.get("ok") or not release.get("stdin"):
        raise CheckFailure(f"key {matrix} release was not delivered: {release}")
    time.sleep(settle)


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
        if (
            metrics.get("mode") == "interactive"
            and metrics.get("pid")
            and int(raw.get("bytes") or 0) == 240 * 160 * 3
            and int(raw.get("count") or 0) >= 120
            and clear.get("cleared") is True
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
    last_data = started
    wav_generation = None
    chunks = []
    while time.monotonic() - started < timeout:
        try:
            opcode, payload = read_websocket_frame(sock)
        except socket.timeout:
            if chunks and time.monotonic() - last_data >= 4.0:
                break
            continue
        if opcode == 8:
            break
        if opcode != 2:
            continue
        generation, kind, data = parse_audio_message(payload)
        if kind != 2:
            continue
        if wav_generation is None or generation != wav_generation:
            wav_generation = generation
            chunks = []
        chunks.append(data)
        last_data = time.monotonic()
    return wav_generation, chunks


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


def run(base_url, wav_path):
    reset = post(base_url, "/reset")
    if not reset.get("ok"):
        raise CheckFailure(f"preview reset failed: {reset}")
    ready = wait_for_preview(base_url)

    before_frame = hashlib.sha256(read_bytes(base_url, "/frame.rgb")).hexdigest()
    press_key(base_url, "2:7", hold=0.24, settle=5.0)  # Longman
    press_key(base_url, "3:2", hold=0.18, settle=0.8)  # S
    query = read_json(base_url).get("audio", {}).get("query", {})
    if query.get("buffer") != "S":
        raise CheckFailure(f"preview query tracker did not receive S: {query}")
    press_key(base_url, "5:4", hold=0.24, settle=7.0)  # Search/open result
    definition_frame = hashlib.sha256(read_bytes(base_url, "/frame.rgb")).hexdigest()
    if definition_frame == before_frame:
        raise CheckFailure("Longman query did not change the LCD frame")

    with connect_audio_websocket(base_url) as sock:
        generation, chunks = collect_wav_stream(base_url, sock)
    if generation is None or not chunks:
        metrics = read_json(base_url)
        raise CheckFailure(
            "no WAV reached the browser audio websocket; "
            f"audio={metrics.get('audio', {})}"
        )
    raw = b"".join(chunks)
    wav, samples, wav_info = parse_pcm_wav(raw)
    signal = validate_signal(samples)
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
    if playback.get("lastRequestQuery") != "S":
        raise CheckFailure(f"speech request is not associated with S: {playback}")

    return {
        "ok": True,
        "scenario": "Longman -> S -> Enter -> Speech",
        "pid": metrics.get("pid"),
        "emulator": metrics.get("emulator"),
        "nand": metrics.get("nand"),
        "readyFrameCount": ready.get("frame", {}).get("raw", {}).get("count"),
        "query": audio.get("query"),
        "audioGeneration": generation,
        "audioChunks": len(chunks),
        "audioBytes": len(raw),
        "audioSha256": hashlib.sha256(raw).hexdigest(),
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
    args = parser.parse_args()
    try:
        report = run(args.base_url, args.wav)
    except Exception as exc:
        report = {"ok": False, "error": str(exc), "type": type(exc).__name__}
    args.report.parent.mkdir(parents=True, exist_ok=True)
    args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report, ensure_ascii=False, indent=2))
    return 0 if report.get("ok") else 1


if __name__ == "__main__":
    raise SystemExit(main())
