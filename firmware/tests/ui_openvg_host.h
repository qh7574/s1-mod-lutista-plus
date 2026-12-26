/* Host adapter for the OpenVG subset emitted by s1_ui_render.c.
 * Stream coordinates in half pixels to preserve both EVF scan modes. */
#ifndef S1_HOST_TEST
#error "Host only"
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>

static int host_w = 1600, host_h = 1200, host_mode, host_bank;
static unsigned host_ctx = 1, host_paints, host_swaps, host_calls;
static const char *host_string;
static int host_center;
static uint32_t host_color[3];
static struct {
    int values[0x80];
    uint32_t paint[3], clear[4], matrix[4][9];
} vg;

static uint32_t UI_WORD(uint32_t a) {
    if (a == S1_DOMAIN_PB1_BASE) return S1_DOMAIN_PB1_MAGIC;
    if (a == S1_FDL_CTX_PTR_VA) return 1;
    if (a == S1_FDL_BANK_ID_VA) return host_bank;
    if (a == S1_PB1_GUI_OUT_MODE_VA) return host_mode;
    if (a == S1_PB1_OSD_DESC_VA + 0x2c) return 0x04790000;
    if (a == 0x04790004) return 7;
    if (a == S1_PB1_OSD_DESC_VA + 0x18) return host_mode ? 1600 : 1024;
    if (a == S1_PB1_OSD_DESC_VA + 0x1c) return !host_mode ? 682 : host_mode == 12 ? 600 : 1200;
    if (a == S1_PB1_OSD_DESC_VA + 0x0c) return host_mode == 12 ? F32_0_5 : F32_1_0;
    assert(0);
    return 0;
}

#define FW_EGL_QUERY_API() EGL_OPENVG_API
#define FW_EGL_GET_CTX() host_ctx
#define FW_EGL_GET_SURF(mode) ((mode) == EGL_DRAW ? 7u : 0u)
static uint32_t FW_EGL_QUERY_SURF(uint32_t dpy, uint32_t surf, uint32_t param, int *v) {
    assert(dpy == 3 && surf == 7);
    *v = param == EGL_WIDTH ? host_w : host_h;
    return 1;
}
static uint32_t host_swap(uint32_t dpy, uint32_t surf) {
    assert(dpy == 3 && surf == 7);
    ++host_swaps;
    return 42;
}

#define FW_VG_GET_ERROR() 0u
#define FW_VG_GETI(k) vg.values[(k) - VG_MATRIX_MODE]
#define FW_VG_SETI(k, v) (FW_VG_GETI(k) = (v))
#define FW_VG_GETF(k) ((uint32_t)FW_VG_GETI(k))
#define FW_VG_SETF(k, v) FW_VG_SETI(k, v)
#define FW_VG_GETFV(k, n, p) memcpy((p), vg.clear, (n) * 4)
#define FW_VG_SETFV(k, n, p) memcpy(vg.clear, (p), (n) * 4)
#define FW_VG_CREATE_PAINT() (++host_paints)
#define FW_VG_DESTROY_PNT(p) ((void)(p))
#define FW_VG_GET_PAINT(k) vg.paint[k]
#define FW_VG_SET_PAINT(p, k) (vg.paint[k] = (p))
#define FW_VG_SET_PARAM_I(p, k, v) assert((k) == VG_PAINT_TYPE && (v) == VG_PAINT_TYPE_COLOR)
#define HOST_MAT vg.matrix[FW_VG_GETI(VG_MATRIX_MODE) - VG_MATRIX_PATH_U2S]
#define FW_VG_GET_MAT(p) memcpy((p), HOST_MAT, 36)
#define FW_VG_LOAD_MAT(p) memcpy(HOST_MAT, (p), 36)

static float f32(uint32_t u) {
    float f;
    memcpy(&f, &u, 4);
    return f;
}
static uint32_t bits(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}
static void FW_VG_LOAD_ID(void) {
    uint32_t *m = HOST_MAT;
    memset(m, 0, 36);
    m[0] = m[4] = m[8] = F32_1_0;
}
static void FW_VG_TRANSLATE(uint32_t x, uint32_t y) {
    uint32_t *m = HOST_MAT;
    m[6] = bits(f32(m[6]) + f32(m[0]) * f32(x));
    m[7] = bits(f32(m[7]) + f32(m[4]) * f32(y));
}
static void FW_VG_SCALE(uint32_t x, uint32_t y) {
    uint32_t *m = HOST_MAT;
    m[0] = bits(f32(m[0]) * f32(x));
    m[4] = bits(f32(m[4]) * f32(y));
}
static uint32_t rgba(const uint32_t *p) {
    uint32_t c = 0;
    for (int i = 0; i < 4; ++i) c = c * 256 + (uint32_t)(255 * f32(p[i]) + 0.5f);
    return c;
}
static void FW_VG_SET_PARAM_FV(uint32_t p, uint32_t k, int n, const uint32_t *v) {
    assert(n == 4 && k == VG_PAINT_COLOR && p && p <= host_paints);
    host_color[1 + (p & 1)] = rgba(v);
}
static void FW_VG_CLEAR(int x, int y, int w, int h) {
    printf("C %08x %d %d %d %d\n", rgba(vg.clear), x, host_h - y - h, w, h);
    ++host_calls;
}
static void FW_VG_PATH_DMP(uint32_t format, uint32_t type, uint32_t scale, uint32_t bias, int n,
                           const uint8_t *seg, const void *xy, uint32_t mode) {
    const int16_t *pts = xy;
    const uint32_t *m = HOST_MAT;
    assert(!format && type == VG_PATH_DATATYPE_S_16 && scale == F32_1_0 && !bias);
    assert(FW_VG_GETI(VG_BLEND_MODE) == VG_BLEND_SRC_OVER && seg[0] == SEG_MOVE_TO);
    assert(FW_VG_GETF(VG_STROKE_LINE_WIDTH) == F32_2_0);
    assert(mode == VG_FILL_PATH || mode == VG_STROKE_PATH);
    assert(vg.paint[mode] && vg.paint[mode] <= host_paints);
    printf("%c %08x", mode == VG_FILL_PATH ? 'F' : 'S', host_color[1 + (vg.paint[mode] & 1)]);
    for (int i = 0; i < n; ++i) {
        if (seg[i] == SEG_CLOSE) {
            assert(i == n - 1);
            break;
        }
        assert(!i || seg[i] == SEG_LINE_TO);
        printf(" %d %d", (int)(2 * (f32(m[6]) + pts[i * 2] * f32(m[0]))),
               (int)(2 * (host_h - f32(m[7]) - pts[i * 2 + 1] * f32(m[4]))));
    }
    puts("");
    ++host_calls;
}

static uint32_t host_create(const uint8_t *desc, const char *s, int center) {
    assert(!host_string && desc[0] == desc[1] && desc[0] && *s);
    host_string = s;
    host_center = center;
    return 1;
}
#define FW_TXT_CREATE_LEFT(d, s) host_create(d, s, 0)
#define FW_TXT_CREATE_CTR(d, s) host_create(d, s, 1)
#define FW_TXT_RELEASE(p) (host_string = NULL)
static int FW_TXT_DRAW(const uint8_t *desc, uint32_t path, uint32_t color) {
    const uint32_t *m = HOST_MAT;
    assert(path == 1 && host_string && f32(m[4]) == (host_mode == 12 ? -0.5f : -1.0f));
    printf("T %08x %d %d %d %d %s\n", color, (int)(2 * f32(m[6])), (int)(2 * (host_h - f32(m[7]))), desc[0],
           host_center, host_string);
    ++host_calls;
    return 0;
}
