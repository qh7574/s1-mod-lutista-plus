/* Lutista+ (DC-S1 V2.40) Cine Rail DMP OpenVG 1.1 + Native FDL Vector Font Renderer.
 *
 * Implements .docs/lutista-ui-design-spec.md visual language:
 *   - Brand mark: 3 vertical color bars (#FF4D4F / #2DD4BF / #3B82F6) + LUTISTA+
 *   - Palette: Movie Orange #FF6B2B primary, Spectral Cyan #2DD4BF accent, Red #EF4444 confirm
 *   - Zero bitmap icons, zero external textures, zero embedded font blob!
 *   - Pure integer IEEE-754 float32 bit-packing (100% Zero-FPU compatible with -mfloat-abi=soft!)
 *   - Full 18-state OpenVG save/restore + (dpy, ctx, epoch) sleep-resume lifecycle safety
 *   - ZERO SD card I/O inside eglSwapBuffers!
 */
#include <stdint.h>
#include "s1_ui_skin.h"
#include "s1_guides.h"
#include "s1_fw_syms.h"
#include "s1_hook.h"

/* External read-only accessors from s1_ui_mgr.c */
extern const S1UiRuntimeState *s1_ui_get_state(void);
extern uint16_t    s1_ui_get_active_items(const S1UiItem **out_ptrs, uint16_t max_ptrs);
extern uint16_t    s1_ui_get_active_cursor(void);
extern const char *s1_ui_get_toast(uint8_t *out_kind);
extern const char *s1_ui_get_tab_title(uint8_t tab_idx);
extern const char *s1_ui_get_tab_file(uint8_t tab_idx);
extern int         s1_ui_is_confirming(const S1UiItem *it);
extern const char *s1_ui_get_subpage_title(void);
extern const S1UiItem *s1_ui_get_active_picker(uint16_t *out_cursor);
extern uint16_t    s1_ui_picker_count(const S1UiItem *it);
extern void        s1_ui_picker_label(const S1UiItem *it, uint16_t idx, char *buf, uint32_t cap);
extern int         s1_ui_is_tab_focused(void);
extern int         s1_ui_is_float_row2_focused(void);
extern int         s1_ui_wrap_two_lines(const char *s, uint8_t sz, int32_t max_px,
                                        char *line1, uint32_t cap1, char *line2, uint32_t cap2);
extern int         s1_ui_get_text_input_state(const char **out_title, const char **out_buf,
                                              uint8_t *out_max, uint8_t *out_row, uint8_t *out_col);
extern int         s1_ui_get_text_input_lower(void);
extern void        s1_ui_close(void);

/* Khronos EGL 1.4 / OpenVG 1.1 constants */
#define EGL_HEIGHT             0x3056u
#define EGL_WIDTH              0x3057u
#define EGL_DRAW               0x3059u
#define EGL_OPENVG_API         0x30A1u

#define VG_MATRIX_MODE         0x1100u
#define VG_FILL_RULE           0x1101u
#define VG_IMAGE_QUALITY       0x1102u
#define VG_RENDERING_QUALITY   0x1103u
#define VG_BLEND_MODE          0x1104u
#define VG_IMAGE_MODE          0x1105u
#define VG_STROKE_LINE_WIDTH   0x1110u
#define VG_STROKE_JOIN_STYLE   0x1112u
#define VG_CLEAR_COLOR         0x1121u
#define VG_MASKING             0x1130u
#define VG_SCISSORING          0x1131u
#define VG_COLOR_TRANSFORM     0x1170u

#define VG_MATRIX_PATH_U2S     0x1400u
#define VG_MATRIX_IMAGE_U2S    0x1401u
#define VG_MATRIX_FILL_P2U     0x1402u
#define VG_MATRIX_STROKE_P2U   0x1403u

#define VG_NON_ZERO            0x1901u
#define VG_RENDERING_BETTER    0x1202u
#define VG_JOIN_ROUND          0x1801u
#define VG_BLEND_SRC_OVER      0x2001u
#define VG_DRAW_IMAGE_NORMAL   0x1F00u
#define VG_IMAGE_QUAL_BETTER   0x0004u

#define VG_STROKE_PATH         1u
#define VG_FILL_PATH           2u
#define VG_PAINT_TYPE          0x1A00u
#define VG_PAINT_COLOR         0x1A01u
#define VG_PAINT_TYPE_COLOR    0x1B00u

#define SEG_CLOSE              0x00u
#define SEG_MOVE_TO            0x02u
#define SEG_LINE_TO            0x04u
#define VG_PATH_DATATYPE_S_16  1u

#define F32_0_0                0x00000000u
#define F32_0_5                0x3F000000u
#define F32_1_0                0x3F800000u
#define F32_NEG_1_0            0xBF800000u
#define F32_2_0                0x40000000u
#define F32_3_0                0x40400000u
#define F32_4_0                0x40800000u
#define F32_6_0                0x40C00000u

/* Firmware Thumb function pointers (softfp float32 passed as uint32_t bit-patterns) */
typedef uint32_t (*fn_u32_v)(void);
typedef uint32_t (*fn_u32_u)(uint32_t);
typedef uint32_t (*fn_u32_uu)(uint32_t, uint32_t);
typedef uint32_t (*fn_egl_qsurf)(uint32_t, uint32_t, uint32_t, int32_t *);
typedef void     (*fn_v_v)(void);
typedef void     (*fn_v_u)(uint32_t);
typedef void     (*fn_v_uu)(uint32_t, uint32_t);
typedef void     (*fn_v_ui)(uint32_t, int32_t);
typedef int32_t  (*fn_i_u)(uint32_t);
typedef void     (*fn_v_pu)(uint32_t *);
typedef void     (*fn_v_cpu)(const uint32_t *);
typedef void     (*fn_v_uicpu)(uint32_t, int32_t, const uint32_t *);
typedef void     (*fn_v_uipu)(uint32_t, int32_t, uint32_t *);
typedef void     (*fn_v_uui)(uint32_t, uint32_t, int32_t);
typedef void     (*fn_v_uuicpu)(uint32_t, uint32_t, int32_t, const uint32_t *);
typedef void     (*fn_vg_clear)(int32_t, int32_t, int32_t, int32_t);
typedef void     (*fn_vg_path_dmp)(uint32_t, uint32_t, uint32_t, uint32_t, int32_t, const uint8_t *, const void *, uint32_t);
typedef uint32_t (*fn_txt_create)(const uint8_t *, const char *);
typedef int32_t  (*fn_txt_draw)(const uint8_t *, uint32_t, uint32_t);

#ifdef S1_HOST_TEST
#include "ui_openvg_host.h"
#else
#define UI_WORD(addr) (*(const volatile uint32_t *)(uintptr_t)(addr))
#define FW_EGL_QUERY_SURF  ((fn_egl_qsurf)(uintptr_t)(S1_FW_EGL_QUERY_SURFACE | 1u))
#define FW_EGL_QUERY_API   ((fn_u32_v)(uintptr_t)(S1_FW_EGL_QUERY_API | 1u))
#define FW_EGL_GET_CTX     ((fn_u32_v)(uintptr_t)(S1_FW_EGL_GET_CURRENT_CTX | 1u))
#define FW_EGL_GET_SURF    ((fn_u32_u)(uintptr_t)(S1_FW_EGL_GET_CURRENT_SURF | 1u))
#define FW_VG_GET_ERROR    ((fn_u32_v)(uintptr_t)(S1_FW_VG_GET_ERROR | 1u))
#define FW_VG_LOAD_ID      ((fn_v_v)(uintptr_t)(S1_FW_VG_LOAD_IDENTITY | 1u))
#define FW_VG_LOAD_MAT     ((fn_v_cpu)(uintptr_t)(S1_FW_VG_LOAD_MATRIX | 1u))
#define FW_VG_GET_MAT      ((fn_v_pu)(uintptr_t)(S1_FW_VG_GET_MATRIX | 1u))
#define FW_VG_TRANSLATE    ((fn_v_uu)(uintptr_t)(S1_FW_VG_TRANSLATE | 1u))
#define FW_VG_SCALE        ((fn_v_uu)(uintptr_t)(S1_FW_VG_SCALE | 1u))
#define FW_VG_SETF         ((fn_v_uu)(uintptr_t)(S1_FW_VG_SETF | 1u))
#define FW_VG_SETI         ((fn_v_ui)(uintptr_t)(S1_FW_VG_SETI | 1u))
#define FW_VG_SETFV        ((fn_v_uicpu)(uintptr_t)(S1_FW_VG_SETFV | 1u))
#define FW_VG_GETF         ((fn_u32_u)(uintptr_t)(S1_FW_VG_GETF | 1u))
#define FW_VG_GETI         ((fn_i_u)(uintptr_t)(S1_FW_VG_GETI | 1u))
#define FW_VG_GETFV        ((fn_v_uipu)(uintptr_t)(S1_FW_VG_GETFV | 1u))
#define FW_VG_SET_PARAM_I  ((fn_v_uui)(uintptr_t)(S1_FW_VG_SET_PARAM_I | 1u))
#define FW_VG_SET_PARAM_FV ((fn_v_uuicpu)(uintptr_t)(S1_FW_VG_SET_PARAM_FV | 1u))
#define FW_VG_CLEAR        ((fn_vg_clear)(uintptr_t)(S1_FW_VG_CLEAR | 1u))
#define FW_VG_CREATE_PAINT ((fn_u32_v)(uintptr_t)(S1_FW_VG_CREATE_PAINT | 1u))
#define FW_VG_DESTROY_PNT  ((fn_v_u)(uintptr_t)(S1_FW_VG_DESTROY_PAINT | 1u))
#define FW_VG_SET_PAINT    ((fn_v_uu)(uintptr_t)(S1_FW_VG_SET_PAINT | 1u))
#define FW_VG_GET_PAINT    ((fn_u32_u)(uintptr_t)(S1_FW_VG_GET_PAINT | 1u))
#define FW_VG_PATH_DMP     ((fn_vg_path_dmp)(uintptr_t)(S1_FW_VG_DRAW_PATH_DMP | 1u))
#define FW_TXT_CREATE_LEFT ((fn_txt_create)(uintptr_t)(S1_FW_TEXT_CREATE_LEFT | 1u))
#define FW_TXT_CREATE_CTR  ((fn_txt_create)(uintptr_t)(S1_FW_TEXT_CREATE_CENTER | 1u))
#define FW_TXT_RELEASE     ((fn_v_u)(uintptr_t)(S1_FW_TEXT_RELEASE_PATH | 1u))
#define FW_TXT_DRAW        ((fn_txt_draw)(uintptr_t)(S1_FW_TEXT_DRAW_PATH | 1u))

#endif

/* GPU lifecycle state (strictly bound to (dpy, ctx, epoch)) */
static volatile uint32_t s_render_busy = 0u;
static uint32_t s_gpu_ready = 0u;
static uint32_t s_paint_fill = 0u;
static uint32_t s_paint_stroke = 0u;
static uint32_t s_gpu_dpy = 0u;
static uint32_t s_gpu_ctx = 0u;
static uint32_t s_gpu_epoch = 0u;
static uint32_t s_egl_epoch = 0u;
static uint32_t s_render_cnt = 0u;
static volatile uint32_t s_swap_calls = 0u;
static volatile int32_t  s_last_surf_w = 0;
static volatile int32_t  s_last_surf_h = 0;
static volatile int32_t  s_last_vp_w = 0;
static volatile int32_t  s_last_vp_h = 0;
static uint8_t           s_evf_half_y = 0u; /* 1 = EVF 120fps 1600x600 half-height anamorphic scanout */

static fn_u32_uu s_next_swap_main = 0;
static fn_u32_uu s_next_swap_alt = 0;
static fn_u32_u  s_next_egl_term = 0;
static fn_u32_uu s_next_egl_dctx0 = 0;
static fn_u32_uu s_next_egl_dctx1 = 0;
static S1HookId  s_hid_swap_main = S1_HOOK_INVALID_ID;
static S1HookId  s_hid_swap_alt = S1_HOOK_INVALID_ID;
static S1HookId  s_hid_egl_term = S1_HOOK_INVALID_ID;
static S1HookId  s_hid_egl_dctx0 = S1_HOOK_INVALID_ID;
static S1HookId  s_hid_egl_dctx1 = S1_HOOK_INVALID_ID;
static uint8_t   s_pb1_hooks_installed = 0u;

/* --- Pure-integer IEEE-754 float32 conversion (Zero-FPU!) --- */
static uint32_t i32_to_f32(int32_t v) {
    if (v == 0) return 0u;
    uint32_t sign = 0u;
    uint32_t u;
    if (v < 0) { sign = 0x80000000u; u = (uint32_t)(-(v + 1)) + 1u; }
    else { u = (uint32_t)v; }
    int msb = 31;
    while (msb > 0 && ((u >> msb) & 1u) == 0u) msb--;
    uint32_t exp = (uint32_t)(msb + 127);
    uint32_t mant = (msb > 23) ? ((u >> (msb - 23)) & 0x7FFFFFu) : ((u << (23 - msb)) & 0x7FFFFFu);
    return sign | (exp << 23) | mant;
}

static uint32_t u8_to_f32(uint8_t c) {
    if (c == 0u) return 0u;
    if (c == 255u) return F32_1_0;
    /* Exact rational c / 255 via fixed-point (c * 0x01010101) >> 8 -> 24-bit mantissa */
    uint32_t num = ((uint32_t)c << 16) / 255u; /* Q16 in [0..65536] */
    int msb = 16;
    while (msb > 0 && ((num >> msb) & 1u) == 0u) msb--;
    uint32_t exp = (uint32_t)(127 - (16 - msb));
    uint32_t mant = (num << (23 - msb)) & 0x7FFFFFu;
    return (exp << 23) | mant;
}

static void rgba8_to_f32v(uint32_t rgba, uint32_t out[4]) {
    out[0] = u8_to_f32((uint8_t)((rgba >> 24) & 0xFFu));
    out[1] = u8_to_f32((uint8_t)((rgba >> 16) & 0xFFu));
    out[2] = u8_to_f32((uint8_t)((rgba >> 8)  & 0xFFu));
    out[3] = u8_to_f32((uint8_t)((rgba)       & 0xFFu));
}

