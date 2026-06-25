#!/usr/bin/env python3
import argparse
import struct
from pathlib import Path


PAGE_DATA = 2048
PAGE_SPARE = 64
PAGE_SIZE = PAGE_DATA + PAGE_SPARE
SECTORS_PER_PAGE = 4
SECTOR_SIZE = 512
SECTORS_PER_FTL_BLOCK = 256
ROWS_PER_FTL_BLOCK = SECTORS_PER_FTL_BLOCK // SECTORS_PER_PAGE


def even_parity(value):
    return (value.bit_count() & 1) == 0


def build_block_map(raw, base_offset=0):
    total_blocks = (len(raw) - base_offset) // (ROWS_PER_FTL_BLOCK * PAGE_SIZE)
    block_map = {}
    for physical_block in range(1, total_blocks):
        spare_offset = base_offset + physical_block * ROWS_PER_FTL_BLOCK * PAGE_SIZE + PAGE_DATA
        if spare_offset + 8 > len(raw):
            break
        status = raw[spare_offset + 6] | (raw[spare_offset + 7] << 8)
        if status == 0xFFFF or not even_parity(status):
            continue
        logical_block = status >> 1
        if logical_block in block_map:
            current_valid = True
            for sector in range(SECTORS_PER_FTL_BLOCK):
                row = physical_block * ROWS_PER_FTL_BLOCK + sector // SECTORS_PER_PAGE
                spare_col = (sector % SECTORS_PER_PAGE) * (PAGE_SPARE // SECTORS_PER_PAGE)
                flag_off = base_offset + row * PAGE_SIZE + PAGE_DATA + spare_col + 1
                if flag_off >= len(raw):
                    current_valid = False
                    break
                flag = raw[flag_off]
                if flag not in (0xFF, 0x00):
                    current_valid = False
                    break
            if not current_valid:
                continue
        block_map[logical_block] = physical_block
    return block_map


def read_logical(raw, block_map, logical_offset, size, base_offset=0):
    out = bytearray()
    for pos in range(size):
        off = logical_offset + pos
        logical_sector = off // SECTOR_SIZE
        sector_in_block = logical_sector % SECTORS_PER_FTL_BLOCK
        logical_block = logical_sector // SECTORS_PER_FTL_BLOCK
        physical_block = block_map.get(logical_block)
        if physical_block is None:
            out.append(0xFF)
            continue
        physical_sector = physical_block * SECTORS_PER_FTL_BLOCK + sector_in_block
        page = physical_sector // SECTORS_PER_PAGE
        sector_in_page = physical_sector % SECTORS_PER_PAGE
        physical = base_offset + page * PAGE_SIZE + sector_in_page * SECTOR_SIZE + (off % SECTOR_SIZE)
        out.append(raw[physical] if physical < len(raw) else 0xFF)
    return bytes(out)


def looks_like_fat_boot(bs):
    if len(bs) < 512:
        return False
    if bs[510:512] != b"\x55\xaa":
        return False
    if bs[11:13] not in (b"\x00\x02", b"\x00\x04", b"\x00\x08"):
        return False
    return b"FAT" in bs[54:90]


def decode_name(entry):
    raw = entry[:11]
    if raw[0] == 0x05:
        raw = bytes([0xE5]) + raw[1:]
    name = raw[:8].rstrip().decode("gbk", "replace")
    ext = raw[8:].rstrip().decode("gbk", "replace")
    return name + (("." + ext) if ext else "")


def read_fat16(raw, block_map, boot_offset, base_offset, reserved, cluster):
    fat_offset = boot_offset + reserved * SECTOR_SIZE + cluster * 2
    return struct.unpack("<H", read_logical(raw, block_map, fat_offset, 2, base_offset))[0]


def cluster_to_offset(boot_offset, first_data_sector, spc, cluster):
    return boot_offset + (first_data_sector + (cluster - 2) * spc) * SECTOR_SIZE


def read_cluster_chain(raw, block_map, boot_offset, base_offset, reserved, first_data_sector, spc, start_cluster):
    if start_cluster < 2:
        return b""
    out = bytearray()
    seen = set()
    cluster = start_cluster
    while 2 <= cluster < 0xFFF8 and cluster not in seen:
        seen.add(cluster)
        off = cluster_to_offset(boot_offset, first_data_sector, spc, cluster)
        out.extend(read_logical(raw, block_map, off, spc * SECTOR_SIZE, base_offset))
        cluster = read_fat16(raw, block_map, boot_offset, base_offset, reserved, cluster)
    return bytes(out)


def iter_dir_entries(data, limit_entries=4096):
    lfn_parts = []
    for index in range(min(len(data) // 32, limit_entries)):
        entry = data[index * 32 : index * 32 + 32]
        first = entry[0]
        if first == 0x00:
            break
        if first == 0xE5:
            lfn_parts = []
            continue
        attr = entry[11]
        if (attr & 0x0F) == 0x0F:
            chars = []
            for pos in [1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30]:
                value = struct.unpack_from("<H", entry, pos)[0]
                if value in (0x0000, 0xFFFF):
                    continue
                chars.append(chr(value))
            lfn_parts.insert(0, "".join(chars))
            continue
        cluster = struct.unpack_from("<H", entry, 26)[0]
        size = struct.unpack_from("<I", entry, 28)[0]
        long_name = "".join(lfn_parts) if lfn_parts else ""
        lfn_parts = []
        yield index, attr, cluster, size, decode_name(entry), long_name


def list_dir_recursive(raw, block_map, boot_offset, base_offset, reserved, first_data_sector, spc, data, prefix, depth):
    if depth > 8:
        return
    for index, attr, cluster, size, short_name, long_name in iter_dir_entries(data):
        name = long_name or short_name
        if name in (".", ".."):
            continue
        path = f"{prefix}/{name}" if prefix else name
        print(f"  attr=0x{attr:02x} cluster={cluster:5d} size={size:9d} {path} short={short_name}")
        if (attr & 0x10) and cluster >= 2:
            child = read_cluster_chain(raw, block_map, boot_offset, base_offset, reserved, first_data_sector, spc, cluster)
            list_dir_recursive(raw, block_map, boot_offset, base_offset, reserved, first_data_sector, spc, child, path, depth + 1)


def list_root(raw, block_map, boot_offset, base_offset=0, max_entries=512, recursive=False):
    bs = read_logical(raw, block_map, boot_offset, 512, base_offset)
    bps = struct.unpack_from("<H", bs, 11)[0]
    spc = bs[13]
    reserved = struct.unpack_from("<H", bs, 14)[0]
    fats = bs[16]
    root_entries = struct.unpack_from("<H", bs, 17)[0]
    spf = struct.unpack_from("<H", bs, 22)[0]
    total16 = struct.unpack_from("<H", bs, 19)[0]
    total32 = struct.unpack_from("<I", bs, 32)[0]
    total = total16 or total32
    root_dir_sectors = (root_entries * 32 + bps - 1) // bps
    first_root_sector = reserved + fats * spf
    first_data_sector = first_root_sector + root_dir_sectors
    root_offset = boot_offset + first_root_sector * bps
    root_size = root_entries * 32
    root = read_logical(raw, block_map, root_offset, root_size, base_offset)

    print(
        f"BOOT logical=0x{boot_offset:08x} bps={bps} spc={spc} reserved={reserved} "
        f"fats={fats} root_entries={root_entries} spf={spf} total={total} "
        f"first_root_sector={first_root_sector} first_data_sector={first_data_sector}"
    )
    if recursive:
        list_dir_recursive(raw, block_map, boot_offset, base_offset, reserved, first_data_sector, spc, root, "", 0)
    else:
        count = 0
        for index, attr, cluster, size, short_name, long_name in iter_dir_entries(root, max_entries):
            print(f"  [{index:03d}] attr=0x{attr:02x} cluster={cluster:5d} size={size:9d} {long_name or short_name}")
            count += 1
        print(f"  visible_root_entries={count}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("nand", type=Path)
    ap.add_argument("--start", default="0x00500000")
    ap.add_argument("--end", default="0x01000000")
    ap.add_argument("--base-offset", default="0")
    ap.add_argument("--recursive", action="store_true")
    args = ap.parse_args()

    raw = args.nand.read_bytes()
    base_offset = int(args.base_offset, 0)
    block_map = build_block_map(raw, base_offset)
    start = int(args.start, 0)
    end = int(args.end, 0)
    print(f"base_offset=0x{base_offset:08x} mapped_logical_blocks={len(block_map)}")

    found = []
    for off in range(start, end, SECTOR_SIZE):
        bs = read_logical(raw, block_map, off, 512, base_offset)
        if looks_like_fat_boot(bs):
            found.append(off)
            list_root(raw, block_map, off, base_offset, recursive=args.recursive)
    if not found:
        print("no FAT boot sector found")


if __name__ == "__main__":
    main()
