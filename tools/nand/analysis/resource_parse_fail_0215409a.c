// Historical note: this file was first named as a "resource parser" because
// the failing caller was resource loading.  The byte-level logic was later
// identified as FAT directory scanning/open logic.  Prefer the corrected file:
//   tools/nand/analysis/fat_dir_scan_0215409a.c
//
// Reconstructed C-like form of the FAT directory scanner/open helper that
// fails at 0x02154498 in the 9288T firmware.
//
// This is the path previously bypassed by the emulator hook:
//   pc == 0x02154498 -> continue at 0x021544a8
//
// The exact helper names are inferred.  The important part is the failing
// condition: a parsed/decoded page or segment number is checked against a
// table limit.  When it is outside the limit, firmware stores error 0x12 into
// the resource-global error word and returns -1.

#include <stdint.h>

#define RES_G_LIMIT_TABLE_COUNT     (*(uint16_t *)0x0229e03a) // used near ext 0x3a
#define RES_G_TYPE_INDEX            (*(uint8_t  *)0x0229e03c) // used as table selector
#define RES_G_TYPE_LIMIT_TABLE      ((uint16_t *)0x02199e40)  // inferred table indexed by RES_G_TYPE_INDEX*2
#define RES_G_ERROR                 (*(uint32_t *)0x0229e044)

#define RES_ERROR_PARSE_RANGE       0x12u

typedef struct ResourceObject {
    uint32_t data;          // +0x00, pointer to current resource bytes
    uint32_t page_count;    // +0x04 or parser page count
    uint32_t flags_word;    // +0x08, bit mask used to filter record bytes
    uint32_t child;         // +0x0c, parser subobject/list
    uint16_t width;         // +0x1a in generated output object
    uint16_t height;        // +0x1c in generated output object
    uint16_t attr;          // +0x1e in generated output object
    uint32_t payload;       // +0x20 in generated output object
} ResourceObject;

typedef struct ParseRect {
    uint32_t start_page;    // stack +0x24
    uint32_t byte_offset;   // stack +0x28
    uint32_t end_page;      // stack +0x2c
    uint32_t reserved;      // stack +0x30
} ParseRect;

// Unknown callees.  Register usage implies these roles.
extern void *res_alloc(uint32_t bytes);
extern void res_free(void *ptr);
extern int32_t res_decode_index_or_length(int16_t table_id, uint16_t id);
extern int32_t res_load_page_or_span(int16_t table_id, uint32_t page, void *dst);
extern int32_t res_parse_span(int16_t table_id, uint32_t mode, ParseRect *rect, const uint8_t *stream);
extern int32_t res_attach_child(void *dst, void *src, uint32_t mode);
extern int32_t res_copy_or_expand(void *dst, const void *src, uint32_t bytes);

static int fail_parse_range(void)
{
    RES_G_ERROR = RES_ERROR_PARSE_RANGE;
    return -1;
}