/* Lutista+ Cine Rail Palette (RGBA8) */
#define COL_BG_DARK      0x080A0EFFu
#define COL_BG_PANEL     0x090C11FFu
#define COL_BG_HDR       0x0F131AFFu
#define COL_BG_ROW_SEL   0x171C24FFu
#define COL_BG_ROW_IDLE  0x0B0E13FFu
#define COL_BG_FLOAT     0x090B0FCCu /* rgba(9,11,15,0.80) */
#define COL_BG_FLOAT_R2  0x0D1118DDu
#define COL_BORDER       0x232A36FFu
#define COL_ORANGE       0xFF6B2BFFu /* Primary Movie Orange */
#define COL_ORANGE_TINT  0xFF6B2B2Au /* 16% orange focus tint */
#define COL_CYAN         0x2DD4BFFFu /* Spectral Cyan accent */
#define COL_CYAN_TINT    0x2DD4BF26u /* 15% cyan ON pill fill */
#define COL_RED          0xEF4444FFu /* Danger confirm / brand bar 1 */
#define COL_BRAND_RED    0xFF4D4FFFu
#define COL_BRAND_BLUE   0x3B82F6FFu
#define COL_WHITE        0xFFFFFFFFu
#define COL_TEXT_DIM     0xD2DAE6FFu
#define COL_TEXT_MUTED   0x808A9AFFu
#define COL_BLACK        0x000000FFu
#define COL_TOAST_WARN   0x9A3412EEu
#define COL_HUD_IDLE     0xE2E8F0CCu /* Standby focus box: crisp translucent white */
#define COL_HUD_ARMED    0xFACC15FFu /* Armed half-press: vivid amber-yellow */
#define COL_HUD_TRIG     0x22C55EFFu /* Triggered / in-focus: vivid emerald green */
#define COL_HUD_LOCKED   0x4ADE80CCu /* Single-shot latched: soft green */
#define COL_HUD_BG       0x080A0EC8u /* Translucent dark meter trough */
#define COL_HUD_SHADOW   0x000000B0u /* 1px contrast shadow for bright scenes */
#define COL_HUD_BASE     0x38BDF8FFu /* Intrusion baseline tick: sky blue */
#define COL_TOAST_INFO   0x141923EEu

static void reset_gpu_handles(void) {
    s_gpu_ready = 0u;
    s_paint_fill = 0u;
    s_paint_stroke = 0u;
    s_gpu_dpy = 0u;
    s_gpu_ctx = 0u;
    s_gpu_epoch = 0u;
}

static int ensure_gpu_assets(uint32_t dpy, uint32_t ctx) {
    if (s_gpu_ready && s_gpu_dpy == dpy && s_gpu_ctx == ctx &&
        s_gpu_epoch == s_egl_epoch && s_paint_fill && s_paint_stroke)
        return 1;
    reset_gpu_handles();
    uint32_t pf = FW_VG_CREATE_PAINT();
    uint32_t ps = FW_VG_CREATE_PAINT();
    if (!pf || !ps) {
        if (pf) FW_VG_DESTROY_PNT(pf);
        if (ps) FW_VG_DESTROY_PNT(ps);
        reset_gpu_handles();
        return 0;
    }
    s_paint_fill = pf;
    s_paint_stroke = ps;
    s_gpu_dpy = dpy;
    s_gpu_ctx = ctx;
    s_gpu_epoch = s_egl_epoch;
    s_gpu_ready = 1u;
    return 1;
}

static void set_paint_rgba(uint32_t paint, uint32_t rgba) {
    uint32_t fv[4];
    rgba8_to_f32v(rgba, fv);
    FW_VG_SET_PARAM_I(paint, VG_PAINT_TYPE, (int32_t)VG_PAINT_TYPE_COLOR);
    FW_VG_SET_PARAM_FV(paint, VG_PAINT_COLOR, 4, fv);
}

/* Base OpenVG PATH_U2S transform:
 *   - Normal (LCD 1024x682, EVF 60fps 1600x1200, HDMI): Identity.
 *   - EVF 120fps (1600x600 active top half of 1600x1200 surface, 2x HW vertical stretch):
 *       y_out = surf_h/2 + 0.5 * y_in -> maps logical top-down y in [0..1200] (y_in = 1200 - y)
 *       directly onto OpenVG framebuffer rows [600..1200], restoring exact 1:1 full-screen 4:3! */
static void load_base_path_matrix(int32_t surf_h) {
    FW_VG_LOAD_ID();
    if (s_evf_half_y) {
        FW_VG_TRANSLATE(F32_0_0, i32_to_f32(surf_h / 2));
        FW_VG_SCALE(F32_1_0, F32_0_5);
    }
}

static void draw_rect(int32_t surf_h, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t rgba, uint32_t mode) {
    if (w <= 0 || h <= 0) return;
    if (s_evf_half_y && h == 1) h = 2; /* Keep 1px hairlines crisp (1 full FB row) under 0.5x Y scale */
    set_paint_rgba((mode == VG_STROKE_PATH) ? s_paint_stroke : s_paint_fill, rgba);
    int16_t x0 = (int16_t)x, x1 = (int16_t)(x + w);
    int16_t y0 = (int16_t)(surf_h - y - h), y1 = (int16_t)(surf_h - y);
    static const uint8_t segs[5] = { SEG_MOVE_TO, SEG_LINE_TO, SEG_LINE_TO, SEG_LINE_TO, SEG_CLOSE };
    int16_t coords[8] = { x0, y0,  x1, y0,  x1, y1,  x0, y1 };
    FW_VG_PATH_DMP(0u, VG_PATH_DATATYPE_S_16, F32_1_0, F32_0_0, 5, segs, coords, mode);
}

static int fdl_ready(void) {
    if (UI_WORD(S1_DOMAIN_PB1_BASE) != S1_DOMAIN_PB1_MAGIC)
        return 0;
    return (UI_WORD(S1_FDL_CTX_PTR_VA) != 0u);
}

static int fdl_is_sc(void) {
    return (UI_WORD(S1_FDL_BANK_ID_VA) == 2u);
}

/* Resolve optional "ZH|EN" bilingual literal based on live FDL font bank (zero ABI cost!) */
static const char *resolve_bilingual(const char *src, char *tmp, uint32_t cap) {
    if (!src) return "";
    const char *sep = 0;
    for (const char *p = src; *p; ++p) {
        if (*p == '|') { sep = p; break; }
    }
    if (!sep) return src;
    if (fdl_is_sc()) {
        uint32_t n = (uint32_t)(sep - src);
        if (n >= cap) {
            n = cap - 1u;
            while (n > 0u && (((uint8_t)src[n]) & 0xC0u) == 0x80u) n--;
        }
        for (uint32_t i = 0u; i < n; ++i) tmp[i] = src[i];
        tmp[n] = '\0';
        return tmp;
    }
    return sep + 1;
}

static int32_t estimate_text_px(const char *src, uint8_t sz) {
    char btmp[128];
    const char *s = resolve_bilingual(src, btmp, sizeof(btmp));
    int32_t px = 0;
    uint32_t p = 0u;
    while (s[p]) {
        uint8_t c = (uint8_t)s[p];
        uint32_t clen = (c < 0x80u) ? 1u : ((c & 0xE0u) == 0xC0u ? 2u : ((c & 0xF0u) == 0xE0u ? 3u : 4u));
        int32_t cw = (c < 0x80u) ? (((int32_t)sz * 60) / 100) : (int32_t)sz;
        p += clen;
        px += cw;
    }
    return px;
}

static void fit_cell_text(const char *src, char *dst, uint32_t cap, int32_t max_px, uint8_t sz) {
    char btmp[128];
    const char *s = resolve_bilingual(src, btmp, sizeof(btmp));
    if (!dst || cap < 4u) return;
    int32_t px = 0;
    uint32_t p = 0u, safe_p = 0u;
    int32_t ell_px = ((int32_t)sz * 64) / 100;
    int truncated = 0;
    while (s[p]) {
        uint8_t c = (uint8_t)s[p];
        uint32_t clen = (c < 0x80u) ? 1u : ((c & 0xE0u) == 0xC0u ? 2u : ((c & 0xF0u) == 0xE0u ? 3u : 4u));
        int32_t cw = (c < 0x80u) ? (((int32_t)sz * 60) / 100) : (int32_t)sz;
        if (px + cw > max_px || p + clen >= cap) {
            truncated = 1;
            break;
        }
        if (px + cw + ell_px <= max_px && p + clen + 2u < cap)
            safe_p = p + clen;
        for (uint32_t j = 0u; j < clen && s[p + j]; ++j)
            dst[p + j] = s[p + j];
        p += clen;
        px += cw;
    }
    if (truncated) {
        dst[safe_p] = '.';
        dst[safe_p + 1u] = '.';
        dst[safe_p + 2u] = '\0';
    } else {
        dst[p] = '\0';
    }
}

static void draw_text_ex(int32_t surf_h, int32_t x, int32_t y_pos, uint8_t sz,
                         uint32_t rgba, const char *utf8, int centered) {
    if (!utf8 || !utf8[0] || !fdl_ready()) return;
    char lbuf[128];
    const char *txt = resolve_bilingual(utf8, lbuf, sizeof(lbuf));
    if (!txt[0]) return;
    uint8_t desc[12];
    for (uint32_t i = 0u; i < 12u; ++i) desc[i] = 0u;
    desc[0] = sz;
    desc[1] = sz;
    uint32_t path = centered ? FW_TXT_CREATE_CTR(desc, txt) : FW_TXT_CREATE_LEFT(desc, txt);
    if (!path) return;
    FW_VG_SETI(VG_MATRIX_MODE, (int32_t)VG_MATRIX_PATH_U2S);
    load_base_path_matrix(surf_h);
    FW_VG_TRANSLATE(i32_to_f32(x), i32_to_f32(surf_h - y_pos));
    FW_VG_SCALE(F32_1_0, F32_NEG_1_0);
    (void)FW_TXT_DRAW(desc, path, rgba);
    FW_TXT_RELEASE(path);
    load_base_path_matrix(surf_h);
    FW_VG_SET_PAINT(s_paint_fill, VG_FILL_PATH);
    FW_VG_SET_PAINT(s_paint_stroke, VG_STROKE_PATH);
}

static void draw_text(int32_t surf_h, int32_t x, int32_t y_top, uint8_t sz, uint32_t rgba, const char *utf8) {
    draw_text_ex(surf_h, x, y_top, sz, rgba, utf8, 0);
}

__attribute__((noinline))
static void draw_text_center(int32_t surf_h, int32_t cx, int32_t cy, uint8_t sz, uint32_t rgba, const char *utf8) {
    draw_text_ex(surf_h, cx, cy, sz, rgba, utf8, 1);
}

/* Format INT item (with optional decimal places & unit) into stack buffer */
static void fmt_int_item(const S1UiItem *it, char *buf, uint32_t cap) {
    if (!it || !it->u.num.val || cap < 4u) { if (cap) buf[0] = '\0'; return; }
    int32_t v = *it->u.num.val;
    uint32_t p = 0u;
    if (v < 0) { buf[p++] = '-'; v = -v; }
    else if (it->u.num.min < 0 && v > 0) { buf[p++] = '+'; }

    int8_t dp = it->u.num.dec_places;
    int32_t div = 1;
    for (int8_t d = 0; d < dp && d < 3; ++d) div *= 10;
    int32_t whole = v / div;
    int32_t frac = v % div;

    char tmp[12]; uint32_t n = 0u;
    if (whole == 0) tmp[n++] = '0';
    else while (whole > 0 && n < sizeof(tmp)) { tmp[n++] = (char)('0' + (whole % 10)); whole /= 10; }
    while (n > 0u && p + 1u < cap) buf[p++] = tmp[--n];

    if (dp > 0 && p + 2u < cap) {
        buf[p++] = '.';
        if (dp == 1) buf[p++] = (char)('0' + (frac % 10));
        else {
            buf[p++] = (char)('0' + ((frac / 10) % 10));
            if (p + 1u < cap) buf[p++] = (char)('0' + (frac % 10));
        }
    }
    if (it->u.num.unit && it->u.num.unit[0]) {
        if (p + 1u < cap) buf[p++] = ' ';
        const char *u = it->u.num.unit;
        while (*u && p + 1u < cap) buf[p++] = *u++;
    }
    buf[p] = '\0';
}

/* Scale endpoints, not widths, so adjacent filled paths share an exact edge. */
static int sx(int x) { return (x * s_last_vp_w + 1024 / 2) / 1024; }
static int sy(int y) { return (y * s_last_vp_h + 682 / 2) / 682; }

static void box(int x, int y, int w, int h, uint32_t color) {
    draw_rect(s_last_surf_h, sx(x), sy(y), sx(x + w) - sx(x), sy(y + h) - sy(y), color, VG_FILL_PATH);
}

/* Label bounds are expressed in the same LCD space as their hit rectangles. */
static void draw_cell(int x, int cy, int width, int size, uint32_t color, const char *text, int center) {
    int font = sx(size) < sy(size) ? sx(size) : sy(size);
    if (center)
        draw_text_center(s_last_surf_h, sx(x + width / 2), sy(cy), font, color, text);
    else
        draw_text(s_last_surf_h, sx(x), sy(cy) - font / 2, font, color, text);
}

static void label(int x, int cy, int width, int size, uint32_t color, const char *text, int center) {
    char fit[96];
    fit_cell_text(text, fit, sizeof(fit), width, size);
    draw_cell(x, cy, width, size, color, fit, center);
}

static void shape(int x, int y, const int8_t *points, int n, uint32_t color, int fill) {
    uint8_t seg[11];
    int16_t xy[20];
    if (!points || n < 3 || n > 10) return;
    for (int i = 0; i < n; ++i) {
        seg[i] = i ? SEG_LINE_TO : SEG_MOVE_TO;
        xy[2 * i] = sx(x + points[2 * i]);
        xy[2 * i + 1] = s_last_surf_h - sy(y + points[2 * i + 1]);
    }
    seg[n] = SEG_CLOSE;
    set_paint_rgba(fill ? s_paint_fill : s_paint_stroke, color);
    FW_VG_PATH_DMP(0, VG_PATH_DATATYPE_S_16, F32_1_0, F32_0_0, n + !fill, seg, xy,
                   fill ? VG_FILL_PATH : VG_STROKE_PATH);
}

static void skin_clear(uint32_t rgba) {
    uint32_t clr[4];
    int h = s_evf_half_y ? s_last_vp_h / 2 : s_last_vp_h;
    rgba8_to_f32v(rgba, clr);
    FW_VG_SETFV(VG_CLEAR_COLOR, 4, clr);
    FW_VG_CLEAR(0, s_last_surf_h - h, s_last_vp_w, h);
}

static const S1UiSkinDraw s_draw = {
    .clear = skin_clear, .rect = box, .path = shape, .text = draw_cell, .clip_text = label,
    .translate = resolve_bilingual, .format_int = fmt_int_item
};

static void draw_brand_mark(int32_t surf_h, int32_t x, int32_t y, uint8_t sz) {
    int32_t bh = (int32_t)sz;
    int32_t bw = (sz >= 24u) ? 5 : 4;
    int32_t st = bw + 3;
    draw_rect(surf_h, x,          y + 2, bw, bh - 4, COL_BRAND_RED,  VG_FILL_PATH);
    draw_rect(surf_h, x + st,     y + 2, bw, bh - 4, COL_CYAN,       VG_FILL_PATH);
    draw_rect(surf_h, x + st * 2, y + 2, bw, bh - 4, COL_BRAND_BLUE, VG_FILL_PATH);
    int32_t tx = x + st * 3 + 4;
    draw_text(surf_h, tx, y, sz, COL_WHITE, "LUTISTA");
    draw_text(surf_h, tx + (int32_t)sz * 4 + 4, y, sz, COL_ORANGE, "+");
}

