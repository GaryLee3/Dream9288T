// Reconstructed C-like form of 9288T firmware function at 0x02152da4.
//
// The original S1C33 function reads one packed 12-bit entry from the resource
// index table.  The table is paged in 512-byte units and cached in eight slots.
// Address names below are based on live-status probes and the instruction
// sequence around 0x02152da4..0x02153262.

#include <stdint.h>

#define RES_G_BASE              (*(uint32_t *)0x0229e024)  // logical page/key base
#define RES_G_LIMIT             (*(uint32_t *)0x0229e028)  // alternate/read limit
#define RES_G_COUNT             (*(uint16_t *)0x0229e038)  // max resource id/count
#define RES_G_READY             (*(uint8_t  *)0x0229e03c)  // must be 1
#define RES_G_ERROR             (*(uint32_t *)0x0229e044)
#define RES_G_FALLBACK          (*(uint16_t *)0x0229e050)

#define RES_CACHE_ID_BASE       ((uint16_t *)0x0229e094)   // 8 halfword-ish ids
#define RES_CACHE_KEY_BASE      ((uint32_t *)0x0229e098)   // 8 page keys
#define RES_CACHE_BUF_BASE      ((uint32_t *)0x0229e09c)   // 8 buffer pointers
#define RES_CACHE_AGE_BASE      ((uint32_t *)0x0229e0a0)   // 8 age/counter words
#define RES_CACHE_STATE_BASE    ((uint32_t *)0x0229e0a4)   // 8 state/dirty words

#define RES_CACHE_SLOTS         8u
#define RES_INDEX_PAGE_SIZE     512u
#define RES_INDEX_ENTRY_BITS    12u
#define RES_INDEX_ENTRY_MASK    0x0fffu
#define RES_ERROR_IO            6u
#define RES_ERROR_RANGE         5u

// Unknown callees inside 0x02152da4.  Their signatures are inferred from
// register usage:
//   r6 = 0, r7 = source/key, r8 = mode, r9 = destination/buffer.
// They return -1 on failure in r4.
extern int32_t res_flush_or_release_slot(uint32_t slot, uint32_t buffer, uint32_t key);
extern int32_t res_read_index_page(uint32_t key, uint32_t dest, uint32_t mode);
extern int32_t res_read_index_page_alt(uint32_t key, uint32_t dest, uint32_t mode);

static uint32_t find_cached_page(uint32_t page_key)
{
    for (uint32_t slot = 0; slot < RES_CACHE_SLOTS; ++slot) {
        if (RES_CACHE_KEY_BASE[slot * 5] == page_key) {
            return slot;
        }
    }
    return 0xffffffffu;
}

static uint32_t choose_victim_slot(void)
{
    uint32_t best_slot = 0;
    uint32_t best_age = 0xffffffffu;

    for (uint32_t slot = 0; slot < RES_CACHE_SLOTS; ++slot) {
        uint32_t age = RES_CACHE_AGE_BASE[slot * 5];
        if (age <= best_age) {
            best_age = age;
            best_slot = slot;
        }
    }

    return best_slot;
}

static int load_index_page(uint32_t slot, uint32_t page_key)
{
    uint32_t *slot_state = &RES_CACHE_STATE_BASE[slot * 5];
    uint32_t *slot_key = &RES_CACHE_KEY_BASE[slot * 5];
    uint32_t *slot_buf = &RES_CACHE_BUF_BASE[slot * 5];
    uint16_t *slot_id = &RES_CACHE_ID_BASE[slot * 10];

    if (*slot_state == 1u) {
        // The firmware flushes/releases an active slot before reuse.
        if (res_flush_or_release_slot(slot, *slot_buf, *slot_key) == -1) {
            RES_G_ERROR = RES_ERROR_IO;
            return -1;
        }
    }

    // Two nearly identical read paths exist in the function.  The branch is
    // controlled by RES_G_BASE == RES_G_LIMIT.  Both fill slot_buf from page_key.
    if (RES_G_BASE != RES_G_LIMIT) {
        if (res_read_index_page(page_key, *slot_buf, 1) == -1) {
            RES_G_ERROR = RES_ERROR_IO;
            return -1;
        }
    } else {
        if (res_read_index_page_alt(page_key, *slot_buf, 1) == -1) {
            RES_G_ERROR = RES_ERROR_IO;
            return -1;
        }
    }

    *slot_id = 0;          // original argument r6, sign-extended halfword
    *slot_key = page_key;
    *slot_state = 0;
    RES_CACHE_AGE_BASE[slot * 5] = 1;
    return 0;
}

uint16_t resource_lookup_02152da4(int16_t table_id, uint16_t resource_id)
{
    // 0x02152db0..0x02152dd0: guard checks.
    if (resource_id >= (uint16_t)(RES_G_COUNT + 2u) || resource_id <= 1u || RES_G_READY != 1u) {
        return RES_G_FALLBACK;
    }

    // 12-bit packed entry offset:
    //   byte_offset = floor(resource_id * 12 / 8) = floor(resource_id * 3 / 2)
    //   page_index  = byte_offset >> 9
    //   page_offset = byte_offset & 0x1ff
    //
    // The firmware implements this with mltu.h, ALR, sra, and shifts.
    uint32_t byte_offset = ((uint32_t)resource_id * 3u) >> 1;
    uint32_t page_key = RES_G_BASE + (byte_offset >> 9);
    uint32_t page_offset = byte_offset & (RES_INDEX_PAGE_SIZE - 1u);

retry_after_page_advance:
    ;
    uint32_t slot = find_cached_page(page_key);
    if (slot == 0xffffffffu) {
        slot = choose_victim_slot();
        if (load_index_page(slot, page_key) != 0) {
            return RES_G_FALLBACK;
        }
    }

    uint8_t *page = (uint8_t *)RES_CACHE_BUF_BASE[slot * 5];
    uint8_t first = page[page_offset++];
    uint16_t value;

    if ((resource_id & 1u) != 0) {
        // Odd entries take high nibble of byte N plus byte N+1.
        uint8_t second;
        if (page_offset == RES_INDEX_PAGE_SIZE) {
            ++page_key;
            page_offset = 0;
            resource_id = (uint16_t)(resource_id + 1u);
            goto retry_after_page_advance;
        }
        second = page[page_offset];
        value = (uint16_t)(((uint16_t)(first >> 4) & 0x000fu) | ((uint16_t)second << 4));
    } else {
        // Even entries take byte N plus low nibble of byte N+1.
        uint8_t second;
        if (page_offset == RES_INDEX_PAGE_SIZE) {
            ++page_key;
            page_offset = 0;
            goto retry_after_page_advance;
        }
        second = page[page_offset];
        value = (uint16_t)((uint16_t)first | (((uint16_t)second & 0x000fu) << 8));
    }

    (void)table_id; // Stored into the cache slot by firmware; usually zero here.
    return (uint16_t)(value & RES_INDEX_ENTRY_MASK);
}