// Firmware start: 0x0215409a
int32_t resource_parse_0215409a(ResourceObject **pp_obj)
{
    ResourceObject *obj = *pp_obj;
    int16_t table_id = (int16_t)*(int16_t *)&obj->data;
    uint16_t id_or_count = *(uint16_t *)((uint8_t *)obj->data + 8);
    int16_t flags16 = *(int16_t *)((uint8_t *)obj->data + 4);

    // Allocate/load a small 8-byte working block.  If allocation fails the
    // function falls into the common return -1 path at 0x02154090.
    void *work8 = res_alloc(8);
    if (work8 == 0) {
        return -1;
    }
    res_copy_or_expand(work8, 0, 8);

    // If the header count is nonzero, the function loops back through another
    // decode path.  The failing case we observed is in the count==0 path below.
    if (id_or_count != 0) {
        // Large branch omitted here; it is structurally the same parser loop,
        // but starts from a different base offset.
    }

    uint32_t accumulated_bytes = 0;

    // Main parser loop.  The firmware computes a 16-byte block count:
    //   pages = ceil(decoded_len / 16)
    // and then increments it before checking against RES_G_LIMIT_TABLE_COUNT.
    for (;;) {
        int32_t decoded_len = res_decode_index_or_length(flags16, 0);
        if (decoded_len == 0) {
            res_free(work8);
            continue;
        }

        uint32_t pages = (decoded_len < 0)
                             ? (uint32_t)((decoded_len + 15) >> 4)
                             : (uint32_t)(decoded_len >> 4);
        uint32_t intra_page_offset = (uint32_t)decoded_len & 0x0fu;
        (void)intra_page_offset;

        // 0x02154120..0x02154132:
        //   pages = pages + 1;
        //   if (pages == RES_G_LIMIT_TABLE_COUNT) restart/continue;
        pages++;
        if (pages == RES_G_LIMIT_TABLE_COUNT) {
            res_free(work8);
            continue;
        }

        // 0x02154134..0x02154146 builds a stream pointer:
        //   stream = global_base + pages + some decoded offset.
        const uint8_t *stream = (const uint8_t *)(uintptr_t)res_load_page_or_span(flags16, pages, work8);
        uint32_t stream_offset = ((uint32_t)decoded_len + 1u) << 5;

        // Scan record bytes until a valid byte is found.  Bytes 0, 0xe5, 0xee
        // and low-nibble 0xf are treated as skip/control bytes; the object mask
        // must accept the candidate byte.
        while (stream_offset < accumulated_bytes) {
            uint8_t b = stream[stream_offset];
            if (b == 0 || b == 0xe5 || b == 0xee || (b & 0x0f) == 0x0f ||
                (((uint8_t)obj->flags_word & b) != b) ||
                (((uint8_t)obj->flags_word & 0x10) != 0 && (b & 0x10) == 0)) {
                stream_offset += 32;
                continue;
            }
            break;
        }

        ParseRect rect;
        rect.start_page = pages;
        rect.byte_offset = stream_offset;
        rect.end_page = (pages == 0) ? 0 : pages - 1;
        rect.reserved = 0;

        // The parser may rewrite marker byte 0x05 to 0xe5 before recursive
        // parsing.  This matches the store at 0x021541dc..0x021541e4.
        if (((uint8_t *)stream)[stream_offset] == 0x05) {
            ((uint8_t *)stream)[stream_offset] = 0xe5;
        }

        int32_t parsed = res_parse_span(flags16, 1, &rect, stream + stream_offset);
        if (parsed == 1) {
            int32_t attach = res_attach_child((uint8_t *)obj + 0x0c, work8, parsed);
            if (attach == 1) {
                parsed = -1;
            }
        }

        // Later the function derives another block count and stores it into
        // obj+4, then copies decoded metadata into *pp_obj.  That is the
        // success path.
        if (parsed >= 0) {
            break;
        }

        res_free(work8);
    }

    // 0x021542d8..0x02154498: second-stage parsed id/page range check.
    //
    // The exact producer is a helper call, but the check is plain:
    //   type_index = RES_G_TYPE_INDEX;
    //   limit = RES_G_TYPE_LIMIT_TABLE[type_index];
    //   if (parsed_page_or_id >= limit) fail with error 0x12.
    uint16_t parsed_page_or_id = (uint16_t)id_or_count;
    uint16_t type_limit = RES_G_TYPE_LIMIT_TABLE[RES_G_TYPE_INDEX];

    if (parsed_page_or_id >= type_limit) {
        // This is the observed failure exit:
        //   0x02154498: r4 = 0x12
        //   0x0215449a..0x0215449e: *(0x0229e044) = r4
        //   0x021544a0: r4 = -1
        //   ret
        return fail_parse_range();
    }

    RES_G_ERROR = 0;
    return 0;
}

// The sibling error exit at 0x0215405c belongs to the previous parser function.
// It performs the same range check, but its local frame is 0x68 bytes and it
// clears an entry in a global pointer table before storing error 0x12.
int32_t resource_parse_sibling_fail_0215405c(uint32_t parsed_page_or_id, uint32_t table_index)
{
    uint16_t type_limit = RES_G_TYPE_LIMIT_TABLE[RES_G_TYPE_INDEX];
    if (parsed_page_or_id < type_limit) {
        return 0;
    }

    // The firmware also clears:
    //   global_slot_table[table_index] = 0;
    //   *current_output = 0;
    RES_G_ERROR = RES_ERROR_PARSE_RANGE;
    return -1;
}
