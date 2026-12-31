/* S1PG v1/v2/v3 decoder, independent of VFS and UI. No allocation or implicit
 * terminators; all records have to pass validation before publication. */
#ifndef TOOLS_PORTRAIT_PACK_H
#define TOOLS_PORTRAIT_PACK_H

#include <stdint.h>
#include "s1_ui_pose_geometry.h"

#define POSE_PACK_MAX    12u
#define POSE_PACK_HEADER 16u
#define POSE_PACK_RECORD_V1 192u
#define POSE_PACK_RECORD_V2 992u
#define POSE_PACK_RECORD_V3 6176u
#define POSE_PACK_BYTES  (POSE_PACK_HEADER + POSE_PACK_MAX * POSE_PACK_RECORD_V3)
#define POSE_PACK_TITLE  24u
#define POSE_PACK_POINTS 32u

_Static_assert(POSE_PACK_RECORD_V1 == POSE_PACK_POINTS + 2u * S1_LV_POSE_MAX_POINTS &&
               POSE_PACK_RECORD_V2 == POSE_PACK_POINTS + 4u * S1_LV_POSE_V2_MAX_POINTS &&
               POSE_PACK_HEADER + POSE_PACK_MAX * POSE_PACK_RECORD_V2 == 11920u &&
               POSE_PACK_RECORD_V3 == POSE_PACK_POINTS + 4u * S1_LV_POSE_V3_MAX_POINTS &&
               POSE_PACK_BYTES == 74128u, "S1PG format sizes");

enum { POSE_PACK_INVALID = -1, POSE_PACK_VERSION = -2 };

static uint32_t pose_pack_le(const uint8_t *p, unsigned n) {
    uint32_t v = 0;
    for (unsigned i = 0; i < n; ++i) v |= (uint32_t)p[i] << (8u * i);
    return v;
}

static int pose_pack_title_valid(const uint8_t *b) {
    unsigned i = 0;
    int visible = 0;
    while (i < POSE_PACK_TITLE && b[i]) {
        uint32_t cp = b[i++];
        if (cp >= 0x80u) {
            if (cp < 0xC2u || cp > 0xF4u) return 0;
            unsigned extra = cp < 0xE0u ? 1u : cp < 0xF0u ? 2u : 3u;
            uint32_t min = extra == 1u ? 0x80u : extra == 2u ? 0x800u : 0x10000u;
            cp &= 0x7Fu >> (extra + 1u);
            while (extra--) {
                if (i >= POSE_PACK_TITLE || (b[i] & 0xC0u) != 0x80u) return 0;
                cp = (cp << 6) | (b[i++] & 0x3Fu);
            }
            if (cp < min || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) return 0;
        }
        if (cp < 0x20u || cp == '|' || (cp >= 0x7Fu && cp <= 0x9Fu) ||
            cp == 0x00ADu || cp == 0x061Cu || cp == 0x180Eu || cp == 0xFEFFu ||
            (cp >= 0x200Bu && cp <= 0x200Fu) || (cp >= 0x2028u && cp <= 0x202Eu) ||
            (cp >= 0x2060u && cp <= 0x206Fu)) return 0;
        /* Trim whitespace for the emptiness test only; a nonblank title is
         * displayed and compared exactly as encoded. Controls were rejected above. */
        if (cp != 0x20u && cp != 0xA0u && cp != 0x1680u &&
            !(cp >= 0x2000u && cp <= 0x200Au) && cp != 0x202Fu && cp != 0x205Fu &&
            cp != 0x3000u) visible = 1;
    }
    if (!visible || i == POSE_PACK_TITLE) return 0;
    while (i < POSE_PACK_TITLE) if (b[i++]) return 0;
    return 1;
}

static int pose_pack_same_title(const uint8_t *a, const uint8_t *b) {
    for (unsigned i = 0; i < POSE_PACK_TITLE; ++i)
        if (a[i] != b[i]) return 0;
    return 1;
}

static unsigned pose_pack_record_bytes(unsigned version) {
    return version == 3u ? POSE_PACK_RECORD_V3 : version == 2u ? POSE_PACK_RECORD_V2 : POSE_PACK_RECORD_V1;
}

static unsigned pose_pack_count(const uint8_t *b, unsigned version) {
    return version == 3u ? pose_pack_le(b + POSE_PACK_TITLE, 2u) : b[POSE_PACK_TITLE];
}

static unsigned pose_pack_detail(const uint8_t *b, unsigned version) {
    return version == 3u ? pose_pack_le(b + POSE_PACK_TITLE + 2u, 2u) :
           version == 2u ? b[POSE_PACK_TITLE + 1u] : 0u;
}

static int pose_pack_record_valid(const uint8_t *b, unsigned version) {
    unsigned n = pose_pack_count(b, version), detail_at = pose_pack_detail(b, version);
    if (!pose_pack_title_valid(b) ||
        !s1_pose_geometry_valid(b + POSE_PACK_POINTS, n, detail_at, version, 1)) return 0;
    unsigned fields = version == 3u ? 4u : version == 2u ? 2u : 1u;
    for (unsigned i = POSE_PACK_TITLE + fields; i < POSE_PACK_POINTS; ++i) if (b[i]) return 0;
    for (unsigned i = POSE_PACK_POINTS + (version >= 2u ? 4u : 2u) * n; i < pose_pack_record_bytes(version); ++i)
        if (b[i]) return 0;
    return 1;
}

static int pose_pack_validate(const uint8_t *b, uint32_t bytes,
                              uint32_t (*crc32)(const uint8_t *, uint32_t)) {
    if (bytes < POSE_PACK_HEADER || bytes > POSE_PACK_BYTES || pose_pack_le(b, 4u) != 0x47503153u)
        return POSE_PACK_INVALID;
    unsigned version = pose_pack_le(b + 4, 2u);
    if (version < 1u || version > 3u) return POSE_PACK_VERSION;
    unsigned stride = pose_pack_record_bytes(version);
    unsigned n = pose_pack_le(b + 6, 2u);
    uint32_t body = pose_pack_le(b + 8, 4u);
    if (!n || n > POSE_PACK_MAX || body != n * stride || bytes != POSE_PACK_HEADER + body ||
        !crc32 || crc32(b + POSE_PACK_HEADER, body) != pose_pack_le(b + 12, 4u))
        return POSE_PACK_INVALID;
    const uint8_t *records = b + POSE_PACK_HEADER;
    for (unsigned i = 0; i < n; ++i) {
        const uint8_t *r = records + i * stride;
        if (!pose_pack_record_valid(r, version)) return POSE_PACK_INVALID;
        for (unsigned j = 0; j < i; ++j)
            if (pose_pack_same_title(r, records + j * stride)) return POSE_PACK_INVALID;
    }
    return (int)n;
}
#endif
