/* Lutista+ (DC-S1 V2.40) Camera Photo Style Service ABI.
 *
 * Provides canonical Photo Style IDs, #LUMIXPHOTOSTYLE tag parsing,
 * DC-S1 V2.40 firmware byte mapping, and Live-View-guarded stock switching.
 */
#ifndef S1_STYLE_ABI_H
#define S1_STYLE_ABI_H

#include <stdint.h>

typedef enum {
    S1_STYLE_UNSET  = 0u,  /* 未设置（联动开启时切到未设置/OFF 自动回 STD） */
    S1_STYLE_STD    = 1u,  /* Standard       (0x00) */
    S1_STYLE_VIVD   = 2u,  /* Vivid          (0x01) */
    S1_STYLE_NAT    = 3u,  /* Natural        (0x02) */
    S1_STYLE_FLAT   = 4u,  /* Flat           (0x0D) */
    S1_STYLE_LAND   = 5u,  /* Landscape      (0x05) */
    S1_STYLE_PORT   = 6u,  /* Portrait       (0x06) */
    S1_STYLE_MONO   = 7u,  /* Monochrome     (0x03) */
    S1_STYLE_LMONO  = 8u,  /* L.Monochrome   (0x04) */
    S1_STYLE_LMONOD = 9u,  /* L.Monochrome D (0x0C) */
    S1_STYLE_CNED   = 10u, /* Cinelike D     (0x07) */
    S1_STYLE_CNEV   = 11u, /* Cinelike V     (0x08) */
    S1_STYLE_709L   = 12u, /* Like709        (0x09) */
    S1_STYLE_VLOG   = 13u, /* V-Log          (0x0A) */
    S1_STYLE_HLG    = 14u, /* Like2100 (HLG) (0x0B) */
    S1_STYLE_CLASN  = 15u, /* L.ClassicNeo   (0x17) */
    S1_STYLE_COUNT  = 16u,
} S1StyleId;

uint8_t     s1_style_get_fw_raw(void);
uint8_t     s1_style_from_fw_raw(uint8_t fw_raw);
int         s1_style_to_fw_raw(uint8_t style_id);
uint8_t     s1_style_parse_tag(const char *tag);
const char *s1_style_label(uint8_t style_id);
const char *s1_style_short_tag(uint8_t style_id);

/* Safely switch camera Photo Style via stock commit pipeline (0x004A5E10).
 * Only commits in Live View idle when allowed; returns 0 on success/already-set,
 * 1 if deferred (not in Live View idle), <0 if unsupported/invalid. */
int         s1_style_apply_safe(uint8_t style_id);

#endif /* S1_STYLE_ABI_H */
