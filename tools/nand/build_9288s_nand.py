#!/usr/bin/env python3
import argparse
import math
import os
import re
import struct
from pathlib import Path


PAGE_DATA = 2048
PAGE_SPARE = 64
PAGE_STRIDE = PAGE_DATA + PAGE_SPARE

FAT_OFFSET = 0x00564000
BYTES_PER_SECTOR = 512
SECTORS_PER_CLUSTER = 32
RESERVED_SECTORS = 224
FAT_COUNT = 2
ROOT_ENTRIES = 512
SECTORS_PER_FAT = 256
TOTAL_SECTORS = 503776
VOLUME_LABEL = "9288 V1.0"
VOLUME_ID = 0x362B10DA


class Node:
    def __init__(self, path, name, is_dir):
        self.path = path
        self.name = name
        self.is_dir = is_dir
        self.children = []
        self.size = 0
        self.first_cluster = 0
        self.short_name = b""
        self.mtime = None


def align_up(value, align):
    return (value + align - 1) // align * align


def dos_datetime(ts):
    import datetime

    dt = datetime.datetime.fromtimestamp(ts)
    year = max(1980, min(2107, dt.year))
    date = ((year - 1980) << 9) | (dt.month << 5) | dt.day
    time = (dt.hour << 11) | (dt.minute << 5) | (dt.second // 2)
    return date, time


def lfn_checksum(short_name):
    total = 0
    for b in short_name:
        total = (((total & 1) << 7) + (total >> 1) + b) & 0xFF
    return total


def valid_ascii_short_component(text, max_len):
    allowed = set("$%'-_@~`!(){}^#&")
    if not text or len(text) > max_len:
        return False
    for ch in text:
        if not (ch.isascii() and (ch.isalnum() or ch in allowed)):
            return False
    return True


def ascii_short_bytes(text):
    out = []
    for ch in text:
        out.append(ch if ch.isascii() else ch)
    return "".join(out).encode("gbk")


def valid_gbk_short_component(text, max_len):
    if not text:
        return False
    try:
        raw = ascii_short_bytes(text)
    except UnicodeEncodeError:
        return False
    if len(raw) > max_len:
        return False
    forbidden = set(b'"+,./:;<=>[\\]|')
    return all(byte >= 0x20 and byte not in forbidden for byte in raw)


def sanitize_component(text, fallback):
    allowed = set("$%'-_@~`!(){}^#&")
    out = []
    for ch in text.upper():
        if ch.isascii() and (ch.isalnum() or ch in allowed):
            out.append(ch)
        elif ch in " .+":
            continue
        else:
            out.append("_")
    result = "".join(out).strip(" .")
    result = re.sub(r"_+", "_", result)
    return result or fallback


def make_short_name(long_name, used):
    stem, ext = os.path.splitext(long_name)
    if ext.startswith("."):
        ext = ext[1:]
    exact = (
        valid_gbk_short_component(stem, 8)
        and valid_gbk_short_component(ext, 3) if ext else valid_gbk_short_component(stem, 8)
    )
    if exact:
        stem_raw = ascii_short_bytes(stem).ljust(8, b" ")
        ext_raw = ascii_short_bytes(ext).ljust(3, b" ")
        candidate = stem_raw + ext_raw
        if candidate not in used:
            used.add(candidate)
            return candidate

    base = sanitize_component(stem, "FILE")
    extension = sanitize_component(ext, "")[:3]
    for index in range(1, 100000):
        suffix = f"~{index}"
        prefix = base[: max(1, 8 - len(suffix))]
        candidate = (prefix + suffix).ljust(8) + extension.ljust(3)
        raw = candidate.encode("ascii", "replace")
        if raw not in used:
            used.add(raw)
            return raw
    raise RuntimeError(f"could not allocate short name for {long_name}")


def needs_lfn(name, short_name):
    stem, ext = os.path.splitext(name)
    if ext.startswith("."):
        ext = ext[1:]
    try:
        rendered = short_name[:8].rstrip().decode("gbk")
        ext_rendered = short_name[8:].rstrip().decode("gbk")
    except UnicodeDecodeError:
        return True
    if ext_rendered:
        rendered += "." + ext_rendered
    return rendered.upper() != name.upper()


def build_tree(root):
    node = Node(root, "", True)

    def fill(n):
        entries = sorted(n.path.iterdir(), key=lambda p: p.name.casefold())
        used = {b".          ", b"..         "}
        for p in entries:
            child = Node(p, p.name, p.is_dir())
            st = p.stat()
            child.mtime = st.st_mtime
            child.size = 0 if child.is_dir else st.st_size
            child.short_name = make_short_name(child.name, used)
            if child.is_dir:
                fill(child)
            n.children.append(child)

    fill(node)
    return node


def iter_nodes(node):
    yield node
    for child in node.children:
        yield from iter_nodes(child)


def assign_clusters(root, first_data_sector):
    cluster_size = BYTES_PER_SECTOR * SECTORS_PER_CLUSTER
    next_cluster = 2
    fat = [0x0000] * (2 + ((TOTAL_SECTORS - first_data_sector) // SECTORS_PER_CLUSTER))
    fat[0] = 0xFFF8
    fat[1] = 0xFFFF

    def allocate(count):
        nonlocal next_cluster
        if count <= 0:
            return 0
        first = next_cluster
        for i in range(count):
            current = first + i
            fat[current] = 0xFFFF if i == count - 1 else current + 1
        next_cluster += count
        return first

    for node in iter_nodes(root):
        if node is root:
            continue
        if node.is_dir:
            entries = 2 + sum(entry_count(c) for c in node.children)
            size = max(cluster_size, align_up(entries * 32, cluster_size))
            node.size = size
            node.first_cluster = allocate(size // cluster_size)
        elif node.size:
            node.first_cluster = allocate(math.ceil(node.size / cluster_size))
        else:
            node.first_cluster = 0

    if next_cluster > len(fat):
        raise RuntimeError(f"FAT volume too small: need cluster {next_cluster}, max {len(fat)}")
    return fat


def entry_count(node):
    return (math.ceil((len(node.name) + 1) / 13) if needs_lfn(node.name, node.short_name) else 0) + 1


def make_lfn_entries(name, short_name):
    if not needs_lfn(name, short_name):
        return []
    chars = [ord(c) for c in name] + [0]
    while len(chars) % 13:
        chars.append(0xFFFF)
    checksum = lfn_checksum(short_name)
    entries = []
    count = len(chars) // 13
    for index in range(count):
        seq = count - index
        if index == 0:
            seq |= 0x40
        chunk = chars[(count - index - 1) * 13 : (count - index) * 13]
        entry = bytearray(32)
        entry[0] = seq
        entry[11] = 0x0F
        entry[13] = checksum
        for pos, value in zip([1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30], chunk):
            struct.pack_into("<H", entry, pos, value)
        entries.append(bytes(entry))
    return entries


def make_short_entry(node, attr):
    entry = bytearray(32)
    entry[:11] = node.short_name
    entry[11] = attr
    date, time = dos_datetime(node.mtime or 946684800)
    struct.pack_into("<H", entry, 14, time)
    struct.pack_into("<H", entry, 16, date)
    struct.pack_into("<H", entry, 22, time)
    struct.pack_into("<H", entry, 24, date)
    struct.pack_into("<H", entry, 26, node.first_cluster)
    struct.pack_into("<I", entry, 28, 0 if node.is_dir else node.size)
    return bytes(entry)


def directory_bytes(node, parent_cluster):
    data = bytearray()
    if node.name:
        dot = Node(node.path, ".", True)
        dot.short_name = b".          "
        dot.first_cluster = node.first_cluster
        dot.mtime = node.mtime
        dotdot = Node(node.path.parent, "..", True)
        dotdot.short_name = b"..         "
        dotdot.first_cluster = parent_cluster
        dotdot.mtime = node.mtime
        data.extend(make_short_entry(dot, 0x10))
        data.extend(make_short_entry(dotdot, 0x10))
    for child in node.children:
        for entry in make_lfn_entries(child.name, child.short_name):
            data.extend(entry)
        if child.is_dir:
            attr = 0x10
        elif child.path.suffix.lower() == ".exe":
            attr = 0x00
        else:
            attr = 0x20
        data.extend(make_short_entry(child, attr))
    return data


def cluster_offset(cluster, first_data_sector):
    sector = first_data_sector + (cluster - 2) * SECTORS_PER_CLUSTER
    return sector * BYTES_PER_SECTOR


def write_chain(image, first_cluster, fat, payload, first_data_sector):
    if first_cluster == 0:
        return
    cluster_size = BYTES_PER_SECTOR * SECTORS_PER_CLUSTER
    cluster = first_cluster
    pos = 0
    while cluster < 0xFFF8:
        off = cluster_offset(cluster, first_data_sector)
        image[off : off + cluster_size] = b"\x00" * cluster_size
        chunk = payload[pos : pos + cluster_size]
        image[off : off + len(chunk)] = chunk
        pos += cluster_size
        nxt = fat[cluster]
        if nxt >= 0xFFF8:
            break
        cluster = nxt


def make_boot_sector():
    bs = bytearray(512)
    bs[0:3] = b"\xEB\x3C\x90"
    bs[3:11] = b"MSWIN4.1"
    struct.pack_into("<H", bs, 11, BYTES_PER_SECTOR)
    bs[13] = SECTORS_PER_CLUSTER
    struct.pack_into("<H", bs, 14, RESERVED_SECTORS)
    bs[16] = FAT_COUNT
    struct.pack_into("<H", bs, 17, ROOT_ENTRIES)
    struct.pack_into("<H", bs, 19, 0)
    bs[21] = 0xF8
    struct.pack_into("<H", bs, 22, SECTORS_PER_FAT)
    struct.pack_into("<H", bs, 24, 32)
    struct.pack_into("<H", bs, 26, 64)
    struct.pack_into("<I", bs, 28, 1)
    struct.pack_into("<I", bs, 32, TOTAL_SECTORS)
    bs[36] = 0x80
    bs[38] = 0x29
    struct.pack_into("<I", bs, 39, VOLUME_ID)
    bs[43:54] = VOLUME_LABEL.encode("ascii").ljust(11)
    bs[54:62] = b"FAT16   "
    bs[510:512] = b"\x55\xAA"
    return bs


def build_fat_volume(source_root, out_img):
    root = build_tree(source_root)
    root_dir_sectors = (ROOT_ENTRIES * 32 + BYTES_PER_SECTOR - 1) // BYTES_PER_SECTOR
    first_fat_sector = RESERVED_SECTORS
    first_root_sector = first_fat_sector + FAT_COUNT * SECTORS_PER_FAT
    first_data_sector = first_root_sector + root_dir_sectors
    fat = assign_clusters(root, first_data_sector)

    image = bytearray(b"\x00" * (TOTAL_SECTORS * BYTES_PER_SECTOR))
    image[:512] = make_boot_sector()
    for backup_sector in range(1, RESERVED_SECTORS):
        image[backup_sector * 512 : backup_sector * 512 + 512] = b"\x00" * 512

    fat_bytes = bytearray(SECTORS_PER_FAT * BYTES_PER_SECTOR)
    for index, value in enumerate(fat[: len(fat_bytes) // 2]):
        struct.pack_into("<H", fat_bytes, index * 2, value)
    for fat_index in range(FAT_COUNT):
        off = (first_fat_sector + fat_index * SECTORS_PER_FAT) * BYTES_PER_SECTOR
        image[off : off + len(fat_bytes)] = fat_bytes

    root_dir = directory_bytes(root, 0)
    if len(root_dir) > ROOT_ENTRIES * 32:
        raise RuntimeError("root directory is full")
    root_off = first_root_sector * BYTES_PER_SECTOR
    image[root_off : root_off + len(root_dir)] = root_dir

    for node in iter_nodes(root):
        if node is root:
            continue
        if node.is_dir:
            payload = directory_bytes(node, 0 if node.path.parent == source_root else find_parent(root, node).first_cluster)
            write_chain(image, node.first_cluster, fat, payload, first_data_sector)
        else:
            with node.path.open("rb") as f:
                payload = f.read()
            write_chain(image, node.first_cluster, fat, payload, first_data_sector)

    out_img.write_bytes(image)
    return {
        "files": sum(1 for n in iter_nodes(root) if n is not root and not n.is_dir),
        "dirs": sum(1 for n in iter_nodes(root) if n is not root and n.is_dir),
        "clusters_used": sum(1 for v in fat[2:] if v != 0),
        "clusters_total": len(fat) - 2,
        "bytes": len(image),
    }


def find_parent(root, target):
    for node in iter_nodes(root):
        if target in node.children:
            return node
    raise RuntimeError(f"parent not found for {target.path}")


def compute_ecc_area(data, offset):
    cp = 0x3F
    lp = 0xFFFF
    count = 0
    for i in range(256):
        value = data[offset + i]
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
                if ((count >> bit_index) & 1) == 0:
                    lp ^= 1 << (bit_index * 2)
                else:
                    lp ^= 1 << (bit_index * 2 + 1)
            lp &= 0xFFFF
        count += 1
    return bytes([0x03 | ((cp & 0x3F) << 2), lp & 0xFF, (lp >> 8) & 0xFF])


def patch_page_ecc(raw, page):
    page_base = page * PAGE_STRIDE
    spare_base = page_base + PAGE_DATA
    for chunk in range(4):
        chunk_base = page_base + chunk * 512
        area0 = compute_ecc_area(raw, chunk_base)
        area1 = compute_ecc_area(raw, chunk_base + 256)
        raw[spare_base + chunk * 16 + 8 : spare_base + chunk * 16 + 11] = bytes([area1[1], area1[2], area1[0]])
        raw[spare_base + chunk * 16 + 13 : spare_base + chunk * 16 + 16] = bytes([area0[1], area0[2], area0[0]])


def embed_fat(base_nand, fat_img, out_nand):
    raw = bytearray(base_nand.read_bytes())
    fat = fat_img.read_bytes()
    if FAT_OFFSET % PAGE_DATA:
        raise RuntimeError("FAT offset must be page-data aligned")
    if len(fat) % PAGE_DATA:
        raise RuntimeError("FAT image must be page-data aligned")
    start_page = FAT_OFFSET // PAGE_DATA
    page_count = len(fat) // PAGE_DATA
    pos = 0
    for page in range(start_page, start_page + page_count):
        page_base = page * PAGE_STRIDE
        raw[page_base : page_base + PAGE_DATA] = fat[pos : pos + PAGE_DATA]
        patch_page_ecc(raw, page)
        pos += PAGE_DATA
    out_nand.write_bytes(raw)
    return {"start_page": start_page, "pages": page_count, "bytes": len(raw)}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--source", required=True, type=Path)
    parser.add_argument("--base-nand", required=True, type=Path)
    parser.add_argument("--fat-out", required=True, type=Path)
    parser.add_argument("--nand-out", required=True, type=Path)
    args = parser.parse_args()

    args.fat_out.parent.mkdir(parents=True, exist_ok=True)
    args.nand_out.parent.mkdir(parents=True, exist_ok=True)
    info = build_fat_volume(args.source, args.fat_out)
    nand_info = embed_fat(args.base_nand, args.fat_out, args.nand_out)
    print({**info, **nand_info})


if __name__ == "__main__":
    main()
