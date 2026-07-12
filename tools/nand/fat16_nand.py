#!/usr/bin/env python3
"""Read and modify the 9288T FAT16 volume inside a raw Samsung NAND dump.

The device stores logical 512-byte sectors behind a small FTL.  This tool
updates FAT16 data, allocates erased physical FTL blocks when a logical block
does not exist yet, writes the Samsung logical-block tags, and regenerates the
S1C33L05 ECC bytes for every changed page.

Stop the emulator before running a mutating command.  The preview's runtime
NAND is normally ``tools/nand/stage_runtime/preview_runtime_nand.bin``.
"""

from __future__ import annotations

import argparse
import datetime as dt
import math
import os
import re
import struct
import sys
from dataclasses import dataclass
from pathlib import Path


PAGE_DATA = 2048
PAGE_SPARE = 64
PAGE_SIZE = PAGE_DATA + PAGE_SPARE
SECTOR_SIZE = 512
SECTORS_PER_PAGE = 4
ROWS_PER_FTL_BLOCK = 64
SECTORS_PER_FTL_BLOCK = ROWS_PER_FTL_BLOCK * SECTORS_PER_PAGE
BLOCK_SIZE = ROWS_PER_FTL_BLOCK * PAGE_SIZE
DEFAULT_BOOT_OFFSET = 0x4000


class FatError(RuntimeError):
    pass


MP3_MAX_ID3_BYTES = 16 * 1024 * 1024
MP3_FRAME_SEARCH_BYTES = 256 * 1024


def _mp3_synchsafe_size(raw: bytes) -> int:
    if len(raw) != 4 or any(value & 0x80 for value in raw):
        raise FatError("MP3 has an invalid ID3 synchsafe size")
    return (raw[0] << 21) | (raw[1] << 14) | (raw[2] << 7) | raw[3]