static void draw_brand_mark_centered(int32_t surf_h, int32_t box_x, int32_t box_w,
                                     int32_t box_y, int32_t box_h, uint8_t sz) {
    int32_t bw = (sz >= 24u) ? 5 : 4;
    int32_t st = bw + 3;
    /* Exact visual width of 3 RGB bars + gap + "LUTISTA" + gap + "+" */
    int32_t total_w = st * 3 + 4 + (int32_t)sz * 4 + 4 + ((int32_t)sz * 6) / 10;
    int32_t x = box_x + (box_w - total_w) / 2;
    int32_t y = box_y + (box_h - (int32_t)sz) / 2;
    draw_brand_mark(surf_h, x, y, sz);
}

static void draw_menu_footer(int32_t surf_h, int32_t px, int32_t py, int32_t pw, int32_t ph,
                             int32_t ftr_h, int hi, uint8_t f_sub, uint8_t f_file,
                             uint32_t badge_col, const char *badge,
                             const char *hint, const char *tab_file) {
    int32_t fy = py + ph - ftr_h;

    draw_rect(surf_h, px + 1, fy, pw - 2, ftr_h - 1, COL_BG_HDR, VG_FILL_PATH);
    draw_rect(surf_h, px, fy, pw, 1, COL_BORDER, VG_FILL_PATH);
    draw_text(surf_h, px + 18, fy + (ftr_h - (int32_t)f_sub) / 2, f_sub, badge_col, badge);

    if (hint && hint[0]) {
        draw_text_center(surf_h, px + pw / 2, fy + ftr_h / 2, f_sub, COL_TEXT_MUTED, hint);
    }

    if (tab_file && tab_file[0]) {
        int32_t est_w = estimate_text_px(tab_file, f_file);
        int32_t r_pad = hi ? 16 : 12;
        int32_t fx = px + pw - r_pad - est_w;
        int32_t min_fx = px + pw - (hi ? 240 : 176);
        if (fx < min_fx) fx = min_fx;
        draw_text(surf_h, fx, fy + (ftr_h - (int32_t)f_file) / 2, f_file, COL_TEXT_MUTED, tab_file);
    }
}

/* Keep built-in panel frames off the stack during skin callbacks. */
__attribute__((noinline))
static void render_menu_panel(int32_t surf_h, int32_t vp_w, int32_t vp_h, const S1UiRuntimeState *st) {
    /* Opaque clear strictly inside active raw framebuffer viewport (OpenVG Y=0 is bottom!).
     * On EVF 120fps (s_evf_half_y=1), logical vp_h=1200 maps onto top 600 framebuffer rows. */
    uint32_t clr[4];
    int32_t clr_h = s_evf_half_y ? (vp_h / 2) : vp_h;
    rgba8_to_f32v(COL_BG_DARK, clr);
    FW_VG_SETFV(VG_CLEAR_COLOR, 4, clr);
    FW_VG_CLEAR(0, surf_h - clr_h, vp_w, clr_h);

    int hi = (vp_h >= 900);
    /* Full-bleed edge-to-edge layout: zero wasted outer border margin */
    int32_t px = 0, py = 0, pw = vp_w, ph = vp_h;
    uint8_t f_main  = hi ? 42u : 31u;
    uint8_t f_sub   = hi ? 33u : 24u;
    uint8_t f_brand = hi ? 35u : 25u;
    uint8_t f_tab_a = hi ? 42u : 31u;
    uint8_t f_tab_i = hi ? 35u : 26u;
    uint8_t f_file  = hi ? 28u : 21u;

    draw_rect(surf_h, px, py, pw, ph, COL_BG_PANEL, VG_FILL_PATH);
    draw_rect(surf_h, px, py, pw, ph, COL_BORDER, VG_STROKE_PATH);

    /* Top Header: Centered Brand Cell + Flush Equal-Width Tabs */
    int32_t hdr_h = hi ? 112 : 82;
    int32_t ftr_h = hi ? 64 : 48;
    int32_t brand_w = hi ? 304 : 218;
    draw_rect(surf_h, px + 1, py + 1, pw - 2, hdr_h - 1, COL_BG_HDR, VG_FILL_PATH);
    draw_rect(surf_h, px, py + hdr_h - 1, pw, 1, COL_BORDER, VG_FILL_PATH);
    draw_brand_mark_centered(surf_h, px, brand_w, py, hdr_h, f_brand);
    draw_rect(surf_h, px + brand_w, py + 1, 1, hdr_h - 1, COL_BORDER, VG_FILL_PATH);

    /* Pure-ASCII English 4x10 Grid Text Input Modal */
    const char *txt_title = 0, *txt_buf = 0;
    uint8_t txt_max = 15u, txt_row = 0u, txt_col = 0u;
    if (s1_ui_get_text_input_state(&txt_title, &txt_buf, &txt_max, &txt_row, &txt_col)) {
        static const char k_grid[40] = {
            '0','1','2','3','4','5','6','7','8','9',
            'A','B','C','D','E','F','G','H','I','J',
            'K','L','M','N','O','P','Q','R','S','T',
            'U','V','W','X','Y','Z','_','-','<','#'
        };
        draw_text(surf_h, px + brand_w + 24, py + (hdr_h - (int32_t)f_tab_a) / 2,
                  f_tab_a, COL_ORANGE, txt_title);
        draw_text_center(surf_h, px + pw - (hi ? 126 : 90), py + hdr_h / 2,
                         f_sub, COL_TEXT_MUTED, "ASCII ONLY");

        /* Live text box (shortened on right for Aa case-toggle button) */
        int txt_lower = s1_ui_get_text_input_lower();
        int32_t bx = px + (hi ? 44 : 28);
        int32_t bw = pw - (hi ? 88 : 56);
        int32_t by = py + hdr_h + (hi ? 24 : 16);
        int32_t bh = hi ? 74 : 52;
        int32_t gap = hi ? 8 : 6;
        int32_t case_w = hi ? 148 : 104;
        int32_t inp_w  = bw - case_w - gap;
        int32_t case_x = bx + inp_w + gap;
        draw_rect(surf_h, bx, by, inp_w, bh, COL_BG_DARK, VG_FILL_PATH);
        draw_rect(surf_h, bx, by, inp_w, bh, COL_ORANGE, VG_STROKE_PATH);

        draw_rect(surf_h, case_x, by, case_w, bh, txt_lower ? COL_CYAN_TINT : COL_BG_HDR, VG_FILL_PATH);
        draw_rect(surf_h, case_x, by, case_w, bh, txt_lower ? COL_CYAN : COL_BORDER, VG_STROKE_PATH);
        draw_text_center(surf_h, case_x + case_w / 2, by + bh / 2, f_sub,
                         txt_lower ? COL_CYAN : COL_WHITE, txt_lower ? "a-z 小写" : "A-Z 大写");

        char disp_buf[32];
        uint32_t dl = 0u;
        while (txt_buf && txt_buf[dl] && dl < 28u) { disp_buf[dl] = txt_buf[dl]; dl++; }
        disp_buf[dl++] = '_';
        disp_buf[dl] = '\0';
        draw_text(surf_h, bx + 20, by + (bh - (int32_t)f_main) / 2, f_main, COL_WHITE, disp_buf);

        /* 4x10 Key Grid */
        int32_t gx = bx;
        int32_t gy = by + bh + (hi ? 24 : 16);
        int32_t cw = (bw - gap * 9) / 10;
        int32_t ch = (ph - hdr_h - ftr_h - bh - (hi ? 88 : 60) - gap * 3) / 4;

        for (uint8_t r = 0u; r < 4u; ++r) {
            for (uint8_t c = 0u; c < 10u; ++c) {
                uint32_t idx = (uint32_t)r * 10u + (uint32_t)c;
                int sel = (r == txt_row && c == txt_col);
                int32_t cx = gx + (int32_t)c * (cw + gap);
                int32_t cy = gy + (int32_t)r * (ch + gap);
                uint32_t bg = sel ? COL_ORANGE : (idx == 39u ? COL_CYAN_TINT : COL_BG_HDR);
                uint32_t bd = sel ? COL_ORANGE : (idx == 39u ? COL_CYAN : COL_BORDER);
                uint32_t tc = sel ? COL_BLACK  : (idx == 39u ? COL_CYAN : COL_WHITE);
                draw_rect(surf_h, cx, cy, cw, ch, bg, VG_FILL_PATH);
                draw_rect(surf_h, cx, cy, cw, ch, bd, VG_STROKE_PATH);
                if (idx == 38u) {
                    draw_text_center(surf_h, cx + cw / 2, cy + ch / 2, f_sub, tc, "DEL");
                } else if (idx == 39u) {
                    draw_text_center(surf_h, cx + cw / 2, cy + ch / 2, f_sub, tc, "OK");
                } else {
                    char ch_disp = k_grid[idx];
                    if (txt_lower && ch_disp >= 'A' && ch_disp <= 'Z') ch_disp = (char)(ch_disp + 32);
                    char chs[2] = { ch_disp, '\0' };
                    draw_text_center(surf_h, cx + cw / 2, cy + ch / 2, f_main, tc, chs);
                }
            }
        }

        draw_menu_footer(surf_h, px, py, pw, ph, ftr_h, hi, f_sub, f_file,
                         COL_ORANGE, "INPUT",
                         "方向键:选字  SET:输入/OK  DISP:大小写  Fn1:退格  BACK:取消|Dir:Move  SET:Type  DISP:Case  BACK:Cancel",
                         s1_ui_get_tab_file(st->active_tab));
        return;
    }

    uint16_t pcur = 0u;
    const S1UiItem *picker = s1_ui_get_active_picker(&pcur);

    if (picker != 0) {
        /* Expanded S1_UI_PICKER Full-List Header */
        uint16_t pcnt = s1_ui_picker_count(picker);
        int32_t active_val = (picker->type == S1_UI_ENUM)
            ? (picker->u.enm.val ? *picker->u.enm.val : 0)
            : (picker->u.picker.val ? *picker->u.picker.val : 0);
        draw_text(surf_h, px + brand_w + 24, py + (hdr_h - (int32_t)f_tab_a) / 2,
                  f_tab_a, COL_ORANGE, picker->label);
        char cbuf[20];
        uint32_t cp = 0u;
        uint32_t n1 = (uint32_t)pcur + 1u;
        uint32_t n2 = (uint32_t)pcnt;
        if (n1 >= 10u) cbuf[cp++] = (char)('0' + (n1 / 10u) % 10u);
        cbuf[cp++] = (char)('0' + (n1 % 10u));
        cbuf[cp++] = ' '; cbuf[cp++] = '/'; cbuf[cp++] = ' ';
        if (n2 >= 10u) cbuf[cp++] = (char)('0' + (n2 / 10u) % 10u);
        cbuf[cp++] = (char)('0' + (n2 % 10u));
        cbuf[cp] = '\0';
        draw_text(surf_h, px + pw - (hi ? 150 : 108), py + (hdr_h - (int32_t)f_tab_i) / 2,
                  f_tab_i, COL_CYAN, cbuf);

        /* Scrollable 7-row Hairline-Separated Picker List */
        uint16_t win_start = 0u;
        if (pcnt > S1_UI_ROWS_PER_PAGE) {
            int32_t ws = (int32_t)pcur - 3;
            if (ws < 0) ws = 0;
            if (ws > (int32_t)(pcnt - S1_UI_ROWS_PER_PAGE)) ws = (int32_t)(pcnt - S1_UI_ROWS_PER_PAGE);
            win_start = (uint16_t)ws;
        }
        int32_t list_y = py + hdr_h + 6;
        int32_t list_h = ph - hdr_h - ftr_h - 12;
        int32_t row_h = list_h / (int32_t)S1_UI_ROWS_PER_PAGE;
        int32_t lx = px + 2, lw = pw - (pcnt > S1_UI_ROWS_PER_PAGE ? 26 : 4);

        for (uint16_t r = 0u; r < S1_UI_ROWS_PER_PAGE && (win_start + r) < pcnt; ++r) {
            uint16_t idx = (uint16_t)(win_start + r);
            int sel = (idx == pcur);
            int is_act = ((int32_t)idx == active_val);
            int32_t ry = list_y + (int32_t)r * row_h;

            if (r > 0u)
                draw_rect(surf_h, lx + 18, ry, lw - 36, 1, COL_BORDER, VG_FILL_PATH);
            if (sel) {
                draw_rect(surf_h, lx, ry + 1, lw, row_h - 2, COL_BG_ROW_SEL, VG_FILL_PATH);
                draw_rect(surf_h, lx, ry + 8, 5, row_h - 16, COL_ORANGE, VG_FILL_PATH);
            }

            int32_t ty = ry + (row_h - (int32_t)f_main) / 2;
            char idx_buf[8];
            uint32_t d = (uint32_t)idx + 1u;
            idx_buf[0] = (char)('0' + (d / 10u) % 10u);
            idx_buf[1] = (char)('0' + (d % 10u));
            idx_buf[2] = '\0';
            draw_text(surf_h, lx + 26, ty + 2, f_sub, sel ? COL_ORANGE : COL_TEXT_MUTED, idx_buf);

            char lbuf[64];
            s1_ui_picker_label(picker, idx, lbuf, sizeof(lbuf));
            draw_text(surf_h, lx + (hi ? 100 : 74), ty, f_main,
                      sel ? COL_WHITE : (is_act ? COL_CYAN : COL_TEXT_DIM), lbuf);

            if (is_act) {
                int32_t bw = hi ? 156 : 112;
                int32_t bx = lx + lw - bw - 22;
                draw_rect(surf_h, bx, ry + 12, bw, row_h - 24, COL_CYAN_TINT, VG_FILL_PATH);
                draw_rect(surf_h, bx, ry + 12, bw, row_h - 24, COL_CYAN, VG_STROKE_PATH);
                draw_text_center(surf_h, bx + bw / 2, ry + row_h / 2, f_sub, COL_CYAN, "当前|ACTIVE");
            }
        }

        /* Vertical Scrollbar Rail when list > 7 items */
        if (pcnt > S1_UI_ROWS_PER_PAGE) {
            int32_t sx = px + pw - 16;
            draw_rect(surf_h, sx, list_y + 4, 5, list_h - 8, COL_BORDER, VG_FILL_PATH);
            int32_t th = ((list_h - 8) * (int32_t)S1_UI_ROWS_PER_PAGE) / (int32_t)pcnt;
            if (th < 24) th = 24;
            int32_t ty_s = list_y + 4 + (((list_h - 8 - th) * (int32_t)win_start) / (int32_t)(pcnt - S1_UI_ROWS_PER_PAGE));
            draw_rect(surf_h, sx, ty_s, 5, th, COL_ORANGE, VG_FILL_PATH);
        }

        /* Picker Footer */
        draw_menu_footer(surf_h, px, py, pw, ph, ftr_h, hi, f_sub, f_file,
                         COL_ORANGE, "LIST",
                         "上下:选择  SET:应用  BACK:取消|UP/DN:Select  SET:Apply  BACK:Cancel",
                         s1_ui_get_tab_file(st->active_tab));
        return;
    }

    int tab_foc = s1_ui_is_tab_focused();
    const char *sub_title = s1_ui_get_subpage_title();
    if (sub_title != 0) {
        draw_text(surf_h, px + brand_w + 24, py + (hdr_h - (int32_t)f_tab_a) / 2,
                  f_tab_a, COL_ORANGE, sub_title);
    } else {
        uint8_t total_tabs = (uint8_t)(st->plugin_count + 1u);
        int32_t avail_w = pw - brand_w;
        int32_t tab_w = hi ? 248 : 182;
        if (total_tabs > 0u && (int32_t)total_tabs * tab_w > avail_w)
            tab_w = avail_w / (int32_t)total_tabs;
        int32_t tx = px + brand_w;

        for (uint8_t t = 0u; t < total_tabs && tx + tab_w <= px + pw + 4; ++t) {
            int active = (t == st->active_tab);
            if (active && tab_foc) {
                /* Focused Tab style: flush full-height solid Movie Orange + centered white text */
                draw_rect(surf_h, tx, py + 1, tab_w, hdr_h - 1, COL_ORANGE, VG_FILL_PATH);
                draw_text_center(surf_h, tx + tab_w / 2, py + hdr_h / 2, f_tab_a, COL_WHITE, s1_ui_get_tab_title(t));
            } else if (active) {
                /* Current Page Tab style: top orange accent bar + seamless body fill extending into list! */
                draw_rect(surf_h, tx, py + 1, tab_w, hdr_h + 1, COL_BG_PANEL, VG_FILL_PATH);
                draw_rect(surf_h, tx, py + 1, tab_w, 5, COL_ORANGE, VG_FILL_PATH);
                draw_rect(surf_h, tx, py + 6, 1, hdr_h - 6, COL_BORDER, VG_FILL_PATH);
                draw_rect(surf_h, tx + tab_w - 1, py + 6, 1, hdr_h - 6, COL_BORDER, VG_FILL_PATH);
                draw_text_center(surf_h, tx + tab_w / 2, py + hdr_h / 2 + 2, f_tab_a, COL_WHITE, s1_ui_get_tab_title(t));
            } else {
                /* Inactive Tab: flush header bg + right vertical hairline divider + centered muted text */
                draw_rect(surf_h, tx + tab_w - 1, py + 1, 1, hdr_h - 1, COL_BORDER, VG_FILL_PATH);
                draw_text_center(surf_h, tx + tab_w / 2, py + hdr_h / 2, f_tab_i, COL_TEXT_MUTED, s1_ui_get_tab_title(t));
            }
            tx += tab_w;
        }
    }

    /* Middle 7-Row Hairline-Separated List (no individual item boxes!) */
    const S1UiItem *items[S1_UI_MAX_MERGED_ITEMS];
    uint16_t cnt = s1_ui_get_active_items(items, S1_UI_MAX_MERGED_ITEMS);
    uint16_t cur = s1_ui_get_active_cursor();
    uint16_t win_start = 0u;
    if (cnt > S1_UI_ROWS_PER_PAGE) {
        int32_t ws = (int32_t)cur - 3;
        if (ws < 0) ws = 0;
        if (ws > (int32_t)(cnt - S1_UI_ROWS_PER_PAGE)) ws = (int32_t)(cnt - S1_UI_ROWS_PER_PAGE);
        win_start = (uint16_t)ws;
    }

    int32_t list_y = py + hdr_h + 6;
    int32_t list_h = ph - hdr_h - ftr_h - 12;
    int32_t row_h = list_h / (int32_t)S1_UI_ROWS_PER_PAGE;
    int32_t lx = px + 2, lw = pw - 4;

    for (uint16_t r = 0u; r < S1_UI_ROWS_PER_PAGE && (win_start + r) < cnt; ++r) {
        uint16_t idx = (uint16_t)(win_start + r);
        const S1UiItem *it = items[idx];
        int sel = (!tab_foc && idx == cur);
        int32_t ry = list_y + (int32_t)r * row_h;

        /* Single thin hairline separator between items */
        if (r > 0u)
            draw_rect(surf_h, lx + 18, ry, lw - 36, 1, COL_BORDER, VG_FILL_PATH);

        if (sel) {
            draw_rect(surf_h, lx, ry + 1, lw, row_h - 2, COL_BG_ROW_SEL, VG_FILL_PATH);
            draw_rect(surf_h, lx, ry + 8, 5, row_h - 16, COL_ORANGE, VG_FILL_PATH);
        }

        int32_t ty = ry + (row_h - (int32_t)f_main) / 2;
        int32_t ty_sub = ry + (row_h - (int32_t)f_sub) / 2;
        draw_text(surf_h, lx + 26, ty, f_main,
                  (it->type == S1_UI_INFO) ? COL_TEXT_MUTED : (sel ? COL_WHITE : COL_TEXT_DIM),
                  it->label);

        /* Right-aligned value widget */
        int32_t vx = lx + lw - (hi ? 470 : 330);
        char vbuf[64];
        char fit_v[64];
        vbuf[0] = '\0';
        fit_v[0] = '\0';

        if (it->type == S1_UI_TOGGLE && it->u.toggle.val) {
            int on = (*it->u.toggle.val != 0);
            int32_t bw = hi ? 170 : 120;
            int32_t bx = lx + lw - bw - 24;
            draw_rect(surf_h, bx, ry + 11, bw, row_h - 22, on ? COL_CYAN_TINT : COL_BG_DARK, VG_FILL_PATH);
            draw_rect(surf_h, bx, ry + 11, bw, row_h - 22, on ? COL_CYAN : COL_BORDER, VG_STROKE_PATH);
            draw_text_center(surf_h, bx + bw / 2, ry + row_h / 2, f_sub, on ? COL_CYAN : COL_TEXT_MUTED, on ? "ON" : "OFF");
        } else if (it->type == S1_UI_ENUM && it->u.enm.val && it->u.enm.opts && it->u.enm.count > 0u) {
            int32_t vi = *it->u.enm.val;
            if (vi < 0 || vi >= (int32_t)it->u.enm.count) vi = 0;
            if (it->u.enm.count > 2u) {
                fit_cell_text(it->u.enm.opts[vi], fit_v, sizeof(fit_v), (lx + lw - 52) - vx, f_sub);
                draw_text(surf_h, vx, ty_sub, f_sub, sel ? COL_ORANGE : COL_WHITE, fit_v);
                draw_text(surf_h, lx + lw - 40, ty_sub, f_sub, sel ? COL_ORANGE : COL_TEXT_MUTED, ">");
            } else {
                int32_t ind_x = lx + lw - (hi ? 58 : 48);
                fit_cell_text(it->u.enm.opts[vi], fit_v, sizeof(fit_v), (ind_x - 10) - vx, f_sub);
                draw_text(surf_h, vx, ty_sub, f_sub, sel ? COL_ORANGE : COL_WHITE, fit_v);
                draw_text(surf_h, ind_x, ty_sub, f_sub, sel ? COL_ORANGE : COL_TEXT_MUTED, "<>");
            }
        } else if (it->type == S1_UI_PICKER && it->u.picker.val) {
            uint16_t pcnt = s1_ui_picker_count(it);
            int32_t vi = *it->u.picker.val;
            if (pcnt > 0u && (vi < 0 || vi >= (int32_t)pcnt)) vi = 0;
            s1_ui_picker_label(it, (uint16_t)vi, vbuf, sizeof(vbuf));
            fit_cell_text(vbuf, fit_v, sizeof(fit_v), (lx + lw - 52) - vx, f_sub);
            draw_text(surf_h, vx, ty_sub, f_sub, sel ? COL_ORANGE : COL_WHITE, fit_v);
            draw_text(surf_h, lx + lw - 40, ty_sub, f_sub, sel ? COL_ORANGE : COL_TEXT_MUTED, ">");
        } else if (it->type == S1_UI_INT && it->u.num.val) {
            int32_t bar_w = hi ? 224 : 150;
            int32_t bar_x = vx - (hi ? 20 : 10);
            int32_t bar_y = ry + row_h / 2;
            int32_t span = it->u.num.max - it->u.num.min;
            int32_t fill = (span > 0) ? (((*it->u.num.val - it->u.num.min) * bar_w) / span) : 0;
            if (fill < 0) fill = 0;
            if (fill > bar_w) fill = bar_w;
            draw_rect(surf_h, bar_x, bar_y - 3, bar_w, 6, COL_BORDER, VG_FILL_PATH);
            draw_rect(surf_h, bar_x, bar_y - 3, fill, 6, COL_CYAN, VG_FILL_PATH);
            draw_rect(surf_h, bar_x + fill - 5, bar_y - 13, 10, 26, sel ? COL_ORANGE : COL_WHITE, VG_FILL_PATH);
            fmt_int_item(it, vbuf, sizeof(vbuf));
            draw_text(surf_h, bar_x + bar_w + 18, ty_sub, f_sub, sel ? COL_ORANGE : COL_WHITE, vbuf);
        } else if (it->type == S1_UI_ACTION) {
            int cfm = s1_ui_is_confirming(it);
            int32_t bw = hi ? 216 : 148;
            int32_t bx = lx + lw - bw - 24;
            draw_rect(surf_h, bx, ry + 11, bw, row_h - 22,
                      cfm ? COL_RED : (sel ? COL_ORANGE : COL_BG_HDR), VG_FILL_PATH);
            draw_text_center(surf_h, bx + bw / 2, ry + row_h / 2, f_sub,
                             cfm ? COL_WHITE : (sel ? COL_BLACK : COL_TEXT_DIM),
                             cfm ? "确认|CONFIRM" : (it->u.action.btn_text ? it->u.action.btn_text : "RUN"));
        } else if (it->type == S1_UI_SUBPAGE) {
            if (it->u.subpage.fmt_summary) it->u.subpage.fmt_summary(vbuf, sizeof(vbuf));
            fit_cell_text(vbuf[0] ? vbuf : "SUB", fit_v, sizeof(fit_v), (lx + lw - 52) - vx, f_sub);
            draw_text(surf_h, vx, ty_sub, f_sub, sel ? COL_ORANGE : COL_TEXT_MUTED, fit_v);
            draw_text(surf_h, lx + lw - 40, ty_sub, f_sub, sel ? COL_ORANGE : COL_TEXT_MUTED, ">");
        } else if (it->type == S1_UI_INFO) {
            if (it->u.info.fmt_value) it->u.info.fmt_value(vbuf, sizeof(vbuf));
            int32_t lbl_end = lx + 26 + estimate_text_px(it->label, f_main) + (hi ? 36 : 24);
            int32_t min_ix = lx + (hi ? 300 : 210);
            if (lbl_end > min_ix) min_ix = lbl_end;
            int32_t right_edge = lx + lw - 24;
            int32_t avail_w = right_edge - min_ix;
            if (avail_w > 32) {
                fit_cell_text(vbuf, fit_v, sizeof(fit_v), avail_w, f_sub);
                int32_t est_w = estimate_text_px(fit_v, f_sub);
                int32_t ix = right_edge - est_w;
                if (ix < min_ix) ix = min_ix;
                draw_text(surf_h, ix, ty_sub, f_sub, COL_CYAN, fit_v);
            }
        }
    }

    /* Bottom Telemetry Bar (Left badge | Centered hints | Right plugin filename) */
    uint32_t    ftr_col  = (sub_title || tab_foc) ? COL_ORANGE : COL_CYAN;
    const char *ftr_tag  = sub_title ? "SUB" : (tab_foc ? "TABS" : "CORE OK");
    const char *ftr_hint = sub_title
        ? "上下:选择  左右:调值  SET:展开  BACK:返回|UP/DN:Item  L/R:Val  SET:Open  BACK:Back"
        : (tab_foc ? "左右:切Tab  下/SET:进列表  BACK:退|L/R:Switch Tab  DN/SET:Items  BACK:Exit"
                   : "上到顶:切Tab  左右:调值  SET:展开  BACK:退|UP:Tabs  L/R:Val  SET:Open  BACK:Exit");
    draw_menu_footer(surf_h, px, py, pw, ph, ftr_h, hi, f_sub, f_file,
                     ftr_col, ftr_tag, ftr_hint, s1_ui_get_tab_file(st->active_tab));
}

