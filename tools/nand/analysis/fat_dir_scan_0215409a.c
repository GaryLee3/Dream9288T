// C-like reconstruction of the FAT directory scanner/open helper around
// 0x0215409a in the 9288T firmware.
//
// Earlier notes called this a "resource parser" because the failing caller is
// resource loading.  The byte-level logic here is FAT directory traversal:
// 32-byte entries, 0x00 empty/end, 0xe5 deleted entry, 0x05 escaped first
// character, and attr 0x0f long-name entries.

#include <stdint.h>

#define EFS_ERROR_WORD              (*(uint32_t *)0x0229e044)
#define EFS_ACTIVE_FAT_TYPE_INDEX   (*(uint8_t  *)0x0229e03c)
#define EFS_CLUSTER_LIMIT_TABLE     ((uint16_t *)0x02199e40) // inferred from PC-relative table
#define EFS_CLUSTER_LIMIT_COUNT     (*(uint16_t *)0x0229e03a)

#define EFS_ERR_RANGE_OR_NOT_FOUND  0x12u

#define FAT_ATTR_READONLY           0x01u
#define FAT_ATTR_HIDDEN             0x02u
#define FAT_ATTR_SYSTEM             0x04u
#define FAT_ATTR_VOLUME             0x08u
#define FAT_ATTR_DIR                0x10u
#define FAT_ATTR_ARCHIVE            0x20u
#define FAT_ATTR_LONG_NAME          0x0fu

typedef struct FatDirent {
    uint8_t  name[11];              // +0x00: 8.3 short name
    uint8_t  attr;                  // +0x0b
    uint8_t  nt_reserved;           // +0x0c
    uint8_t  create_time_tenth;     // +0x0d
    uint16_t create_time;           // +0x0e
    uint16_t create_date;           // +0x10
    uint16_t access_date;           // +0x12
    uint16_t first_cluster_hi;      // +0x14, FAT32 only
    uint16_t write_time;            // +0x16
    uint16_t write_date;            // +0x18
    uint16_t first_cluster_lo;      // +0x1a
    uint32_t file_size;             // +0x1c
} FatDirent;

typedef struct EfsDirResult {
    uint32_t entry_index_or_sector; // +0x00 in firmware output object
    uint32_t file_size_or_blocks;   // +0x04
    uint32_t attr;                  // +0x08
    uint16_t write_time;            // +0x0c
    uint16_t write_date;            // +0x0e
    uint16_t first_cluster;         // +0x1c in generated object writes
    uint32_t dirent_copy;           // +0x20 / +0x04 style output field
} EfsDirResult;

typedef struct DirSpan {
    uint32_t start_cluster_or_sector; // stack +0x24
    uint32_t byte_offset;             // stack +0x28
    uint32_t end_cluster_or_sector;   // stack +0x2c
    uint32_t flags;                   // stack +0x30
} DirSpan;

// Unknown callees, named by observed role.
extern void *efs_alloc(uint32_t bytes);
extern void efs_free(void *ptr);
extern int32_t efs_decode_dir_position(int16_t drive_or_lfs, uint16_t entry_id);
extern void *efs_load_dir_block(int16_t drive_or_lfs, uint32_t cluster_or_sector, void *work);
extern int32_t efs_compare_or_parse_dirent(int16_t drive_or_lfs,
                                           uint32_t mode,
                                           DirSpan *span,
                                           const FatDirent *entry);
extern int32_t efs_attach_open_file(void *dst, void *src, uint32_t mode);
extern int32_t efs_copy_dirent_metadata(void *dst, const void *src, uint32_t bytes);

static int32_t efs_fail_range_or_not_found(void)
{
    EFS_ERROR_WORD = EFS_ERR_RANGE_OR_NOT_FOUND;
    return -1;
}

static int fat_dirent_is_skipped(const FatDirent *entry, uint8_t wanted_attr_mask)
{
    uint8_t first = entry->name[0];
    uint8_t attr = entry->attr;

    if (first == 0x00) {
        return 1; // empty entry / end of directory in FAT root scans
    }
    if (first == 0xe5 || first == 0xee) {
        return 1; // deleted or firmware-specific deleted marker
    }
    if ((attr & 0x0f) == FAT_ATTR_LONG_NAME) {
        return 1; // VFAT long-name entry
    }

    // Firmware compares requested attribute bits against the candidate attr.
    if ((wanted_attr_mask & attr) != attr) {
        return 1;
    }
    if ((wanted_attr_mask & FAT_ATTR_DIR) != 0 && (attr & FAT_ATTR_DIR) == 0) {
        return 1;
    }

    return 0;
}