def _mp3_frame_size(header: bytes) -> tuple[int, int, int] | None:
    if len(header) < 4 or header[0] != 0xFF or (header[1] & 0xE0) != 0xE0:
        return None
    version_bits = (header[1] >> 3) & 0x03
    layer_bits = (header[1] >> 1) & 0x03
    bitrate_index = (header[2] >> 4) & 0x0F
    sample_index = (header[2] >> 2) & 0x03
    if version_bits == 1 or layer_bits == 0 or bitrate_index in (0, 15) or sample_index == 3:
        return None

    version = 1 if version_bits == 3 else (2 if version_bits == 2 else 25)
    layer = 4 - layer_bits
    if version == 1:
        bitrate_tables = {
            1: (0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448),
            2: (0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384),
            3: (0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320),
        }
        sample_rates = (44100, 48000, 32000)
    else:
        bitrate_tables = {
            1: (0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256),
            2: (0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160),
            3: (0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160),
        }
        divisor = 2 if version == 2 else 4
        sample_rates = tuple(value // divisor for value in (44100, 48000, 32000))

    bitrate_kbps = bitrate_tables[layer][bitrate_index]
    sample_rate = sample_rates[sample_index]
    padding = (header[2] >> 1) & 1
    if layer == 1:
        frame_size = ((12 * bitrate_kbps * 1000) // sample_rate + padding) * 4
    else:
        coefficient = 144 if version == 1 or layer == 2 else 72
        frame_size = (coefficient * bitrate_kbps * 1000) // sample_rate + padding
    if frame_size < 4:
        return None
    return frame_size, bitrate_kbps, sample_rate


def inspect_mp3_payload(payload: bytes | bytearray) -> dict[str, int]:
    """Reject malformed MP3s before the vintage firmware is allowed to scan them."""
    data = bytes(payload)
    if len(data) < 8:
        raise FatError("MP3 is empty or too short")

    audio_start = 0
    id3_bytes = 0
    if data.startswith(b"ID3"):
        if len(data) < 10 or data[3] not in (2, 3, 4) or data[4] == 0xFF:
            raise FatError("MP3 has an unsupported or truncated ID3 header")
        id3_bytes = _mp3_synchsafe_size(data[6:10])
        if id3_bytes > MP3_MAX_ID3_BYTES:
            raise FatError(f"MP3 ID3 tag is too large for the 9288T firmware ({id3_bytes} bytes)")
        footer_bytes = 10 if data[3] == 4 and (data[5] & 0x10) else 0
        audio_start = 10 + id3_bytes + footer_bytes
        if audio_start > len(data):
            raise FatError("MP3 ID3 tag extends beyond the uploaded file")

    search_end = min(len(data) - 3, audio_start + MP3_FRAME_SEARCH_BYTES)
    first_frame = -1
    first_info = None
    for position in range(audio_start, search_end):
        info = _mp3_frame_size(data[position:position + 4])
        if info is None:
            continue
        frame_size, _, _ = info
        next_position = position + frame_size
        if next_position > len(data):
            continue
        next_info = _mp3_frame_size(data[next_position:next_position + 4])
        # Require two consecutive frames.  This avoids treating random data or
        # artwork bytes containing 0xFFE as audio and feeding it to the OS.
        if next_info is not None and next_position + next_info[0] <= len(data):
            first_frame = position
            first_info = info
            break
    if first_frame < 0 or first_info is None:
        raise FatError("file does not contain two complete consecutive MP3 frames")

    return {
        "bytes": len(data),
        "id3Bytes": id3_bytes,
        "firstFrameOffset": first_frame,
        "firstFrameBytes": first_info[0],
        "bitrateKbps": first_info[1],
        "sampleRateHz": first_info[2],
    }


def even_parity(value: int) -> bool:
    return (value.bit_count() & 1) == 0


def tagged_logical_block(logical_block: int) -> int:
    if not 0 <= logical_block <= 0x7FFF:
        raise FatError(f"logical FTL block is out of range: {logical_block}")
    value = logical_block << 1
    return value if even_parity(value) else value | 1


def compute_ecc_area(data: bytearray, offset: int) -> bytes:
    cp = 0x3F
    lp = 0xFFFF
    count = 0
    for index in range(256):
        value = data[offset + index]
        bits = [(value >> bit) & 1 for bit in range(8)]
        cp_delta = (
            ((bits[0] ^ bits[2] ^ bits[4] ^ bits[6]) << 0)
            | ((bits[1] ^ bits[3] ^ bits[5] ^ bits[7]) << 1)
            | ((bits[0] ^ bits[1] ^ bits[4] ^ bits[5]) << 2)
            | ((bits[2] ^ bits[3] ^ bits[6] ^ bits[7]) << 3)
            | ((bits[0] ^ bits[1] ^ bits[2] ^ bits[3]) << 4)
            | ((bits[4] ^ bits[5] ^ bits[6] ^ bits[7]) << 5)
        )
        cp = (cp ^ cp_delta) & 0x3F
        if sum(bits) & 1:
            for bit_index in range(8):
                lp ^= 1 << (bit_index * 2 + ((count >> bit_index) & 1))
            lp &= 0xFFFF
        count += 1
    return bytes([0x03 | ((cp & 0x3F) << 2), lp & 0xFF, (lp >> 8) & 0xFF])


def patch_page_ecc(raw: bytearray, page: int) -> None:
    page_base = page * PAGE_SIZE
    spare_base = page_base + PAGE_DATA
    for sector in range(SECTORS_PER_PAGE):
        sector_base = page_base + sector * SECTOR_SIZE
        area0 = compute_ecc_area(raw, sector_base)
        area1 = compute_ecc_area(raw, sector_base + 256)
        spare = spare_base + sector * (PAGE_SPARE // SECTORS_PER_PAGE)
        raw[spare + 8 : spare + 11] = bytes([area1[1], area1[2], area1[0]])
        raw[spare + 13 : spare + 16] = bytes([area0[1], area0[2], area0[0]])


class SamsungFtlNand:
    def __init__(self, path: Path):
        self.path = path
        self.raw = bytearray(path.read_bytes())
        if len(self.raw) < BLOCK_SIZE or len(self.raw) % PAGE_SIZE:
            raise FatError(f"unsupported NAND size {len(self.raw)}; expected 2112-byte pages")
        self.total_blocks = len(self.raw) // BLOCK_SIZE
        self.block_map = self._build_block_map()
        self.used_physical_blocks = set(self.block_map.values())
        self.dirty_pages: set[int] = set()
        self.allocated_blocks: list[tuple[int, int]] = []

    def _build_block_map(self) -> dict[int, int]:
        block_map: dict[int, int] = {}
        for physical_block in range(1, self.total_blocks):
            spare_offset = physical_block * BLOCK_SIZE + PAGE_DATA
            status = self.raw[spare_offset + 6] | (self.raw[spare_offset + 7] << 8)
            if status == 0xFFFF or not even_parity(status):
                continue
            logical_block = status >> 1
            if logical_block >= self.total_blocks:
                continue
            current_valid = True
            if logical_block in block_map:
                for sector in range(SECTORS_PER_FTL_BLOCK):
                    row = physical_block * ROWS_PER_FTL_BLOCK + sector // SECTORS_PER_PAGE
                    spare_column = (sector % SECTORS_PER_PAGE) * (PAGE_SPARE // SECTORS_PER_PAGE)
                    flag = self.raw[row * PAGE_SIZE + PAGE_DATA + spare_column + 1]
                    if flag not in (0xFF, 0x00):
                        current_valid = False
                        break
            if current_valid:
                block_map[logical_block] = physical_block
        return block_map

    def _physical_block_is_erased(self, physical_block: int) -> bool:
        start = physical_block * BLOCK_SIZE
        end = start + BLOCK_SIZE
        return all(value == 0xFF for value in self.raw[start:end])

    def _allocate_physical_block(self, logical_block: int) -> int:
        existing = self.block_map.get(logical_block)
        if existing is not None:
            return existing
        for physical_block in range(self.total_blocks - 1, 0, -1):
            if physical_block in self.used_physical_blocks:
                continue
            if not self._physical_block_is_erased(physical_block):
                continue
            status = tagged_logical_block(logical_block)
            status_bytes = struct.pack("<H", status)
            first_page = physical_block * ROWS_PER_FTL_BLOCK
            for page in range(first_page, first_page + ROWS_PER_FTL_BLOCK):
                spare_base = page * PAGE_SIZE + PAGE_DATA
                for sector in range(SECTORS_PER_PAGE):
                    spare = spare_base + sector * (PAGE_SPARE // SECTORS_PER_PAGE)
                    self.raw[spare + 0] = 0xFF
                    self.raw[spare + 1] = 0x00
                    self.raw[spare + 2 : spare + 6] = b"\xFF" * 4
                    self.raw[spare + 6 : spare + 8] = status_bytes
                    self.raw[spare + 11 : spare + 13] = status_bytes
                self.dirty_pages.add(page)
            self.block_map[logical_block] = physical_block
            self.used_physical_blocks.add(physical_block)
            self.allocated_blocks.append((logical_block, physical_block))
            return physical_block
        raise FatError(f"no erased physical NAND block is available for logical block {logical_block}")

    def _physical_offset(self, logical_offset: int, allocate: bool = False) -> int | None:
        if logical_offset < 0:
            raise FatError("negative logical NAND offset")
        logical_sector = logical_offset // SECTOR_SIZE
        logical_block = logical_sector // SECTORS_PER_FTL_BLOCK
        sector_in_block = logical_sector % SECTORS_PER_FTL_BLOCK
        physical_block = self.block_map.get(logical_block)
        if physical_block is None:
            if not allocate:
                return None
            physical_block = self._allocate_physical_block(logical_block)
        physical_sector = physical_block * SECTORS_PER_FTL_BLOCK + sector_in_block
        page = physical_sector // SECTORS_PER_PAGE
        sector_in_page = physical_sector % SECTORS_PER_PAGE
        return page * PAGE_SIZE + sector_in_page * SECTOR_SIZE + logical_offset % SECTOR_SIZE

    def read(self, logical_offset: int, size: int) -> bytes:
        out = bytearray()
        remaining = size
        while remaining:
            chunk = min(remaining, SECTOR_SIZE - logical_offset % SECTOR_SIZE)
            physical = self._physical_offset(logical_offset)
            if physical is None:
                out.extend(b"\xFF" * chunk)
            else:
                out.extend(self.raw[physical : physical + chunk])
            logical_offset += chunk
            remaining -= chunk
        return bytes(out)

    def write(self, logical_offset: int, data: bytes | bytearray) -> None:
        view = memoryview(data)
        position = 0
        while position < len(view):
            chunk = min(len(view) - position, SECTOR_SIZE - logical_offset % SECTOR_SIZE)
            physical = self._physical_offset(logical_offset, allocate=True)
            assert physical is not None
            self.raw[physical : physical + chunk] = view[position : position + chunk]
            self.dirty_pages.add(physical // PAGE_SIZE)
            logical_offset += chunk
            position += chunk

    def save(self) -> dict[str, int]:
        if not self.dirty_pages:
            return {"persistedPages": 0, "persistedBytes": 0, "allocatedBlocks": 0}
        dirty_pages = sorted(self.dirty_pages)
        for page in dirty_pages:
            patch_page_ecc(self.raw, page)
        with self.path.open("r+b", buffering=0) as handle:
            for page in dirty_pages:
                offset = page * PAGE_SIZE
                handle.seek(offset)
                handle.write(self.raw[offset : offset + PAGE_SIZE])
            handle.flush()
            os.fsync(handle.fileno())
        result = {
            "persistedPages": len(dirty_pages),
            "persistedBytes": len(dirty_pages) * PAGE_SIZE,
            "allocatedBlocks": len(self.allocated_blocks),
        }
        self.dirty_pages.clear()
        self.allocated_blocks.clear()
        return result


@dataclass
class DirRecord:
    name: str
    short_name: str
    short_raw: bytes
    attr: int
    cluster: int
    size: int
    start_slot: int
    end_slot: int

    @property
    def is_dir(self) -> bool:
        return bool(self.attr & 0x10)


def decode_short_name(entry: bytes) -> str:
    raw = entry[:11]
    if raw[0] == 0x05:
        raw = bytes([0xE5]) + raw[1:]
    name = raw[:8].rstrip(b" ").decode("gbk", "replace")
    ext = raw[8:].rstrip(b" ").decode("gbk", "replace")
    return name + (("." + ext) if ext else "")


def lfn_checksum(short_name: bytes) -> int:
    total = 0
    for value in short_name:
        total = (((total & 1) << 7) + (total >> 1) + value) & 0xFF
    return total


def lfn_entry_text(entry: bytes) -> str:
    units = []
    for position in (1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30):
        value = struct.unpack_from("<H", entry, position)[0]
        if value in (0x0000, 0xFFFF):
            continue
        units.append(value)
    return b"".join(struct.pack("<H", value) for value in units).decode("utf-16le", "replace")


def iter_records(data: bytes | bytearray):
    lfn_parts: list[str] = []
    lfn_start = 0
    for slot in range(len(data) // 32):
        entry = bytes(data[slot * 32 : slot * 32 + 32])
        if entry[0] == 0x00:
            break
        if entry[0] == 0xE5:
            lfn_parts = []
            continue
        attr = entry[11]
        if (attr & 0x0F) == 0x0F:
            if not lfn_parts:
                lfn_start = slot
            lfn_parts.insert(0, lfn_entry_text(entry))
            continue
        short_name = decode_short_name(entry)
        name = "".join(lfn_parts) if lfn_parts else short_name
        start = lfn_start if lfn_parts else slot
        lfn_parts = []
        yield DirRecord(
            name=name,
            short_name=short_name,
            short_raw=entry[:11],
            attr=attr,
            cluster=struct.unpack_from("<H", entry, 26)[0],
            size=struct.unpack_from("<I", entry, 28)[0],
            start_slot=start,
            end_slot=slot,
        )


class DirectoryBuffer:
    def __init__(self, volume: "Fat16Volume", root: bool, clusters: list[int], data: bytearray):
        self.volume = volume
        self.root = root
        self.clusters = clusters
        self.data = data

    def records(self) -> list[DirRecord]:
        return [record for record in iter_records(self.data) if record.attr != 0x08]

    def expand(self) -> None:
        if self.root:
            raise FatError("FAT16 root directory is full")
        new_cluster = self.volume.allocate_clusters(1)[0]
        if self.clusters:
            self.volume.set_fat(self.clusters[-1], new_cluster)
        self.volume.set_fat(new_cluster, 0xFFFF)
        self.clusters.append(new_cluster)
        self.data.extend(b"\x00" * self.volume.cluster_size)

    def free_slots(self, count: int) -> int:
        while True:
            run = 0
            start = 0
            for slot in range(len(self.data) // 32):
                first = self.data[slot * 32]
                if first in (0x00, 0xE5):
                    if run == 0:
                        start = slot
                    run += 1
                    if run >= count:
                        return start
                else:
                    run = 0
            self.expand()

    def flush(self) -> None:
        if self.root:
            self.volume.ftl.write(self.volume.root_offset, self.data)
            return
        position = 0
        for cluster in self.clusters:
            chunk = self.data[position : position + self.volume.cluster_size]
            self.volume.write_cluster(cluster, chunk)
            position += self.volume.cluster_size


class Fat16Volume:
    def __init__(self, ftl: SamsungFtlNand, boot_offset: int):
        self.ftl = ftl
        self.boot_offset = boot_offset
        self.boot = ftl.read(boot_offset, SECTOR_SIZE)
        if self.boot[510:512] != b"\x55\xAA" or b"FAT16" not in self.boot[54:90]:
            raise FatError(f"no FAT16 boot sector at logical offset 0x{boot_offset:x}")
        self.bps = struct.unpack_from("<H", self.boot, 11)[0]
        self.spc = self.boot[13]
        self.reserved = struct.unpack_from("<H", self.boot, 14)[0]
        self.fat_count = self.boot[16]
        self.root_entries = struct.unpack_from("<H", self.boot, 17)[0]
        self.sectors_per_fat = struct.unpack_from("<H", self.boot, 22)[0]
        total16 = struct.unpack_from("<H", self.boot, 19)[0]
        total32 = struct.unpack_from("<I", self.boot, 32)[0]
        self.total_sectors = total16 or total32
        if self.bps != SECTOR_SIZE or not self.spc or not self.fat_count or not self.sectors_per_fat:
            raise FatError("unsupported FAT16 geometry")
        self.cluster_size = self.bps * self.spc
        self.root_sectors = (self.root_entries * 32 + self.bps - 1) // self.bps
        self.first_root_sector = self.reserved + self.fat_count * self.sectors_per_fat
        self.first_data_sector = self.first_root_sector + self.root_sectors
        self.cluster_count = (self.total_sectors - self.first_data_sector) // self.spc
        self.fat_offset = self.boot_offset + self.reserved * self.bps
        self.root_offset = self.boot_offset + self.first_root_sector * self.bps
        self.fat = bytearray(ftl.read(self.fat_offset, self.sectors_per_fat * self.bps))
        self.fat_dirty = False

    def fat_value(self, cluster: int) -> int:
        if cluster < 0 or cluster * 2 + 2 > len(self.fat):
            raise FatError(f"cluster is outside FAT16: {cluster}")
        return struct.unpack_from("<H", self.fat, cluster * 2)[0]

    def set_fat(self, cluster: int, value: int) -> None:
        if cluster < 2 or cluster > self.cluster_count + 1:
            raise FatError(f"cluster is outside FAT16 data area: {cluster}")
        struct.pack_into("<H", self.fat, cluster * 2, value & 0xFFFF)
        self.fat_dirty = True

    def cluster_offset(self, cluster: int) -> int:
        if cluster < 2 or cluster > self.cluster_count + 1:
            raise FatError(f"cluster is outside FAT16 data area: {cluster}")
        sector = self.first_data_sector + (cluster - 2) * self.spc
        return self.boot_offset + sector * self.bps

    def cluster_chain(self, start: int) -> list[int]:
        if start < 2:
            return []
        chain = []
        seen = set()
        cluster = start
        while 2 <= cluster < 0xFFF8:
            if cluster in seen:
                raise FatError(f"FAT16 cluster loop at {cluster}")
            if cluster > self.cluster_count + 1:
                raise FatError(f"FAT16 chain leaves data area at {cluster}")
            seen.add(cluster)
            chain.append(cluster)
            cluster = self.fat_value(cluster)
        return chain

    def read_cluster(self, cluster: int) -> bytes:
        return self.ftl.read(self.cluster_offset(cluster), self.cluster_size)

    def write_cluster(self, cluster: int, data: bytes | bytearray) -> None:
        if len(data) > self.cluster_size:
            raise FatError("cluster payload is too large")
        payload = bytes(data).ljust(self.cluster_size, b"\x00")
        self.ftl.write(self.cluster_offset(cluster), payload)

    def allocate_clusters(self, count: int) -> list[int]:
        if count <= 0:
            return []
        available = [
            cluster
            for cluster in range(self.cluster_count + 1, 1, -1)
            if self.fat_value(cluster) == 0
        ]
        if len(available) < count:
            raise FatError(f"FAT16 is full: need {count} clusters, found {len(available)}")
        chosen = available[:count]
        for index, cluster in enumerate(chosen):
            self.set_fat(cluster, 0xFFFF if index + 1 == len(chosen) else chosen[index + 1])
        return chosen

    def free_chain(self, start: int) -> int:
        chain = self.cluster_chain(start)
        for cluster in chain:
            self.set_fat(cluster, 0)
        return len(chain)

    def root_directory(self) -> DirectoryBuffer:
        size = self.root_entries * 32
        return DirectoryBuffer(self, True, [], bytearray(self.ftl.read(self.root_offset, size)))

    def cluster_directory(self, start: int) -> DirectoryBuffer:
        clusters = self.cluster_chain(start)
        data = bytearray().join(self.read_cluster(cluster) for cluster in clusters)
        return DirectoryBuffer(self, False, clusters, bytearray(data))

    @staticmethod
    def split_path(path: str) -> list[str]:
        return [part for part in re.split(r"[\\/]", path.strip()) if part and part != "."]

    @staticmethod
    def matching_record(directory: DirectoryBuffer, name: str) -> DirRecord | None:
        wanted = name.casefold()
        for record in directory.records():
            if record.name.casefold() == wanted or record.short_name.casefold() == wanted:
                return record
        return None

    def resolve_directory(self, path: str) -> DirectoryBuffer:
        directory = self.root_directory()
        for part in self.split_path(path):
            record = self.matching_record(directory, part)
            if record is None or not record.is_dir:
                raise FatError(f"directory not found: {path}")
            directory = self.cluster_directory(record.cluster)
        return directory

    def resolve_record(self, path: str) -> tuple[DirectoryBuffer, DirRecord]:
        parts = self.split_path(path)
        if not parts:
            raise FatError("a file or directory path is required")
        directory = self.resolve_directory("/".join(parts[:-1]))
        record = self.matching_record(directory, parts[-1])
        if record is None:
            raise FatError(f"path not found: {path}")
        return directory, record

    def read_file(self, path: str) -> bytes:
        _directory, record = self.resolve_record(path)
        if record.is_dir:
            raise FatError(f"path is a directory: {path}")
        payload = bytearray()
        for cluster in self.cluster_chain(record.cluster):
            payload.extend(self.read_cluster(cluster))
        return bytes(payload[: record.size])

    def list_directory(self, path: str, recursive: bool = False) -> list[dict[str, object]]:
        directory = self.resolve_directory(path)
        result: list[dict[str, object]] = []

        def visit(current: DirectoryBuffer, prefix: str) -> None:
            for record in current.records():
                if record.name in (".", ".."):
                    continue
                full = f"{prefix}/{record.name}" if prefix else record.name
                result.append({
                    "path": full,
                    "directory": record.is_dir,
                    "size": record.size,
                    "cluster": record.cluster,
                    "shortName": record.short_name,
                })
                if recursive and record.is_dir and record.cluster >= 2:
                    visit(self.cluster_directory(record.cluster), full)

        visit(directory, "/".join(self.split_path(path)))
        return result

    @staticmethod
    def _short_component(text: str, maximum: int) -> str:
        clean = "".join(ch for ch in text.upper() if ch.isascii() and (ch.isalnum() or ch in "$%'-_@~`!(){}^#&"))
        return clean[:maximum]

    def make_short_name(self, name: str, directory: DirectoryBuffer) -> bytes:
        used = {record.short_raw for record in directory.records()}
        stem, extension = os.path.splitext(name)
        extension = extension[1:] if extension.startswith(".") else extension
        exact_stem = self._short_component(stem, 8)
        exact_ext = self._short_component(extension, 3)
        if exact_stem == stem.upper() and exact_ext == extension.upper() and exact_stem:
            candidate = exact_stem.encode("ascii").ljust(8, b" ") + exact_ext.encode("ascii").ljust(3, b" ")
            if candidate not in used:
                return candidate
        base = self._short_component(stem, 8) or "FILE"
        ext = self._short_component(extension, 3)
        for index in range(1, 100000):
            suffix = f"~{index}"
            short_stem = (base[: max(1, 8 - len(suffix))] + suffix).ljust(8)
            candidate = (short_stem + ext.ljust(3)).encode("ascii")
            if candidate not in used:
                return candidate
        raise FatError(f"cannot allocate an 8.3 name for {name}")

    @staticmethod
    def render_short_name(short_raw: bytes) -> str:
        stem = short_raw[:8].rstrip().decode("ascii")
        ext = short_raw[8:].rstrip().decode("ascii")
        return stem + (("." + ext) if ext else "")

    @staticmethod
    def make_lfn_entries(name: str, short_raw: bytes) -> list[bytes]:
        # A short directory entry stores its 8.3 spelling in upper case.  Do
        # not discard an LFN merely because the spelling is equal when folded:
        # doing so silently changed `config.ini` into `CONFIG.INI`.  Several
        # 9288T applications preserve and compare the long-name spelling, so
        # the exact user-supplied case must remain available in the directory.
        if name == Fat16Volume.render_short_name(short_raw):
            return []
        encoded = name.encode("utf-16le") + b"\x00\x00"
        units = list(struct.unpack(f"<{len(encoded) // 2}H", encoded))
        while len(units) % 13:
            units.append(0xFFFF)
        checksum = lfn_checksum(short_raw)
        entries = []
        count = len(units) // 13
        positions = (1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30)
        for index in range(count):
            sequence = count - index
            if index == 0:
                sequence |= 0x40
            chunk = units[(count - index - 1) * 13 : (count - index) * 13]
            entry = bytearray(32)
            entry[0] = sequence
            entry[11] = 0x0F
            entry[13] = checksum
            for position, value in zip(positions, chunk):
                struct.pack_into("<H", entry, position, value)
            entries.append(bytes(entry))
        return entries

    @staticmethod
    def make_short_entry(short_raw: bytes, first_cluster: int, size: int, attr: int = 0x20) -> bytes:
        now = dt.datetime.now()
        dos_date = ((max(1980, min(2107, now.year)) - 1980) << 9) | (now.month << 5) | now.day
        dos_time = (now.hour << 11) | (now.minute << 5) | (now.second // 2)
        entry = bytearray(32)
        entry[:11] = short_raw
        entry[11] = attr & 0xFF
        struct.pack_into("<H", entry, 14, dos_time)
        struct.pack_into("<H", entry, 16, dos_date)
        struct.pack_into("<H", entry, 22, dos_time)
        struct.pack_into("<H", entry, 24, dos_date)
        struct.pack_into("<H", entry, 26, first_cluster)
        struct.pack_into("<I", entry, 28, size)
        return bytes(entry)

    def insert_record(
        self,
        directory: DirectoryBuffer,
        name: str,
        first_cluster: int,
        size: int,
        attr: int,
    ) -> str:
        short_raw = self.make_short_name(name, directory)
        entries = self.make_lfn_entries(name, short_raw)
        entries.append(self.make_short_entry(short_raw, first_cluster, size, attr=attr))
        slot = directory.free_slots(len(entries))
        for entry in entries:
            directory.data[slot * 32 : slot * 32 + 32] = entry
            slot += 1
        return self.render_short_name(short_raw)

    def put_bytes(self, data: bytes | bytearray, destination: str) -> dict[str, object]:
        data = bytes(data)
        parts = self.split_path(destination)
        if not parts:
            raise FatError("destination filename is required")
        directory = self.resolve_directory("/".join(parts[:-1]))
        name = parts[-1]
        mp3_info = inspect_mp3_payload(data) if name.casefold().endswith(".mp3") else None
        existing = self.matching_record(directory, name)
        replaced_clusters = 0
        if existing is not None:
            if existing.is_dir:
                raise FatError(f"destination is a directory: {destination}")
            replaced_clusters = self.free_chain(existing.cluster)
            for slot in range(existing.start_slot, existing.end_slot + 1):
                directory.data[slot * 32] = 0xE5
        cluster_count = math.ceil(len(data) / self.cluster_size) if data else 0
        clusters = self.allocate_clusters(cluster_count)
        position = 0
        for cluster in clusters:
            self.write_cluster(cluster, data[position : position + self.cluster_size])
            position += self.cluster_size
        short_name = self.insert_record(
            directory,
            name,
            clusters[0] if clusters else 0,
            len(data),
            0x20,
        )
        directory.flush()
        persistence = self.commit()
        result = {
            "destination": destination,
            "shortName": short_name,
            "bytes": len(data),
            "clusters": len(clusters),
            "replacedClusters": replaced_clusters,
            **persistence,
        }
        if mp3_info is not None:
            result["mp3"] = mp3_info
        return result

    def put_file(self, source: Path, destination: str) -> dict[str, object]:
        return self.put_bytes(source.read_bytes(), destination)

    def create_directory(self, path: str) -> dict[str, object]:
        parts = self.split_path(path)
        if not parts:
            raise FatError("directory name is required")
        parent = self.resolve_directory("/".join(parts[:-1]))
        name = parts[-1]
        if name in (".", ".."):
            raise FatError("reserved directory name")
        if self.matching_record(parent, name) is not None:
            raise FatError(f"path already exists: {path}")
        cluster = self.allocate_clusters(1)[0]
        parent_cluster = parent.clusters[0] if not parent.root and parent.clusters else 0
        contents = bytearray(self.cluster_size)
        contents[:32] = self.make_short_entry(b".          ", cluster, 0, attr=0x10)
        contents[32:64] = self.make_short_entry(b"..         ", parent_cluster, 0, attr=0x10)
        self.write_cluster(cluster, contents)
        short_name = self.insert_record(parent, name, cluster, 0, 0x10)
        parent.flush()
        persistence = self.commit()
        return {
            "path": path,
            "shortName": short_name,
            "cluster": cluster,
            **persistence,
        }

    def rename(self, path: str, new_name: str) -> dict[str, object]:
        if not new_name or new_name in (".", "..") or any(ch in new_name for ch in "/\\"):
            raise FatError("new name must be one path component")
        directory, record = self.resolve_record(path)
        mp3_info = (
            inspect_mp3_payload(self.read_file(path))
            if not record.is_dir and new_name.casefold().endswith(".mp3")
            else None
        )
        collision = self.matching_record(directory, new_name)
        if collision is not None and collision.start_slot != record.start_slot:
            raise FatError(f"path already exists: {new_name}")
        for slot in range(record.start_slot, record.end_slot + 1):
            directory.data[slot * 32] = 0xE5
        short_name = self.insert_record(
            directory,
            new_name,
            record.cluster,
            record.size,
            record.attr,
        )
        directory.flush()
        persistence = self.commit()
        parts = self.split_path(path)
        destination = "/" + "/".join([*parts[:-1], new_name])
        result = {
            "path": path,
            "destination": destination,
            "shortName": short_name,
            **persistence,
        }
        if mp3_info is not None:
            result["mp3"] = mp3_info
        return result

    def move(self, path: str, destination: str) -> dict[str, object]:
        source_parts = self.split_path(path)
        destination_parts = self.split_path(destination)
        if not source_parts or not destination_parts:
            raise FatError("source and destination paths are required")
        if destination_parts[-1] in (".", ".."):
            raise FatError("reserved destination name")
        source_key = "/".join(source_parts).casefold()
        destination_key = "/".join(destination_parts).casefold()
        if destination_key == source_key:
            return {"path": path, "destination": destination, "unchanged": True, **self.commit()}

        source_parent_key = "/".join(source_parts[:-1]).casefold()
        destination_parent_key = "/".join(destination_parts[:-1]).casefold()
        source_directory, record = self.resolve_record(path)
        mp3_info = (
            inspect_mp3_payload(self.read_file(path))
            if not record.is_dir and destination_parts[-1].casefold().endswith(".mp3")
            else None
        )
        if record.is_dir and destination_key.startswith(source_key + "/"):
            raise FatError("cannot move a directory inside itself")

        destination_directory = (
            source_directory
            if source_parent_key == destination_parent_key
            else self.resolve_directory("/".join(destination_parts[:-1]))
        )
        collision = self.matching_record(destination_directory, destination_parts[-1])
        if collision is not None:
            raise FatError(f"destination already exists: {destination}")

        short_name = self.insert_record(
            destination_directory,
            destination_parts[-1],
            record.cluster,
            record.size,
            record.attr,
        )
        for slot in range(record.start_slot, record.end_slot + 1):
            source_directory.data[slot * 32] = 0xE5

        if destination_directory is source_directory:
            source_directory.flush()
        else:
            destination_directory.flush()
            source_directory.flush()

        if record.is_dir and record.cluster >= 2 and source_parent_key != destination_parent_key:
            moved_directory = self.cluster_directory(record.cluster)
            parent_cluster = (
                destination_directory.clusters[0]
                if not destination_directory.root and destination_directory.clusters
                else 0
            )
            parent_record = self.matching_record(moved_directory, "..")
            if parent_record is None:
                raise FatError("moved directory has no parent entry")
            struct.pack_into("<H", moved_directory.data, parent_record.end_slot * 32 + 26, parent_cluster)
            moved_directory.flush()

        persistence = self.commit()
        result = {
            "path": path,
            "destination": destination,
            "shortName": short_name,
            "directory": record.is_dir,
            **persistence,
        }
        if mp3_info is not None:
            result["mp3"] = mp3_info
        return result

    def _free_record(self, record: DirRecord, recursive: bool) -> dict[str, int]:
        if not record.is_dir:
            clusters = self.free_chain(record.cluster)
            return {"files": 1, "directories": 0, "clusters": clusters, "bytes": record.size}
        directory = self.cluster_directory(record.cluster)
        children = [child for child in directory.records() if child.name not in (".", "..")]
        if children and not recursive:
            raise FatError("directory is not empty; recursive removal is required")
        totals = {"files": 0, "directories": 1, "clusters": 0, "bytes": 0}
        for child in children:
            child_totals = self._free_record(child, recursive=True)
            for key in totals:
                totals[key] += child_totals[key]
        totals["clusters"] += self.free_chain(record.cluster)
        return totals

    def remove(self, path: str, recursive: bool = False) -> dict[str, object]:
        directory, record = self.resolve_record(path)
        totals = self._free_record(record, recursive=recursive)
        for slot in range(record.start_slot, record.end_slot + 1):
            directory.data[slot * 32] = 0xE5
        directory.flush()
        persistence = self.commit()
        return {
            "path": path,
            "recursive": bool(recursive),
            "files": totals["files"],
            "directories": totals["directories"],
            "bytes": totals["bytes"],
            "freedClusters": totals["clusters"],
            **persistence,
        }

    def commit(self) -> dict[str, int]:
        if self.fat_dirty:
            for index in range(self.fat_count):
                offset = self.boot_offset + (self.reserved + index * self.sectors_per_fat) * self.bps
                self.ftl.write(offset, self.fat)
            self.fat_dirty = False
        return self.ftl.save()

    def info(self) -> dict[str, object]:
        free_clusters = sum(1 for cluster in range(2, self.cluster_count + 2) if self.fat_value(cluster) == 0)
        return {
            "nandBytes": len(self.ftl.raw),
            "physicalBlocks": self.ftl.total_blocks,
            "mappedLogicalBlocks": len(self.ftl.block_map),
            "bootOffset": self.boot_offset,
            "bytesPerSector": self.bps,
            "sectorsPerCluster": self.spc,
            "clusterBytes": self.cluster_size,
            "clusters": self.cluster_count,
            "freeClusters": free_clusters,
            "freeBytes": free_clusters * self.cluster_size,
        }


def print_listing(entries: list[dict[str, object]]) -> None:
    for entry in entries:
        kind = "DIR " if entry["directory"] else "FILE"
        print(f"{kind} {int(entry['size']):10d} c={int(entry['cluster']):5d} {entry['path']} [{entry['shortName']}]")


def main() -> int:
    parser = argparse.ArgumentParser(description="Manage the FAT16 filesystem inside a 9288T Samsung NAND dump")
    parser.add_argument("nand", type=Path)
    parser.add_argument("--boot-offset", default=hex(DEFAULT_BOOT_OFFSET))
    subparsers = parser.add_subparsers(dest="command", required=True)
    subparsers.add_parser("info")
    list_parser = subparsers.add_parser("list")
    list_parser.add_argument("path", nargs="?", default="/")
    list_parser.add_argument("--recursive", action="store_true")
    extract_parser = subparsers.add_parser("extract")
    extract_parser.add_argument("path")
    extract_parser.add_argument("output", type=Path)
    put_parser = subparsers.add_parser("put")
    put_parser.add_argument("source", type=Path)
    put_parser.add_argument("destination", nargs="?")
    mkdir_parser = subparsers.add_parser("mkdir")
    mkdir_parser.add_argument("path")
    rename_parser = subparsers.add_parser("rename")
    rename_parser.add_argument("path")
    rename_parser.add_argument("name")
    move_parser = subparsers.add_parser("move")
    move_parser.add_argument("path")
    move_parser.add_argument("destination")
    remove_parser = subparsers.add_parser("remove")
    remove_parser.add_argument("path")
    remove_parser.add_argument("--recursive", action="store_true")
    args = parser.parse_args()

    try:
        ftl = SamsungFtlNand(args.nand)
        volume = Fat16Volume(ftl, int(args.boot_offset, 0))
        if args.command == "info":
            print(volume.info())
        elif args.command == "list":
            print_listing(volume.list_directory(args.path, recursive=args.recursive))
        elif args.command == "extract":
            payload = volume.read_file(args.path)
            args.output.parent.mkdir(parents=True, exist_ok=True)
            args.output.write_bytes(payload)
            print({"path": args.path, "output": str(args.output), "bytes": len(payload)})
        elif args.command == "put":
            destination = args.destination or f"/MP3/{args.source.name}"
            print(volume.put_file(args.source, destination))
        elif args.command == "mkdir":
            print(volume.create_directory(args.path))
        elif args.command == "rename":
            print(volume.rename(args.path, args.name))
        elif args.command == "move":
            print(volume.move(args.path, args.destination))
        elif args.command == "remove":
            print(volume.remove(args.path, recursive=args.recursive))
        return 0
    except (FatError, OSError, ValueError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