__attribute__((noinline))
static void render_two_row_float(int32_t surf_h, int32_t vp_w, int32_t vp_h, const S1UiRuntimeState *st) {
    if (st->disp_peek) return; /* DISP temporary peek: 100% pure live view! */
    const S1UiItem *items[S1_UI_MAX_MERGED_ITEMS];
    uint16_t cnt = s1_ui_get_active_items(items, S1_UI_MAX_MERGED_ITEMS);
    if (cnt == 0u) return;
    uint16_t cur = s1_ui_get_active_cursor();
    if (cur >= cnt) cur = 0u;
    const S1UiItem *act = items[cur];

    int hi = (vp_h >= 900);
    uint8_t f_main = hi ? 34u : 26u;
    uint8_t f_sub  = hi ? 26u : 20u;

    int32_t mx = hi ? 40 : 20;
    int32_t fw = vp_w - mx * 2;
    int32_t hdr_h = hi ? 54 : 38;
    int32_t r1_h  = hi ? 100 : 72;
    int32_t r2_h  = hi ? 96 : 68;
    int32_t fh    = hdr_h + r1_h + r2_h;
    /* Sit cleanly above Panasonic's bottom exposure telemetry bar (y~620..675 on 1024x682 LCD) */
    int32_t bot_gap = (vp_h <= 720) ? 70 : (vp_h / 10);
    int32_t fy    = vp_h - fh - bot_gap;

    /* Translucent backdrop + Movie Orange border */
    draw_rect(surf_h, mx, fy, fw, fh, COL_BG_FLOAT, VG_FILL_PATH);
    draw_rect(surf_h, mx, fy, fw, fh, COL_ORANGE, VG_STROKE_PATH);

    int r2_foc = s1_ui_is_float_row2_focused();

    /* Micro Header (VAL focus badge when Row 2 active + touch [X] close button) */
    draw_brand_mark(surf_h, mx + 14, fy + (hdr_h - (int32_t)f_sub) / 2, f_sub);
    draw_text(surf_h, mx + (hi ? 265 : 190), fy + (hdr_h - (int32_t)f_sub) / 2,
              f_sub, COL_ORANGE, s1_ui_get_tab_file(st->active_float_idx));
    if (r2_foc)
        draw_text(surf_h, mx + (hi ? 440 : 320), fy + (hdr_h - (int32_t)f_sub) / 2,
                  f_sub, COL_CYAN, "VAL");
    int32_t close_w = hi ? 78 : 56;
    int r2_is_toggle = (act->type == S1_UI_TOGGLE ||
                        (act->type == S1_UI_ENUM && act->u.enm.count <= 2u) ||
                        act->type == S1_UI_ACTION);
    const char *flt_hint =
        !r2_foc      ? "左右:切项  下/SET:调值  BACK:退|L/R:Tab  DN/SET:Val  BACK:Exit"
        : r2_is_toggle ? "左右/SET:切  上:回顶栏  BACK:退|L/R/SET:Set  UP:Tab  BACK:Exit"
                       : "左右:调值  上/SET:回顶栏  BACK:退|L/R:Val  UP/SET:Tab  BACK:Exit";
    draw_text(surf_h, mx + (hi ? 545 : 395), fy + (hdr_h - (int32_t)f_sub) / 2,
              f_sub, COL_TEXT_MUTED, flt_hint);
    draw_rect(surf_h, mx + fw - close_w, fy + 4, close_w - 6, hdr_h - 8, COL_BG_HDR, VG_FILL_PATH);
    draw_rect(surf_h, mx + fw - close_w, fy + 4, close_w - 6, hdr_h - 8, COL_BORDER, VG_STROKE_PATH);
    draw_text_center(surf_h, mx + fw - close_w / 2 - 3, fy + hdr_h / 2, f_sub, COL_TEXT_DIM, "X");
    draw_rect(surf_h, mx, fy + hdr_h - 1, fw, 1, COL_BORDER, VG_FILL_PATH);

    /* Row 1: Fixed 5-Column Tab Bar (visually unified with Main Menu Top Tab Bar!) */
    int32_t r1_y = fy + hdr_h;
    int32_t r2_y = r1_y + r1_h;
    const uint16_t R1_SLOTS = 5u;
    uint16_t r1_vis = (cnt > R1_SLOTS) ? R1_SLOTS : cnt;
    int32_t r1_w0 = 0;
    if (cnt > R1_SLOTS) {
        r1_w0 = (int32_t)cur - 2;
        if (r1_w0 < 0) r1_w0 = 0;
        if (r1_w0 > (int32_t)(cnt - R1_SLOTS)) r1_w0 = (int32_t)(cnt - R1_SLOTS);
    }
    int32_t r1_pad = 24; /* Constant arrow gutter so column x/w never shifts */
    if (r1_w0 > 0)
        draw_text_center(surf_h, mx + 12, r1_y + r1_h / 2, f_sub, COL_ORANGE, "<");
    if (r1_w0 + (int32_t)r1_vis < (int32_t)cnt)
        draw_text_center(surf_h, mx + fw - 12, r1_y + r1_h / 2, f_sub, COL_ORANGE, ">");

    /* Draw Row 2 backdrop & divider BEFORE seamless Row 1 active-tab extension */
    draw_rect(surf_h, mx, r2_y, fw, r2_h, COL_BG_FLOAT_R2, VG_FILL_PATH);
    draw_rect(surf_h, mx, r2_y, fw, 1, COL_BORDER, VG_FILL_PATH);
    if (r2_foc)
        draw_rect(surf_h, mx + 2, r2_y + 8, 5, r2_h - 16, COL_ORANGE, VG_FILL_PATH);

    int32_t inner_x = mx + r1_pad;
    int32_t inner_w = fw - r1_pad * 2;
    int32_t col_w = inner_w / (int32_t)R1_SLOTS;
    for (uint16_t k = 0u; k < r1_vis; ++k) {
        uint16_t i = (uint16_t)(r1_w0 + (int32_t)k);
        int sel = (i == cur);
        int32_t cx = inner_x + (int32_t)k * col_w;
        int32_t cw = col_w;
        if (sel && !r2_foc) {
            /* Row 1 Tab focused: flush solid Movie Orange tab (matches Main Menu focused tab!) */
            draw_rect(surf_h, cx, r1_y, cw, r1_h, COL_ORANGE, VG_FILL_PATH);
        } else if (sel && r2_foc) {
            /* Row 2 focused: top orange accent line + seamless extension down into Row 2! */
            draw_rect(surf_h, cx, r1_y, cw, r1_h + 2, COL_BG_FLOAT_R2, VG_FILL_PATH);
            draw_rect(surf_h, cx, r1_y, cw, 4, COL_ORANGE, VG_FILL_PATH);
            draw_rect(surf_h, cx, r1_y + 4, 1, r1_h - 4, COL_BORDER, VG_FILL_PATH);
            draw_rect(surf_h, cx + cw - 1, r1_y + 4, 1, r1_h - 4, COL_BORDER, VG_FILL_PATH);
        } else if (k > 0u) {
            draw_rect(surf_h, cx, r1_y, 1, r1_h, COL_BORDER, VG_FILL_PATH);
        }
        uint32_t lbl_col = sel ? COL_WHITE : COL_TEXT_MUTED;
        uint32_t val_col = (sel && !r2_foc) ? COL_BLACK : (sel ? COL_ORANGE : COL_TEXT_MUTED);
        draw_text(surf_h, cx + 10, r1_y + 8, f_sub, lbl_col, items[i]->label);

        char sv[36]; sv[0] = '\0';
        int is_on = 0;
        if (items[i]->type == S1_UI_TOGGLE && items[i]->u.toggle.val) {
            is_on = (*items[i]->u.toggle.val != 0);
            sv[0] = 'O'; sv[1] = is_on ? 'N' : 'F'; sv[2] = is_on ? '\0' : 'F'; sv[3] = '\0';
        } else if (items[i]->type == S1_UI_ENUM && items[i]->u.enm.val && items[i]->u.enm.opts) {
            int32_t vi = *items[i]->u.enm.val;
            if (vi >= 0 && vi < (int32_t)items[i]->u.enm.count) {
                char fit[36];
                fit_cell_text(items[i]->u.enm.opts[vi], fit, sizeof(fit), cw - 16, f_sub);
                draw_text(surf_h, cx + 10, r1_y + r1_h / 2 + 2, f_sub, val_col, fit);
            }
        } else if (items[i]->type == S1_UI_PICKER && items[i]->u.picker.val) {
            uint16_t pcnt = s1_ui_picker_count(items[i]);
            int32_t vi = *items[i]->u.picker.val;
            if (pcnt > 0u && (vi < 0 || vi >= (int32_t)pcnt)) vi = 0;
            s1_ui_picker_label(items[i], (uint16_t)vi, sv, sizeof(sv));
        } else if (items[i]->type == S1_UI_INT) {
            fmt_int_item(items[i], sv, sizeof(sv));
        }
        if (sv[0]) {
            char fit[36];
            fit_cell_text(sv, fit, sizeof(fit), cw - 16, f_sub);
            draw_text(surf_h, cx + 10, r1_y + r1_h / 2 + 2, f_sub,
                      sel ? val_col : (is_on ? COL_CYAN : COL_TEXT_MUTED), fit);
        }
    }

    /* Row 2: Concrete Choices / Value Editor (Fixed 4-pill width for zero size jump!) */
    int32_t ty2 = r2_y + (r2_h - (int32_t)f_sub) / 2;
    const int32_t R2_SIDE_PAD = 28;
    const int32_t R2_PILL_GAP = 8;
    const int32_t R2_PILL_W   = (fw - R2_SIDE_PAD * 2 - 3 * R2_PILL_GAP) / 4;
    uint32_t pill_act_bg = r2_foc ? COL_ORANGE : COL_CYAN_TINT;
    uint32_t pill_act_bd = r2_foc ? COL_ORANGE : COL_CYAN;
    uint32_t pill_act_tc = r2_foc ? COL_BLACK  : COL_CYAN;

    if (act->type == S1_UI_TOGGLE && act->u.toggle.val) {
        int on = (*act->u.toggle.val != 0);
        int32_t bx = mx + R2_SIDE_PAD, bw = R2_PILL_W;
        draw_rect(surf_h, bx, r2_y + 10, bw, r2_h - 20, !on ? pill_act_bg : COL_BG_DARK, VG_FILL_PATH);
        draw_rect(surf_h, bx, r2_y + 10, bw, r2_h - 20, !on ? pill_act_bd : COL_BORDER, VG_STROKE_PATH);
        draw_text_center(surf_h, bx + bw / 2, r2_y + r2_h / 2, f_sub, !on ? pill_act_tc : COL_TEXT_MUTED, "OFF 关闭|OFF");
        draw_rect(surf_h, bx + bw + R2_PILL_GAP, r2_y + 10, bw, r2_h - 20, on ? pill_act_bg : COL_BG_DARK, VG_FILL_PATH);
        draw_rect(surf_h, bx + bw + R2_PILL_GAP, r2_y + 10, bw, r2_h - 20, on ? pill_act_bd : COL_BORDER, VG_STROKE_PATH);
        draw_text_center(surf_h, bx + bw + R2_PILL_GAP + bw / 2, r2_y + r2_h / 2, f_sub, on ? pill_act_tc : COL_TEXT_MUTED, "ON 开启|ON");
        draw_text(surf_h, mx + fw - (hi ? 180 : 135), ty2, f_sub, on ? COL_CYAN : COL_TEXT_MUTED, on ? "ACTIVE" : "BYPASS");
    } else if ((act->type == S1_UI_ENUM && act->u.enm.val && act->u.enm.opts && act->u.enm.count > 0u) ||
               (act->type == S1_UI_PICKER && act->u.picker.val)) {
        uint16_t n_opts = (act->type == S1_UI_ENUM) ? act->u.enm.count : s1_ui_picker_count(act);
        if (n_opts > 0u) {
            int32_t vi = (act->type == S1_UI_ENUM) ? *act->u.enm.val : *act->u.picker.val;
            if (vi < 0 || vi >= (int32_t)n_opts) vi = 0;
            uint16_t max_vis = (n_opts > 4u) ? 4u : n_opts;
            int32_t w0 = 0;
            if (n_opts > max_vis) {
                w0 = vi - 1;
                if (w0 < 0) w0 = 0;
                if (w0 > (int32_t)(n_opts - max_vis)) w0 = (int32_t)(n_opts - max_vis);
            }
            if (w0 > 0)
                draw_text_center(surf_h, mx + 14, r2_y + r2_h / 2, f_sub, COL_ORANGE, "<");
            if (w0 + (int32_t)max_vis < (int32_t)n_opts)
                draw_text_center(surf_h, mx + fw - 14, r2_y + r2_h / 2, f_sub, COL_ORANGE, ">");

            int32_t px = mx + R2_SIDE_PAD;
            int32_t pw = R2_PILL_W;
            for (uint16_t k = 0u; k < max_vis; ++k) {
                uint16_t e = (uint16_t)(w0 + (int32_t)k);
                int picked = ((int32_t)e == vi);
                draw_rect(surf_h, px, r2_y + 10, pw, r2_h - 20, picked ? pill_act_bg : COL_BG_DARK, VG_FILL_PATH);
                draw_rect(surf_h, px, r2_y + 10, pw, r2_h - 20, picked ? pill_act_bd : COL_BORDER, VG_STROKE_PATH);
                char ebuf[40];
                if (act->type == S1_UI_ENUM) {
                    char fit2[40];
                    fit_cell_text(act->u.enm.opts[e], fit2, sizeof(fit2), pw - 12, f_sub);
                    draw_text_center(surf_h, px + pw / 2, r2_y + r2_h / 2, f_sub,
                                     picked ? pill_act_tc : COL_TEXT_DIM, fit2);
                } else {
                    s1_ui_picker_label(act, e, ebuf, sizeof(ebuf));
                    char fit2[40];
                    fit_cell_text(ebuf, fit2, sizeof(fit2), pw - 12, f_sub);
                    draw_text_center(surf_h, px + pw / 2, r2_y + r2_h / 2, f_sub,
                                     picked ? pill_act_tc : COL_TEXT_DIM, fit2);
                }
                px += pw + R2_PILL_GAP;
            }
        }
    } else if (act->type == S1_UI_INT && act->u.num.val) {
        int32_t bar_x = mx + 32;
        int32_t bar_w = fw - (hi ? 260 : 195);
        int32_t bar_y = r2_y + r2_h / 2;
        int32_t span = act->u.num.max - act->u.num.min;
        int32_t fill = (span > 0) ? (((*act->u.num.val - act->u.num.min) * bar_w) / span) : 0;
        if (fill < 0) fill = 0;
        if (fill > bar_w) fill = bar_w;
        draw_rect(surf_h, bar_x, bar_y - 3, bar_w, 6, COL_BORDER, VG_FILL_PATH);
        draw_rect(surf_h, bar_x, bar_y - 3, fill, 6, COL_CYAN, VG_FILL_PATH);
        draw_rect(surf_h, bar_x + fill - 5, bar_y - 13, 10, 26, r2_foc ? COL_ORANGE : COL_WHITE, VG_FILL_PATH);
        char vbuf[32];
        fmt_int_item(act, vbuf, sizeof(vbuf));
        draw_text(surf_h, bar_x + bar_w + 18, r2_y + (r2_h - (int32_t)f_main) / 2, f_main,
                  r2_foc ? COL_ORANGE : COL_WHITE, vbuf);
    } else if (act->type == S1_UI_ACTION) {
        draw_text(surf_h, mx + 20, ty2, f_sub, COL_TEXT_DIM, "按 MENU/SET 执行:|Press MENU/SET:");
        int32_t bw = hi ? 230 : 175;
        draw_rect(surf_h, mx + fw - bw - 20, r2_y + 10, bw, r2_h - 20, pill_act_bg, VG_FILL_PATH);
        draw_rect(surf_h, mx + fw - bw - 20, r2_y + 10, bw, r2_h - 20, pill_act_bd, VG_STROKE_PATH);
        draw_text_center(surf_h, mx + fw - bw / 2 - 20, r2_y + r2_h / 2, f_sub, pill_act_tc,
                         act->u.action.btn_text ? act->u.action.btn_text : "RUN");
    } else if (act->type == S1_UI_INFO && act->u.info.fmt_value) {
        char vbuf[64];
        act->u.info.fmt_value(vbuf, sizeof(vbuf));
        draw_text(surf_h, mx + 24, ty2, f_sub, COL_CYAN, vbuf);
    }
}