// Firmware start: 0x0215409a.
// r6 points at an output/current file object pointer.
int32_t efs_fat_scan_dir_0215409a(EfsDirResult **pp_result)
{
    EfsDirResult *result = *pp_result;
    uint8_t *request = (uint8_t *)result;
    int16_t drive_or_lfs = *(int16_t *)(request + 0);
    uint16_t start_cluster_or_sector = *(uint16_t *)(request + 8);
    uint8_t wanted_attr_mask = request[2];

    void *work = efs_alloc(8);
    if (work == 0) {
        return -1;
    }
    efs_copy_dirent_metadata(work, 0, 8);

    uint32_t cluster_or_sector = start_cluster_or_sector;
    uint32_t dir_bytes = 0;

    for (;;) {
        int32_t decoded = efs_decode_dir_position(drive_or_lfs, 0);
        if (decoded == 0) {
            efs_free(work);
            continue;
        }

        uint32_t entry_block = (decoded < 0)
                                   ? (uint32_t)((decoded + 15) >> 4)
                                   : (uint32_t)(decoded >> 4);
        uint32_t entry_offset = ((uint32_t)decoded + 1u) << 5;

        entry_block++;
        if (entry_block == EFS_CLUSTER_LIMIT_COUNT) {
            efs_free(work);
            continue;
        }

        uint8_t *dir_block = (uint8_t *)efs_load_dir_block(drive_or_lfs, entry_block, work);

        while (entry_offset < dir_bytes) {
            FatDirent *entry = (FatDirent *)(dir_block + entry_offset);
            if (!fat_dirent_is_skipped(entry, wanted_attr_mask)) {
                break;
            }
            entry_offset += sizeof(FatDirent);
        }

        DirSpan span;
        span.start_cluster_or_sector = entry_block;
        span.byte_offset = entry_offset;
        span.end_cluster_or_sector = (entry_block == 0) ? 0 : entry_block - 1;
        span.flags = 0;

        FatDirent *entry = (FatDirent *)(dir_block + entry_offset);

        // FAT stores real first character 0xe5 as 0x05.  The firmware rewrites
        // it before handing the entry to the next comparison/parser helper.
        if (entry->name[0] == 0x05) {
            entry->name[0] = 0xe5;
        }

        int32_t matched = efs_compare_or_parse_dirent(drive_or_lfs, 1, &span, entry);
        if (matched == 1) {
            int32_t attached = efs_attach_open_file((uint8_t *)result + 0x0c, work, matched);
            if (attached == 1) {
                matched = -1;
            }
        }

        if (matched >= 0) {
            break;
        }

        efs_free(work);
    }

    // 0x021542d8 and 0x0215446c perform the same range check.  This is most
    // likely a cluster/sector value validation for the active FAT volume.
    uint16_t cluster_limit = EFS_CLUSTER_LIMIT_TABLE[EFS_ACTIVE_FAT_TYPE_INDEX];
    if ((uint16_t)cluster_or_sector >= cluster_limit) {
        return efs_fail_range_or_not_found(); // observed exit at 0x02154498
    }

    EFS_ERROR_WORD = 0;
    return 0;
}

// Sibling failure at 0x0215405c: same validation in the previous function.
int32_t efs_fat_scan_dir_sibling_fail_0215405c(uint32_t cluster_or_sector,
                                               uint32_t table_index)
{
    uint16_t cluster_limit = EFS_CLUSTER_LIMIT_TABLE[EFS_ACTIVE_FAT_TYPE_INDEX];
    if ((uint16_t)cluster_or_sector < cluster_limit) {
        return 0;
    }

    // Firmware also clears a per-open-file/global slot and *current_output.
    (void)table_index;
    EFS_ERROR_WORD = EFS_ERR_RANGE_OR_NOT_FOUND;
    return -1;
}