__attribute__((noinline))
static void render_progress_modal(int32_t surf_h, int32_t vp_w, int32_t vp_h) {
    S1UiProgressState pr;
    if (!s1_ui_get_progress(&pr)) return;

    int hi = (vp_h >= 900);
    uint8_t f_title = hi ? 36u : 26u;
    uint8_t f_main  = hi ? 32u : 24u;
    uint8_t f_sub   = hi ? 26u : 20u;

    /* Solid dark Cine Rail full-viewport backdrop (RGBA8! avoids redrawing menu rows underneath) */
    draw_rect(surf_h, 0, 0, vp_w, vp_h, COL_BG_DARK, VG_FILL_PATH);

    /* Centered Cine Rail progress card */
    int32_t mw = (vp_w * 4) / 5;
    int32_t mh = hi ? 330 : 248;
    int32_t mx = (vp_w - mw) / 2;
    int32_t my = (vp_h - mh) / 2;
    int32_t hdr_h = hi ? 78 : 58;

    draw_rect(surf_h, mx, my, mw, mh, COL_BG_PANEL, VG_FILL_PATH);
    draw_rect(surf_h, mx, my, mw, mh, COL_ORANGE, VG_STROKE_PATH);
    draw_rect(surf_h, mx + 2, my + 2, mw - 4, hdr_h - 2, COL_BG_HDR, VG_FILL_PATH);
    draw_rect(surf_h, mx, my + hdr_h, mw, 2, COL_ORANGE, VG_FILL_PATH);

    draw_text_center(surf_h, mx + mw / 2, my + hdr_h / 2, f_title, COL_ORANGE,
                     pr.title[0] ? pr.title : "正在处理|Working");

    /* Item counter + current filename */
    int32_t pad = hi ? 36 : 24;
    int32_t dy = my + hdr_h + (hi ? 34 : 24);
    char detail_fit[48];
    fit_cell_text(pr.detail[0] ? pr.detail : "...", detail_fit, sizeof(detail_fit),
                  mw - pad * 2 - (hi ? 210 : 155), f_main);
    draw_text(surf_h, mx + pad, dy, f_main, COL_WHITE, detail_fit);

    char cnt_buf[24];
    uint32_t cp = 0u;
    uint32_t vals[3] = { (uint32_t)pr.cur, (uint32_t)pr.total, (uint32_t)pr.pct };
    const char *seps[3] = { "/", "  ", "%" };
    for (uint32_t k = 0u; k < 3u; ++k) {
        uint32_t v = vals[k];
        char tmp[8];
        uint32_t tn = 0u;
        if (v == 0u) tmp[tn++] = '0';
        else { while (v > 0u && tn < sizeof(tmp)) { tmp[tn++] = (char)('0' + (v % 10u)); v /= 10u; } }
        while (tn > 0u && cp + 1u < sizeof(cnt_buf)) cnt_buf[cp++] = tmp[--tn];
        for (const char *s = seps[k]; *s && cp + 1u < sizeof(cnt_buf); ++s) cnt_buf[cp++] = *s;
    }
    cnt_buf[cp] = '\0';
    draw_text(surf_h, mx + mw - pad - (hi ? 200 : 148), dy, f_main, COL_CYAN, cnt_buf);

    /* Progress Bar Track + Cyan Fill + Orange Leading Tip */
    int32_t bx = mx + pad;
    int32_t bw = mw - pad * 2;
    int32_t bh = hi ? 34 : 26;
    int32_t by = my + hdr_h + (hi ? 104 : 76);
    int32_t fill = (bw * (int32_t)pr.pct) / 100;
    if (fill < 0) fill = 0;
    if (fill > bw) fill = bw;

    draw_rect(surf_h, bx, by, bw, bh, COL_BG_DARK, VG_FILL_PATH);
    draw_rect(surf_h, bx, by, bw, bh, COL_BORDER, VG_STROKE_PATH);
    if (fill > 2) {
        draw_rect(surf_h, bx + 2, by + 2, fill - 2, bh - 4, COL_CYAN, VG_FILL_PATH);
        int32_t tip = (fill >= 8) ? 6 : fill - 2;
        draw_rect(surf_h, bx + fill - tip, by + 2, tip, bh - 4, COL_ORANGE, VG_FILL_PATH);
    }

    /* Bottom Lockout Notice */
    int32_t fy = my + mh - (hi ? 54 : 42);
    draw_text_center(surf_h, mx + mw / 2, fy + (hi ? 16 : 12), f_sub, COL_TEXT_MUTED,
                     "按键已锁定，请等待生成完成|Controls Locked - Please Wait");
}

__attribute__((noinline))
static int render_toast(int32_t surf_h, int32_t vp_w, int32_t vp_h) {
    uint8_t kind = 0u;
    const char *msg = s1_ui_get_toast(&kind);
    if (!msg || !msg[0]) return 0;

    int hi = (vp_h >= 900);
    uint8_t f_toast = hi ? 42u : 33u;
    int32_t tw = (vp_w * 4) / 5;
    int32_t pad_x = hi ? 40 : 32;
    int32_t max_line_px = tw - pad_x * 2;

    char resolved[S1_UI_TOAST_MAX];
    const char *txt = resolve_bilingual(msg, resolved, sizeof(resolved));
    char l1[S1_UI_TOAST_MAX];
    char l2[S1_UI_TOAST_MAX];
    int nlines = s1_ui_wrap_two_lines(txt, f_toast, max_line_px, l1, sizeof(l1), l2, sizeof(l2));
    if (nlines <= 0) return 0;

    int32_t line_h   = (int32_t)f_toast + (hi ? 12 : 10);
    int32_t line_gap = hi ? 10 : 8;
    int32_t pad_y    = hi ? 22 : 16;
    int32_t th       = (nlines == 2) ? (pad_y * 2 + line_h * 2 + line_gap) : (pad_y * 2 + line_h);
    int32_t tx       = (vp_w - tw) / 2;
    int32_t ty       = vp_h / 14;
    uint32_t bg      = (kind == S1_UI_TOAST_WARN) ? COL_TOAST_WARN : COL_TOAST_INFO;
    uint32_t bd      = (kind == S1_UI_TOAST_OK) ? COL_CYAN : COL_ORANGE;

    draw_rect(surf_h, tx, ty, tw, th, bg, VG_FILL_PATH);
    draw_rect(surf_h, tx, ty, 6, th, bd, VG_FILL_PATH);
    draw_rect(surf_h, tx, ty, tw, th, bd, VG_STROKE_PATH);
    if (nlines == 1) {
        draw_text_center(surf_h, tx + tw / 2, ty + th / 2, f_toast, COL_WHITE, l1);
    } else {
        int32_t cy1 = ty + pad_y + line_h / 2;
        int32_t cy2 = ty + pad_y + line_h + line_gap + line_h / 2;
        draw_text_center(surf_h, tx + tw / 2, cy1, f_toast, COL_WHITE, l1);
        draw_text_center(surf_h, tx + tw / 2, cy2, f_toast, COL_WHITE, l2);
    }
    return 1;
}

/* Lightweight Live View HUD Overlay (e.g. Trap Focus box + right-side vertical meter).
 * Pure integer input -> OpenVG rendering (keeps plugins 100% Zero-FPU!).
 * Auto-scales cleanly across Rear LCD (1024x682), EVF 60fps (1600x1200) and EVF 120fps (1600x600). */
__attribute__((noinline))
static void render_lv_hud(int32_t surf_h, int32_t vp_w, int32_t vp_h, const S1UiLvHudBox *hud) {
    if (!hud || !hud->visible) return;
    int hi = (vp_w >= 1200) ? 1 : 0;

    int32_t x1 = (int32_t)hud->x1_permille * vp_w / 1000;
    int32_t y1 = (int32_t)hud->y1_permille * vp_h / 1000;
    int32_t x2 = (int32_t)hud->x2_permille * vp_w / 1000;
    int32_t y2 = (int32_t)hud->y2_permille * vp_h / 1000;
    if (x1 < 4) x1 = 4;
    if (y1 < 4) y1 = 4;
    if (x2 > vp_w - 4) x2 = vp_w - 4;
    if (y2 > vp_h - 4) y2 = vp_h - 4;
    int32_t bw = x2 - x1;
    int32_t bh = y2 - y1;
    if (bw < 16 || bh < 16) return;

    uint32_t box_col = COL_HUD_IDLE;
    if (hud->state == S1_LV_HUD_ST_ARMED)          box_col = COL_HUD_ARMED;
    else if (hud->state == S1_LV_HUD_ST_TRIGGERED) box_col = COL_HUD_TRIG;
    else if (hud->state == S1_LV_HUD_ST_LOCKED)    box_col = COL_HUD_LOCKED;

    /* 1. Focus Region Box: subtle dark outer halo + crisp inner frame + corner L-ticks */
    int32_t t = hi ? 3 : 2;
    draw_rect(surf_h, x1 - 1, y1 - 1, bw + 2, bh + 2, COL_HUD_SHADOW, VG_STROKE_PATH);
    draw_rect(surf_h, x1, y1, bw, bh, box_col, VG_STROKE_PATH);

    int32_t cl = bw / 5;
    int32_t ch = bh / 5;
    if (cl > (hi ? 20 : 14)) cl = hi ? 20 : 14;
    if (ch > (hi ? 20 : 14)) ch = hi ? 20 : 14;
    if (cl < 6) cl = 6;
    if (ch < 6) ch = 6;
    /* Top-left */
    draw_rect(surf_h, x1, y1, cl, t, box_col, VG_FILL_PATH);
    draw_rect(surf_h, x1, y1, t, ch, box_col, VG_FILL_PATH);
    /* Top-right */
    draw_rect(surf_h, x2 - cl, y1, cl, t, box_col, VG_FILL_PATH);
    draw_rect(surf_h, x2 - t, y1, t, ch, box_col, VG_FILL_PATH);
    /* Bottom-left */
    draw_rect(surf_h, x1, y2 - t, cl, t, box_col, VG_FILL_PATH);
    draw_rect(surf_h, x1, y2 - ch, t, ch, box_col, VG_FILL_PATH);
    /* Bottom-right */
    draw_rect(surf_h, x2 - cl, y2 - t, cl, t, box_col, VG_FILL_PATH);
    draw_rect(surf_h, x2 - t, y2 - ch, t, ch, box_col, VG_FILL_PATH);

    /* 2. Vertical Sharpness Meter attached immediately to the RIGHT of the focus box
     *    (auto-flips to the LEFT side if the focus box is near the right screen edge). */
    if (!hud->show_meter) return;

    int32_t mw  = hi ? 14 : 10;
    int32_t gap = hi ? 10 : 7;
    int32_t mh  = bh;
    int32_t min_mh = hi ? 84 : 58;
    int32_t max_mh = hi ? 220 : 150;
    if (mh < min_mh) mh = min_mh;
    if (mh > max_mh) mh = max_mh;

    int32_t my = y1 + (bh - mh) / 2;
    if (my < 10) my = 10;
    if (my + mh > vp_h - 10) my = vp_h - 10 - mh;

    int32_t mx = x2 + gap;
    if (mx + mw + 8 > vp_w)
        mx = x1 - gap - mw;
    if (mx < 6) mx = 6;

    /* Trough background + border */
    draw_rect(surf_h, mx, my, mw, mh, COL_HUD_BG, VG_FILL_PATH);
    draw_rect(surf_h, mx, my, mw, mh, COL_BORDER, VG_STROKE_PATH);

    /* Live sharpness fill bar (bottom -> top) */
    uint32_t score = hud->score_permille;
    uint32_t thresh = hud->thresh_permille;
    if (score > 1000u) score = 1000u;
    if (thresh > 1000u) thresh = 1000u;

    int32_t inner_h = mh - 4;
    if (inner_h < 4) inner_h = 4;
    int32_t fill_h = (int32_t)((score * (uint32_t)inner_h) / 1000u);
    if (fill_h > 0) {
        uint32_t fill_col = COL_CYAN;
        if (hud->state == S1_LV_HUD_ST_TRIGGERED || score >= thresh)
            fill_col = COL_HUD_TRIG;
        else if (hud->state == S1_LV_HUD_ST_ARMED)
            fill_col = COL_HUD_ARMED;
        else if (hud->state == S1_LV_HUD_ST_LOCKED)
            fill_col = COL_HUD_LOCKED;
        draw_rect(surf_h, mx + 2, my + mh - 2 - fill_h, mw - 4, fill_h, fill_col, VG_FILL_PATH);
    }

    /* Intrusion mode background baseline marker (sky-blue thin horizontal tick) */
    if (hud->has_baseline) {
        uint32_t bv = hud->base_permille;
        if (bv > 1000u) bv = 1000u;
        int32_t by = my + mh - 2 - (int32_t)((bv * (uint32_t)inner_h) / 1000u);
        draw_rect(surf_h, mx - 1, by - 1, mw + 2, hi ? 3 : 2, COL_HUD_BASE, VG_FILL_PATH);
    }

    /* Trigger threshold horizontal tick (protrudes slightly past left/right edges) */
    int32_t ty = my + mh - 2 - (int32_t)((thresh * (uint32_t)inner_h) / 1000u);
    int32_t th_h = hi ? 3 : 2;
    draw_rect(surf_h, mx - 3, ty - 1, mw + 6, th_h + 2, COL_HUD_SHADOW, VG_FILL_PATH);
    draw_rect(surf_h, mx - 2, ty, mw + 4, th_h,
              (score >= thresh) ? COL_HUD_TRIG : COL_WHITE, VG_FILL_PATH);
}

/* Live View Composition Guides overlay (Frame Lines, Grids, Safe Areas).
 * Pure integer layout cached across frames; Zero-FPU, bounded <= 20 OpenVG calls. */
__attribute__((noinline))
static void render_lv_guides(int32_t surf_h, int32_t vp_w, int32_t vp_h, const S1UiLvGuides *g) {
    static S1GuidePlan s_plan;
    static uint32_t    s_prev_key = 0xFFFFFFFFu;
    static int32_t     s_prev_w = 0, s_prev_h = 0;

    uint32_t key = (uint32_t)g->frame | ((uint32_t)g->grid << 4) | ((uint32_t)g->safe << 8);
    if (key != s_prev_key || vp_w != s_prev_w || vp_h != s_prev_h) {
        S1GuideRect view = { 0, 0, vp_w, vp_h };
        s1_guide_layout(&s_plan, view, g);
        s_prev_key = key;
        s_prev_w   = vp_w;
        s_prev_h   = vp_h;
    }

    int hi = (vp_h >= 900);
    for (uint32_t i = 0u; i < s_plan.count; ++i) {
        const S1GuideFill *f = &s_plan.fills[i];
        const S1GuideRect *r = &f->rect;
        if (f->kind == S1_GUIDE_DOWN || f->kind == S1_GUIDE_UP) {
            static const uint8_t k_seg[2] = { SEG_MOVE_TO, SEG_LINE_TO };
            int32_t y_top = surf_h - r->y;
            int32_t y_bot = y_top - r->h;
            int16_t pts[4] = {
                (int16_t)r->x,         (int16_t)(f->kind == S1_GUIDE_DOWN ? y_top : y_bot),
                (int16_t)(r->x + r->w),(int16_t)(f->kind == S1_GUIDE_DOWN ? y_bot : y_top)
            };
            FW_VG_SETF(VG_STROKE_LINE_WIDTH, hi ? F32_2_0 : F32_1_0);
            set_paint_rgba(s_paint_stroke, f->rgba);
            FW_VG_PATH_DMP(0u, VG_PATH_DATATYPE_S_16, F32_1_0, F32_0_0, 2, k_seg, pts, VG_STROKE_PATH);
            FW_VG_SETF(VG_STROKE_LINE_WIDTH, F32_2_0);
        } else if (f->kind == S1_GUIDE_BORDER) {
            FW_VG_SETF(VG_STROKE_LINE_WIDTH, hi ? F32_2_0 : F32_1_0);
            draw_rect(surf_h, r->x, r->y, r->w, r->h, f->rgba, VG_STROKE_PATH);
            FW_VG_SETF(VG_STROKE_LINE_WIDTH, F32_2_0);
        } else {
            draw_rect(surf_h, r->x, r->y, r->w, r->h, f->rgba, VG_FILL_PATH);
        }
    }
}

static uint32_t mon_fmt_u32(char *dst, uint32_t pos, uint32_t cap, uint32_t v) {
    char tmp[12];
    uint32_t n = 0u;
    if (v == 0u) tmp[n++] = '0';
    else while (v && n < sizeof(tmp)) { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; }
    while (n && pos + 1u < cap) dst[pos++] = tmp[--n];
    if (cap) dst[pos] = '\0';
    return pos;
}

static uint32_t mon_fmt_str(char *dst, uint32_t pos, uint32_t cap, const char *s) {
    while (s && *s && pos + 1u < cap) dst[pos++] = *s++;
    if (cap) dst[pos] = '\0';
    return pos;
}

static void mon_format_ei_label(char *dst, uint32_t cap, uint16_t ei_iso, int8_t ei_ev) {
    static const char *const k_ev[5] = { "-2EV", "-1EV", "0EV", "+1EV", "+2EV" };
    if (!dst || cap == 0u) return;
    int idx = (int)ei_ev + 2;
    if (idx < 0) idx = 0;
    if (idx > 4) idx = 4;
    uint32_t p = 0u;
    p = mon_fmt_str(dst, p, cap, "EI ");
    p = mon_fmt_u32(dst, p, cap, ei_iso);
    p = mon_fmt_str(dst, p, cap, " (");
    p = mon_fmt_str(dst, p, cap, k_ev[idx]);
    (void)mon_fmt_str(dst, p, cap, ")");
}

/* Live View bottom status/legend bar for EI & False Color (hidden during Menu & Quick Float). */
__attribute__((noinline))
static void render_lv_monitor_bar(int32_t surf_h, int32_t vp_w, int32_t vp_h,
                                  const S1UiLvMonitorBar *bar) {
    static const char *const k_bands[6] = { "<5", "5-15", "36-46", "55-70", "86-98", "98+" };
    static const uint32_t k_cols[6] = {
        0x8B45FFFFu, 0x2580FFFFu, 0x28D66BFFu, 0xFF80B8FFu, 0xFFDA28FFu, 0xFF3030FFu
    };
    if (!bar || !bar->visible || (!bar->ei_iso && !bar->fc_mode) || !fdl_ready())
        return;

    int32_t ei_w = bar->ei_iso ? sx(248) : 0;
    int32_t fc_w = bar->fc_mode ? sx(534) : 0;
    int32_t total_w = ei_w + fc_w + sx(16);
    if (total_w > vp_w - sx(24)) total_w = vp_w - sx(24);
    int32_t left = (vp_w - total_w) / 2;
    int32_t h    = sy(46);
    int32_t top  = vp_h - sy(116);

    draw_rect(surf_h, left, top, total_w, h, 0x0B1019E4u, VG_FILL_PATH);
    draw_rect(surf_h, left, top, total_w, h, COL_BORDER, VG_STROKE_PATH);

    int32_t cx = left + sx(8);
    if (bar->ei_iso) {
        char ebuf[32];
        mon_format_ei_label(ebuf, sizeof(ebuf), bar->ei_iso, bar->ei_ev);
        uint32_t col = (bar->ei_ev != 0) ? COL_ORANGE : COL_WHITE;
        draw_text_center(surf_h, cx + ei_w / 2, top + h / 2, (uint8_t)sx(20), col, ebuf);
        cx += ei_w;
        if (bar->fc_mode)
            draw_rect(surf_h, cx, top + sy(8), 1, h - sy(16), COL_BORDER, VG_FILL_PATH);
    }
    if (bar->fc_mode) {
        draw_text_center(surf_h, cx + sx(48), top + h / 2, (uint8_t)sx(17), COL_TEXT_MUTED,
                         (bar->fc_mode == 1u) ? "视频%|VID %" : "完整%|FULL%");
        int32_t sx0 = cx + sx(96);
        int32_t sw  = sx(64);
        int32_t stp = sx(72);
        for (uint32_t i = 0u; i < 6u; ++i) {
            int32_t bx = sx0 + (int32_t)i * stp;
            draw_rect(surf_h, bx, top + sy(8), sw, sy(9), k_cols[i], VG_FILL_PATH);
            draw_text_center(surf_h, bx + sw / 2, top + sy(31), (uint8_t)sx(15), COL_WHITE, k_bands[i]);
        }
    }
}

/* Transform only on pose, frame or viewport changes. One multi-subpath DMP
 * per stroke. Main and detail ranges share a static cache and one transform. */
typedef struct {
    uint8_t seg[S1_LV_POSE_V2_MAX_POINTS];
    int16_t xy[S1_LV_POSE_V2_MAX_POINTS][2];
    unsigned count, main_count;
} S1PosePath;

static unsigned layout_lv_pose(uint8_t *seg, int16_t (*xy)[2], unsigned *main_count,
                               const S1UiLvPose *p, const int16_t (*in)[2],
                               unsigned count, unsigned detail_at, int v2,
                               int32_t surf_h, S1GuideRect frame) {
    int lift = v2 ? S1_LV_POSE_V2_BREAK : S1_LV_POSE_BREAK;
    int xmin = 1001, ymin = 1001, xmax = -1001, ymax = -1001;
    int move = 1;
    unsigned used = 0;
    for (unsigned i = 0; i < count; ++i) {
        int x = in[i][0], y = in[i][1];
        if (i == detail_at) *main_count = used;
        if (x == lift) {
            move = 1;
            continue;
        }
        if (p->mirror) x = -x;
        if (p->quarter_turn) {
            int tx = -y * p->quarter_turn;
            y = x * p->quarter_turn;
            x = tx;
        }
        unsigned n = used++;
        seg[n] = move ? SEG_MOVE_TO : SEG_LINE_TO;
        xy[n][0] = (int16_t)x;
        xy[n][1] = (int16_t)y;
        move = 0;
        if (x < xmin) xmin = x;
        if (y < ymin) ymin = y;
        if (x > xmax) xmax = x;
        if (y > ymax) ymax = y;
    }
    if (!detail_at) *main_count = used;

    int w = xmax - xmin, h = ymax - ymin;
    /* Fit both layers into the inset frame. Travel is limited to the residual
     * room, which keeps even the outside of the wide stroke off the border. */
    int room_w = frame.w - 16, room_h = frame.h - 16;
    if ((!w && !h) || (!v2 && (!w || !h)) || room_w <= 0 || room_h <= 0) return 0;
    /* Q8 preserves v1 pixels; Q14 avoids scale quantization with permille
     * coordinates. Frame bounds ensure products after the fit stay in i32. */
    unsigned frac = v2 ? 14u : 8u;
    int kx = w ? (room_w << frac) / w : INT32_MAX;
    int ky = h ? (room_h << frac) / h : INT32_MAX;
    int k = kx < ky ? kx : ky;
    k = (k / 100) * p->scale + ((k % 100) * p->scale) / 100;
    int cx = frame.x + frame.w / 2 + (room_w - ((w * k) >> frac)) * p->x / 200;
    int cy = frame.y + frame.h / 2 + (room_h - ((h * k) >> frac)) * p->y / 200;
    int div = 2 << frac;
    for (unsigned i = 0; i < used; ++i) {
        int x = xy[i][0], y = xy[i][1];
        xy[i][0] = (int16_t)(cx + (2 * x - xmin - xmax) * k / div);
        xy[i][1] = (int16_t)(surf_h - cy - (2 * y - ymin - ymax) * k / div);
    }
    return used;
}

static void lv_pose_ink_style(int hi, int detail, int light) {
    if (light) {
        FW_VG_SETF(VG_STROKE_LINE_WIDTH, detail ? (hi ? F32_2_0 : F32_1_0) : (hi ? F32_3_0 : F32_2_0));
        set_paint_rgba(s_paint_stroke, ui_pose_rgb() | (detail ? 0xB0u : 0xD8u));
    } else {
        FW_VG_SETF(VG_STROKE_LINE_WIDTH, detail ? (hi ? F32_3_0 : F32_2_0) : (hi ? F32_6_0 : F32_4_0));
        set_paint_rgba(s_paint_stroke, detail ? 0x10141B78u : 0x10141B9Cu);
    }
}

static inline void draw_pose_dmp(const uint8_t *seg, const int16_t (*xy)[2], unsigned count) {
    FW_VG_PATH_DMP(0u, VG_PATH_DATATYPE_S_16, F32_1_0, F32_0_0,
                   (int32_t)count, seg, xy, VG_STROKE_PATH);
}

static void stroke_lv_pose(const S1PosePath *path, unsigned first, unsigned count, int hi, int detail) {
    for (int light = 0; light < 2; ++light) {
        lv_pose_ink_style(hi, detail, light);
        draw_pose_dmp(path->seg + first, path->xy + first, count);
    }
}

__attribute__((noinline))
static int render_lv_pose(uint32_t revision, int32_t surf_h, S1GuideRect view, uint8_t frame,
                           int32_t saved_join) {
    static S1LvPoseSnapshot snap;
    static S1PosePath path;
    static uint32_t previous;
    static int32_t sw, vh, sh;
    static uint8_t fr;
    if (revision != previous || sw != view.w || vh != view.h || sh != surf_h || frame != fr) {
        if (revision != previous && !s1_ui_read_lv_pose(&snap, revision)) return 0;
        S1GuideRect box;
        if (surf_h > INT16_MAX || !s1_guide_frame(view, frame, &box)) return 0;
        path.count = layout_lv_pose(path.seg, path.xy, &path.main_count, &snap.pose, snap.xy,
                                    snap.pose.count, snap.detail_at, snap.v2, surf_h, box);
        previous = revision;
        sw = view.w; vh = view.h; sh = surf_h; fr = frame;
    }
    if (!path.count) return 0;
    int hi = view.h >= 900;
    FW_VG_SETI(VG_STROKE_JOIN_STYLE, (int32_t)VG_JOIN_ROUND);
    /* Main line stays readable where an interior stroke meets the silhouette. */
    if (path.main_count < path.count)
        stroke_lv_pose(&path, path.main_count, path.count - path.main_count, hi, 1);
    stroke_lv_pose(&path, 0u, path.main_count, hi, 0);
    FW_VG_SETF(VG_STROKE_LINE_WIDTH, F32_2_0);
    FW_VG_SETI(VG_STROKE_JOIN_STYLE, saved_join);
    return 1;
}

/* Partition one weight independently. Prefer the last lift before the
 * coordinate limit; for a continuous run, overlap the last coordinate.
 * Adjacent batch sizes sum to more than the limit within each weight,
 * so two weights still fit the fixed descriptor budget. */
static int plan_pose_ink(S1LvPoseInkPath *p, unsigned first, unsigned end, unsigned *total) {
    while (first < end) {
        unsigned n = end - first, next = end;
        if (n > S1_POSE_DMP_POINTS) {
            unsigned cut = first + S1_POSE_DMP_POINTS;
            while (cut > first && p->seg[cut] != SEG_MOVE_TO) --cut;
            n = cut > first ? cut - first : S1_POSE_DMP_POINTS;
            next = cut > first ? cut : first + n - 1u;
        }
        if (n < 2u || p->batches >= S1_POSE_INK_BATCHES || *total + n > S1_POSE_INK_VERTICES)
            return 0;
        p->batch[p->batches].first = (uint16_t)first;
        p->batch[p->batches++].count = (uint16_t)n;
        *total += n;
        first = next;
    }
    return 1;
}

static void layout_pose_ink(S1LvPoseInkPath *p, const S1LvPoseInkSnapshot *s,
                            int32_t surf_h, S1GuideRect frame) {
    unsigned main = 0, total = 0;
    unsigned count = layout_lv_pose(p->seg, p->xy, &main, &s->pose.base, s->xy,
                                    s->pose.count, s->pose.detail_at, 1, surf_h, frame);
    p->batches = 0;
    if (!count || !plan_pose_ink(p, 0, main, &total)) goto invalid;
    p->main_batches = p->batches;
    if (!plan_pose_ink(p, main, count, &total)) goto invalid;
    /* Expand in-place from the end, leaving an immutable MOVE_TO at every
     * batch start. No per-swap stitching or buffer mutation is needed. */
    for (unsigned i = p->batches; i-- > 0;) {
        unsigned n = p->batch[i].count, first = p->batch[i].first;
        total -= n;
        for (unsigned j = n; j-- > 0;) {
            p->xy[total+j][0] = p->xy[first+j][0];
            p->xy[total+j][1] = p->xy[first+j][1];
            p->seg[total+j] = j ? p->seg[first+j] : SEG_MOVE_TO;
        }
        p->batch[i].first = (uint16_t)total;
    }
    return;
invalid:
    p->batches = 0;
}

static void stroke_pose_ink(const S1LvPoseInkPath *p, unsigned begin, unsigned end, int hi, int detail) {
    if (begin == end) return;
    for (int light = 0; light < 2; ++light) {
        lv_pose_ink_style(hi, detail, light);
        for (unsigned i = begin; i < end; ++i) {
            unsigned first = p->batch[i].first;
            draw_pose_dmp(p->seg + first, p->xy + first, p->batch[i].count);
        }
    }
}

__attribute__((noinline))
static int render_pose_ink(uint32_t revision, int32_t surf_h, S1GuideRect view, uint8_t frame,
                            int32_t saved_join) {
    const S1LvPoseInkSnapshot *s;
    S1LvPoseInk *ink = s1_ui_acquire_pose_ink(revision, &s);
    if (!ink) return 0;
    S1LvPoseInkPath *p = &ink->path;
    if (revision != p->revision || view.w != p->sw || view.h != p->vh || surf_h != p->sh || frame != p->frame) {
        S1GuideRect box;
        p->batches = 0;
        if (surf_h <= INT16_MAX && s1_guide_frame(view, frame, &box))
            layout_pose_ink(p, s, surf_h, box);
        p->revision = revision;
        p->sw = view.w; p->vh = view.h; p->sh = surf_h; p->frame = frame;
    }
    if (p->batches) {
        int hi = view.h >= 900;
        FW_VG_SETI(VG_STROKE_JOIN_STYLE, (int32_t)VG_JOIN_ROUND);
        stroke_pose_ink(p, p->main_batches, p->batches, hi, 1);
        stroke_pose_ink(p, 0, p->main_batches, hi, 0);
        FW_VG_SETF(VG_STROKE_LINE_WIDTH, F32_2_0);
        FW_VG_SETI(VG_STROKE_JOIN_STYLE, saved_join);
    }
    int drawn = p->batches != 0;
    s1_ui_release_pose_ink(ink);
    return drawn;
}

static void ui_render_overlay(uint32_t dpy, uint32_t surf) {
    const S1UiRuntimeState *st = s1_ui_get_state();
    S1UiLvHudBox lv_hud;
    S1UiLvGuides lv_guides;
    S1UiLvMonitorBar lv_mon;
    int has_prog   = s1_ui_get_progress(0);
    int lv = st && !has_prog && (st->mode == S1_UI_MODE_CLOSED || st->mode == S1_UI_MODE_FLOAT);
    int has_guides = lv ? s1_ui_query_lv_guides(&lv_guides) : 0;
    uint32_t lv_pose = lv && !st->disp_peek ? s1_ui_lv_pose_revision() : 0u;
    int has_mon    = (st && st->mode == S1_UI_MODE_CLOSED && !has_prog)
                     ? s1_ui_query_lv_monitor_bar(&lv_mon) : 0;
    int has_hud    = (st && st->mode == S1_UI_MODE_CLOSED && !has_prog)
                     ? s1_ui_query_lv_hud(&lv_hud) : 0;
    if (!st || (st->mode == S1_UI_MODE_CLOSED && !s1_ui_get_toast(0) &&
                !has_prog && !has_hud && !has_guides && !has_mon && !lv_pose))
        return;
    if (__sync_lock_test_and_set(&s_render_busy, 1u) != 0u)
        return;

    /* Four-gate EGL safety check */
    if (FW_EGL_QUERY_API() != EGL_OPENVG_API) goto done;
    uint32_t cur_ctx = FW_EGL_GET_CTX();
    if (!cur_ctx || FW_EGL_GET_SURF(EGL_DRAW) != surf) goto done;

    int32_t surf_w = 0, surf_h = 0;
    if (!FW_EGL_QUERY_SURF(dpy, surf, EGL_WIDTH, &surf_w) ||
        !FW_EGL_QUERY_SURF(dpy, surf, EGL_HEIGHT, &surf_h) ||
        surf_w < 320 || surf_h < 240)
        goto done;
    s_last_surf_w = surf_w;
    s_last_surf_h = surf_h;

    if (!ensure_gpu_assets(dpy, cur_ctx)) goto done;

    /* Save full 18-item OpenVG state before drawing */
    int32_t  sv_mat_mode = FW_VG_GETI(VG_MATRIX_MODE);
    int32_t  sv_masking  = FW_VG_GETI(VG_MASKING);
    int32_t  sv_scissor  = FW_VG_GETI(VG_SCISSORING);
    int32_t  sv_col_xfrm = FW_VG_GETI(VG_COLOR_TRANSFORM);
    int32_t  sv_blend    = FW_VG_GETI(VG_BLEND_MODE);
    int32_t  sv_img_mode = FW_VG_GETI(VG_IMAGE_MODE);
    int32_t  sv_rqual    = FW_VG_GETI(VG_RENDERING_QUALITY);
    int32_t  sv_iqual    = FW_VG_GETI(VG_IMAGE_QUALITY);
    int32_t  sv_fill     = FW_VG_GETI(VG_FILL_RULE);
    uint32_t sv_lw       = FW_VG_GETF(VG_STROKE_LINE_WIDTH);
    int32_t  sv_join     = FW_VG_GETI(VG_STROKE_JOIN_STYLE);
    uint32_t sv_clr[4];  FW_VG_GETFV(VG_CLEAR_COLOR, 4, sv_clr);
    uint32_t sv_pf       = FW_VG_GET_PAINT(VG_FILL_PATH);
    uint32_t sv_ps       = FW_VG_GET_PAINT(VG_STROKE_PATH);

    uint32_t m_path[9], m_img[9], m_fp[9], m_sp[9];
    FW_VG_SETI(VG_MATRIX_MODE, (int32_t)VG_MATRIX_PATH_U2S);   FW_VG_GET_MAT(m_path);
    FW_VG_SETI(VG_MATRIX_MODE, (int32_t)VG_MATRIX_IMAGE_U2S);  FW_VG_GET_MAT(m_img);
    FW_VG_SETI(VG_MATRIX_MODE, (int32_t)VG_MATRIX_FILL_P2U);   FW_VG_GET_MAT(m_fp);
    FW_VG_SETI(VG_MATRIX_MODE, (int32_t)VG_MATRIX_STROKE_P2U); FW_VG_GET_MAT(m_sp);

    /* Clean OpenVG state */
    FW_VG_SETI(VG_MASKING, 0);
    FW_VG_SETI(VG_SCISSORING, 0);
    FW_VG_SETI(VG_COLOR_TRANSFORM, 0);
    FW_VG_SETI(VG_BLEND_MODE, (int32_t)VG_BLEND_SRC_OVER);
    FW_VG_SETI(VG_RENDERING_QUALITY, (int32_t)VG_RENDERING_BETTER);
    FW_VG_SETI(VG_FILL_RULE, (int32_t)VG_NON_ZERO);
    FW_VG_SETF(VG_STROKE_LINE_WIDTH, F32_2_0);
    FW_VG_SETI(VG_MATRIX_MODE, (int32_t)VG_MATRIX_PATH_U2S);
    FW_VG_LOAD_ID();
    FW_VG_SET_PAINT(s_paint_fill, VG_FILL_PATH);
    FW_VG_SET_PAINT(s_paint_stroke, VG_STROKE_PATH);

    /* Resolve active LCD / EVF 60fps / EVF 120fps / HDMI viewport from PB1 primary GUI OSD
     * descriptors (0x049363A0[0..1], exact EGLSurface match) + active output mode (0x047952D4):
     *   mode 0  (Rear LCD)   -> 1024x682  at top-left of 1600x1200 surface (scale_y = 1.0)
     *   mode 1  (EVF 60fps)  -> 1600x1200 full 4:3                        (scale_y = 1.0)
     *   mode 12 (EVF 120fps) -> 1600x600  raw band (scale_y = 0.5 -> logical 1600x1200!)
     *   HDMI / other         -> exact desc win_w x win_h or eglQuerySurface dimensions */
    int32_t vp_w = surf_w;
    int32_t vp_h = surf_h;
    uint8_t half_y = 0u;
    int matched_desc = 0;

    if (UI_WORD(S1_DOMAIN_PB1_BASE) == S1_DOMAIN_PB1_MAGIC) {
        for (uint32_t k = 0u; k < 2u; ++k) {
            uint32_t desc = S1_PB1_OSD_DESC_VA + k * S1_PB1_OSD_DESC_STRIDE;
            uint32_t srec_va = UI_WORD(desc + 0x2Cu);
            if (srec_va >= 0x04790000u && srec_va < 0x05000000u && (srec_va & 3u) == 0u) {
                uint32_t rec_surf = UI_WORD(srec_va + 4u);
                if (rec_surf == surf) {
                    int32_t  dw  = (int32_t)UI_WORD(desc + 0x18u);
                    int32_t  dh  = (int32_t)UI_WORD(desc + 0x1Cu);
                    uint32_t psy = UI_WORD(desc + 0x0Cu);
                    if (dw >= 320 && dw <= surf_w && dh >= 240 && dh <= surf_h) {
                        vp_w = dw;
                        vp_h = dh;
                        if (psy == F32_0_5 && dh * 2 <= surf_h) {
                            half_y = 1u;
                            vp_h   = dh * 2;
                        }
                        matched_desc = 1;
                    }
                    break;
                }
            }
        }
        if (!matched_desc && surf_w == 1600 && surf_h == 1200) {
            uint32_t gmode = UI_WORD(S1_PB1_GUI_OUT_MODE_VA);
            if (gmode == 1u) {
                vp_w = 1600; vp_h = 1200; half_y = 0u;
            } else if (gmode == 12u) {
                vp_w = 1600; vp_h = 1200; half_y = 1u;
            } else if (gmode == 0u) {
                vp_w = 1024; vp_h = 682;  half_y = 0u;
            } else {
                uint32_t d0 = S1_PB1_OSD_DESC_VA;
                int32_t  dw  = (int32_t)UI_WORD(d0 + 0x18u);
                int32_t  dh  = (int32_t)UI_WORD(d0 + 0x1Cu);
                uint32_t psy = UI_WORD(d0 + 0x0Cu);
                if (dw >= 320 && dw <= surf_w && dh >= 240 && dh <= surf_h) {
                    vp_w = dw; vp_h = dh;
                    if (psy == F32_0_5 && dh * 2 <= surf_h) { half_y = 1u; vp_h = dh * 2; }
                } else {
                    vp_w = 1024; vp_h = 682; half_y = 0u;
                }
            }
        }
    } else if (surf_w == 1600 && surf_h == 1200) {
        vp_w = 1024;
        vp_h = 682;
    } else if (surf_w == 1024 && surf_h == 768) {
        vp_w = 960;
        vp_h = 640;
    }
    s_evf_half_y = half_y;
    s_last_vp_w  = vp_w;
    s_last_vp_h  = vp_h;
    load_base_path_matrix(surf_h);

    if (has_prog) {
        render_progress_modal(surf_h, vp_w, vp_h);
    } else {
        const S1UiSkinOps *skin = ui_active_skin();
        if (st->mode == S1_UI_MODE_MENU) {
            if (!skin || !skin->render_menu(&s_draw)) render_menu_panel(surf_h, vp_w, vp_h, st);
        } else {
            /* Guides render underneath Quick Float (instant live preview!) and Trap Focus HUD */
            if (has_guides) render_lv_guides(surf_h, vp_w, vp_h, &lv_guides);
            int pose_drawn = 0;
            if (lv_pose) {
                S1GuideRect view = {0, 0, vp_w, vp_h};
                uint8_t frame = has_guides ? lv_guides.frame : 0u;
                /* Fit the selected guide inside both the camera crop and
                 * the two strips, including when the saved scale is 100%.
                 * All aspect guides and strips are centred in the LCD. */
                if (ui_pose_active()) {
                    int pad = (vp_h*S1_POSE_STRIP_HEIGHT + 681) / 682;
                    S1GuideRect box;
                    if (s1_guide_frame(view, frame, &box) && box.y < pad) {
                        view = box;
                        view.y = pad;
                        view.h = vp_h - 2*pad;
                        frame = 0;
                    }
                }
                pose_drawn = (lv_pose & S1_POSE_REV_INK)
                    ? render_pose_ink(lv_pose, surf_h, view, frame, sv_join)
                    : render_lv_pose(lv_pose, surf_h, view, frame, sv_join);
            }
            if (st->mode == S1_UI_MODE_FLOAT) {
                if (!ui_draw_pose_bar(&s_draw, pose_drawn) && (!skin || !skin->render_quick_bar(&s_draw)))
                    render_two_row_float(surf_h, vp_w, vp_h, st);
            } else {
                if (has_hud) render_lv_hud(surf_h, vp_w, vp_h, &lv_hud);
                if (has_mon) render_lv_monitor_bar(surf_h, vp_w, vp_h, &lv_mon);
            }
        }
        (void)render_toast(surf_h, vp_w, vp_h);
    }
    s_render_cnt++;

    if (FW_VG_GET_ERROR() == 0x1000u) /* VG_BAD_HANDLE_ERROR */
        reset_gpu_handles();

    /* Restore all 18 OpenVG states cleanly */
    FW_VG_SETI(VG_MATRIX_MODE, (int32_t)VG_MATRIX_PATH_U2S);   FW_VG_LOAD_MAT(m_path);
    FW_VG_SETI(VG_MATRIX_MODE, (int32_t)VG_MATRIX_IMAGE_U2S);  FW_VG_LOAD_MAT(m_img);
    FW_VG_SETI(VG_MATRIX_MODE, (int32_t)VG_MATRIX_FILL_P2U);   FW_VG_LOAD_MAT(m_fp);
    FW_VG_SETI(VG_MATRIX_MODE, (int32_t)VG_MATRIX_STROKE_P2U); FW_VG_LOAD_MAT(m_sp);
    FW_VG_SETI(VG_MATRIX_MODE, sv_mat_mode);
    FW_VG_SETI(VG_MASKING, sv_masking);
    FW_VG_SETI(VG_SCISSORING, sv_scissor);
    FW_VG_SETI(VG_COLOR_TRANSFORM, sv_col_xfrm);
    FW_VG_SETI(VG_BLEND_MODE, sv_blend);
    FW_VG_SETI(VG_IMAGE_MODE, sv_img_mode);
    FW_VG_SETI(VG_RENDERING_QUALITY, sv_rqual);
    FW_VG_SETI(VG_IMAGE_QUALITY, sv_iqual);
    FW_VG_SETI(VG_FILL_RULE, sv_fill);
    FW_VG_SETF(VG_STROKE_LINE_WIDTH, sv_lw);
    FW_VG_SETI(VG_STROKE_JOIN_STYLE, sv_join);
    FW_VG_SETFV(VG_CLEAR_COLOR, 4, sv_clr);
    if (sv_pf) FW_VG_SET_PAINT(sv_pf, VG_FILL_PATH);
    if (sv_ps) FW_VG_SET_PAINT(sv_ps, VG_STROKE_PATH);

done:
    __sync_lock_release(&s_render_busy);
}

static uint32_t hook_swap_main(uint32_t dpy, uint32_t surf) {
    s_swap_calls++;
    ui_render_overlay(dpy, surf);
    return s_next_swap_main(dpy, surf);
}

static uint32_t hook_swap_alt(uint32_t dpy, uint32_t surf) {
    s_swap_calls++;
    ui_render_overlay(dpy, surf);
    return s_next_swap_alt(dpy, surf);
}

static uint32_t hook_egl_term(uint32_t dpy) {
    s_egl_epoch++;
    reset_gpu_handles();
    return s_next_egl_term(dpy);
}

static uint32_t hook_egl_dctx0(uint32_t dpy, uint32_t ctx) {
    if (s_gpu_ready && (ctx == s_gpu_ctx || ctx == 0u)) {
        s_egl_epoch++;
        reset_gpu_handles();
    }
    return s_next_egl_dctx0(dpy, ctx);
}

static uint32_t hook_egl_dctx1(uint32_t dpy, uint32_t ctx) {
    if (s_gpu_ready && (ctx == s_gpu_ctx || ctx == 0u)) {
        s_egl_epoch++;
        reset_gpu_handles();
    }
    return s_next_egl_dctx1(dpy, ctx);
}

int s1_ui_render_init(void) {
    reset_gpu_handles();
    s_egl_epoch = 0u;
    s_render_cnt = 0u;
    s_pb1_hooks_installed = 0u;
    s1_hook_set_loading_owner(-1);

    /* Hook eglTerminate in 03_program (%4==0) immediately */
    (void)s1_hook_inline(S1_FW_EGL_TERMINATE, (void *)hook_egl_term,
                         &s_hid_egl_term, (void **)&s_next_egl_term);

    /* Hook 05_postboot1 eglSwapBuffers & eglDestroyContext (%4==0 BLs) if LOAD header is live */
    if (UI_WORD(S1_DOMAIN_PB1_BASE) == S1_DOMAIN_PB1_MAGIC) {
        (void)s1_hook_bl(S1_SITE_PB1_EGL_SWAP_MAIN, (void *)hook_swap_main,
                         &s_hid_swap_main, (void **)&s_next_swap_main);
        (void)s1_hook_bl(S1_SITE_PB1_EGL_SWAP_ALT, (void *)hook_swap_alt,
                         &s_hid_swap_alt, (void **)&s_next_swap_alt);
        (void)s1_hook_bl(S1_SITE_PB1_EGL_DCTX_0, (void *)hook_egl_dctx0,
                         &s_hid_egl_dctx0, (void **)&s_next_egl_dctx0);
        (void)s1_hook_bl(S1_SITE_PB1_EGL_DCTX_1, (void *)hook_egl_dctx1,
                         &s_hid_egl_dctx1, (void **)&s_next_egl_dctx1);
        s_pb1_hooks_installed = 1u;
    }
    return 0;
}

uint32_t s1_ui_render_get_count(void) {
    return s_render_cnt;
}

void s1_ui_render_get_viewport(int32_t *out_w, int32_t *out_h) {
    int32_t w = s_last_vp_w;
    int32_t h = s_last_vp_h;
    if (w < 320 || h < 240) { w = 1024; h = 682; }
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
}
