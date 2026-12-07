/* Built-in dynamic PlayStation / Xbox / Keyboard & Mouse button prompts for
 * Bayonetta Origins: Cereza and the Lost Demon (Storybook).
 *
 * Identifies the game's unmodified Switch button-prompt textures at upload time by
 * (NVN format, dimensions, data_size, full FNV-1a hash) and patches their cells in-place
 * on the linear RGBA8 buffer before GPU upload (both Vulkan and OpenGL, zero guest-memory
 * mutation, zero restart needed):
 *
 *   - core_sys_btn (64x2048 RGBA8 0x25, identical across all 10 languages):
 *     46 cells (56x42 at x=0, y=i*44) covering every UI prompt in the game: title screen
 *     ZL + ZR, pause/skip prompts, HUD, tutorials, dialogue inline tags (TextTagSetting.bxm),
 *     menus, and options.
 *     Channel encoding: RGB (R=G=B) is the solid filled button backing; Alpha is the crisp
 *     outer rim + inner symbol/letter foreground. Because the game's UI shaders tint RGB
 *     (BackColor) and Alpha (FrontColor) independently, generating both channels via 4x4
 *     supersampled SDFs preserves Bayonetta Origins' exact storybook colors & styles on
 *     every screen.
 *
 *   - hud_icon (512x512 RGBA8 0x25, identical across all 10 languages):
 *     4 combat/boss QTE face-button discs (hud_qte_01..04: Y, B, X, A, 40x40 each).
 *     Channel encoding: RGB=255 inside r=15.5 (0 outside -> 1.5px dark outer border),
 *     Alpha=255 inside r=17.0 with the button symbol/letter cut out (Alpha=0).
 *
 *   - hud_main (2048x2048 ASTC4 0x79, identical across all 10 languages):
 *     4 Left-Stick wiggle QTE sprites (hud_qbtn_01..04, 56x42 each). Only patched when
 *     Keyboard & Mouse prompts are active, showing the player's bound LSTICK keys (WASD).
 *
 * Switching controller, keyboard/mouse (button_prompts = auto), PC Settings options
 * (Button prompts / Face buttons), or editing controllers.ini updates the per-atlas state
 * key and re-uploads live on the next frame. External RomFS prompt mods have different
 * texture hashes and are left untouched.
 *
 * Optional debug/test environment variables:
 *   SB_PROMPTS=switch|playstation|xbox|keyboard   override controllers.ini button_prompts
 *   SB_PROMPTS_LOG=1                              log atlas detection and live prompt switches */

#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "prompts.h"
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "prompt_art.h"
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif
#ifndef PROMPTS_STANDALONE
#include "nnpad.h"
int nnpad_mouse_cfg(float *sens, int *invert); /* nnpad_sdl.c */
#endif

/* ================================================================ Atlas IDs & hashes */
enum {
    ATLAS_CORE_SYS_BTN = 1, /* 64x2048 RGBA8 (0x25), 524288 bytes, all 10 languages */
    ATLAS_HUD_ICON     = 2, /* 512x512 RGBA8 (0x25), 1048576 bytes, all 10 languages */
    ATLAS_HUD_MAIN     = 3, /* 2048x2048 ASTC4 (0x79), 4194304 bytes, all 10 languages */
};

#define FMT_RGBA8          0x25
#define FMT_ASTC4          0x79

#define HASH_CORE_SYS_BTN  0xe39ba7be849a812dULL
#define HASH_HUD_ICON      0x46896e9ce786fa65ULL
#define HASH_HUD_MAIN      0xbb1e42facd43f05eULL

#define CORE_CELL_W        56
#define CORE_CELL_H        42
#define CORE_CELL_STEP     44

/* Row indices in core_sys_btn (y = row * 44, x = 0, w = 56, h = 42). */
enum {
    ROW_MINUS   = 0,  /* btn_000: y=0    */
    ROW_B       = 1,  /* btn_001: y=44   */
    ROW_A       = 2,  /* btn_002: y=88   */
    ROW_Y       = 3,  /* btn_003: y=132  */
    ROW_X       = 4,  /* btn_004: y=176  */
    ROW_L       = 5,  /* btn_005: y=220  */
    ROW_R       = 6,  /* btn_006: y=264  */
    ROW_ZL      = 7,  /* btn_007: y=308  */
    ROW_ZR      = 8,  /* btn_008: y=352  */
    ROW_PLUS    = 9,  /* btn_009: y=396  */
    ROW_LS      = 10, /* btn_010: y=440  */
    ROW_LS_U    = 11, /* btn_011: y=484  */
    ROW_LS_D    = 12, /* btn_012: y=528  */
    ROW_LS_L    = 13, /* btn_013: y=572  */
    ROW_LS_R    = 14, /* btn_014: y=616  */
    ROW_LS_UD   = 15, /* btn_015: y=660  */
    ROW_LS_LR   = 16, /* btn_016: y=704  */
    ROW_L3      = 17, /* btn_019: y=748  */
    ROW_RS      = 18, /* btn_020: y=792  */
    ROW_RS_U    = 19, /* btn_021: y=836  */
    ROW_RS_D    = 20, /* btn_022: y=880  */
    ROW_RS_L    = 21, /* btn_023: y=924  */
    ROW_RS_R    = 22, /* btn_024: y=968  */
    ROW_RS_UD   = 23, /* btn_025: y=1012 */
    ROW_RS_LR   = 24, /* btn_026: y=1056 */
    ROW_R3      = 25, /* btn_029: y=1100 */
    ROW_DP      = 26, /* btn_030: y=1144 */
    ROW_DP_U    = 27, /* btn_031: y=1188 */
    ROW_DP_D    = 28, /* btn_032: y=1232 */
    ROW_DP_L    = 29, /* btn_033: y=1276 */
    ROW_DP_R    = 30, /* btn_034: y=1320 */
    ROW_DP_UD   = 31, /* btn_035: y=1364 */
    ROW_DP_LR   = 32, /* btn_036: y=1408 */
    /* 33..38 = btn_041..052: neutral arrows, +, / (untouched) */
    ROW_JDP     = 39, /* btn_060: y=1716 (JOY:DP)    */
    ROW_JDP_U   = 40, /* btn_061: y=1760 (JOY:DP_U)  */
    ROW_JDP_D   = 41, /* btn_062: y=1804 (JOY:DP_D)  */
    ROW_JDP_L   = 42, /* btn_063: y=1848 (JOY:DP_L)  */
    ROW_JDP_R   = 43, /* btn_064: y=1892 (JOY:DP_R)  */
    ROW_JDP_UD  = 44, /* btn_065: y=1936 (JOY:DP_UD) */
    ROW_JDP_LR  = 45, /* btn_066: y=1980 (JOY:DP_LR) */
};

/* QTE face-button cells in hud_icon (512x512 RGBA8), 40x40 each. */
typedef struct { int x, y; } RectPos;
static const RectPos k_hud_qte_a = { 328,  68 }; /* hud_qte_04 */
static const RectPos k_hud_qte_b = { 264, 456 }; /* hud_qte_02 */
static const RectPos k_hud_qte_x = { 344,   0 }; /* hud_qte_03 */
static const RectPos k_hud_qte_y = { 268, 396 }; /* hud_qte_01 */

/* Left-stick wiggle QTE cells in hud_main (2048x2048 ASTC4), 56x42 each. */
static const RectPos k_hud_qbtn[4] = {
    { 1652, 300 }, /* hud_qbtn_01: L-stick up    -> kb[17] (W) */
    { 1220, 300 }, /* hud_qbtn_02: L-stick right -> kb[18] (D) */
    { 1508, 292 }, /* hud_qbtn_03: L-stick down  -> kb[19] (S) */
    {  860, 540 }, /* hud_qbtn_04: L-stick left  -> kb[16] (A) */
};
static const int k_hud_qbtn_kb[4] = { 17, 18, 19, 16 };

/* ================================================================ 4x4 supersampled SDF primitives */
static inline float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

static inline float sd_circle(float x, float y, float cx, float cy, float r) {
    return sqrtf((x - cx) * (x - cx) + (y - cy) * (y - cy)) - r;
}

static inline float sd_rbox(float x, float y, float x0, float y0, float x1, float y1, float r) {
    float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
    float hx = (x1 - x0) * 0.5f - r, hy = (y1 - y0) * 0.5f - r;
    if (hx < 0.0f) hx = 0.0f;
    if (hy < 0.0f) hy = 0.0f;
    float dx = fabsf(x - cx) - hx, dy = fabsf(y - cy) - hy;
    float ox = dx > 0.0f ? dx : 0.0f, oy = dy > 0.0f ? dy : 0.0f;
    float in = dx > dy ? dx : dy;
    return sqrtf(ox * ox + oy * oy) + (in < 0.0f ? in : 0.0f) - r;
}

/* Bumper / trigger silhouette with a stronger outer-top curve (left_curve=1 for L/ZL, 0 for R/ZR). */
static inline float sd_shoulder(float x, float y, float x0, float y0, float x1, float y1,
                                float big_r, float small_r, int left_curve) {
    float w = x1 - x0, h = y1 - y0;
    float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
    float px = x - cx, py = y - cy;
    float r = (py < 0.0f && ((left_curve && px < 0.0f) || (!left_curve && px > 0.0f))) ? big_r : small_r;
    float hx = w * 0.5f - r, hy = h * 0.5f - r;
    if (hx < 0.0f) hx = 0.0f;
    if (hy < 0.0f) hy = 0.0f;
    float dx = fabsf(px) - hx, dy = fabsf(py) - hy;
    float ox = dx > 0.0f ? dx : 0.0f, oy = dy > 0.0f ? dy : 0.0f;
    float in = dx > dy ? dx : dy;
    return sqrtf(ox * ox + oy * oy) + (in < 0.0f ? in : 0.0f) - r;
}

static inline float sd_seg(float x, float y, float x0, float y0, float x1, float y1) {
    float dx = x1 - x0, dy = y1 - y0, l2 = dx * dx + dy * dy;
    float t = l2 > 0.0f ? clampf(((x - x0) * dx + (y - y0) * dy) / l2, 0.0f, 1.0f) : 0.0f;
    float px = x - (x0 + t * dx), py = y - (y0 + t * dy);
    return sqrtf(px * px + py * py);
}

/* Vector stroke SDF for uppercase ASCII letters/digits using prompt_art.h's letter() / hex(). */
static float sd_text_box(float x, float y, float cx, float cy, const char *t, float k, float gap) {
    int n = (int)strlen(t);
    if (n <= 0) return 1e9f;
    float tw = n * 4.0f * k + (n - 1) * gap;
    float th = 6.0f * k;
    float ox0 = cx - tw * 0.5f;
    float oy0 = cy - th * 0.5f;
    float best = 1e9f;
    for (int i = 0; i < n; i++) {
        float ox = ox0 + i * (4.0f * k + gap);
        char c = t[i];
        if (c == '-') {
            float d = sd_seg(x, y, ox + 0.5f * k, oy0 + 3.0f * k, ox + 3.5f * k, oy0 + 3.0f * k);
            if (d < best) best = d;
            continue;
        }
        if (c == '+') {
            float d1 = sd_seg(x, y, ox + 0.5f * k, oy0 + 3.0f * k, ox + 3.5f * k, oy0 + 3.0f * k);
            float d2 = sd_seg(x, y, ox + 2.0f * k, oy0 + 1.2f * k, ox + 2.0f * k, oy0 + 4.8f * k);
            if (d1 < best) best = d1;
            if (d2 < best) best = d2;
            continue;
        }
        for (const char *p = letter(c); p[0] && p[2] && p[3]; p += 3) {
            if (p[2] == ' ') {
                float d = sd_seg(x, y, ox + hex(p[0]) * k * 0.5f, oy0 + hex(p[1]) * k * 0.5f,
                                       ox + hex(p[3]) * k * 0.5f, oy0 + hex(p[4]) * k * 0.5f);
                if (d < best) best = d;
            }
        }
    }
    return best;
}

/* Compute text layout parameters (scale k, gap, half stroke width) fitting inside (max_w, max_h). */
static void text_fit(const char *t, float max_w, float max_h, float *out_k, float *out_gap, float *out_hw) {
    int n = (int)strlen(t);
    if (n <= 0) { *out_k = 1.0f; *out_gap = 0.0f; *out_hw = 1.0f; return; }
    float gap_ratio = n <= 1 ? 0.0f : n == 2 ? 0.36f : n == 3 ? 0.28f : 0.22f;
    float k_w = max_w / (n * 4.0f + (n - 1) * 4.0f * gap_ratio);
    float k_h = max_h / 6.0f;
    float k = k_w < k_h ? k_w : k_h;
    *out_k = k;
    *out_gap = k * 4.0f * gap_ratio;
    *out_hw = clampf(k * 0.48f, 0.72f, 1.38f);
}

/* PlayStation face symbol SDF centered at (cx, cy) with half-size s.
 * sym: 0 = Cross, 1 = Circle, 2 = Square, 3 = Triangle. Returns distance to stroke centerline. */
static float sd_ps_sym(float x, float y, float cx, float cy, float s, int sym) {
    if (sym == 0) { /* Cross */
        float e = s * 0.88f;
        float d1 = sd_seg(x, y, cx - e, cy - e, cx + e, cy + e);
        float d2 = sd_seg(x, y, cx + e, cy - e, cx - e, cy + e);
        return d1 < d2 ? d1 : d2;
    }
    if (sym == 1) { /* Circle */
        return fabsf(sd_circle(x, y, cx, cy, s * 0.96f));
    }
    if (sym == 2) { /* Square */
        float e = s * 0.86f;
        float d1 = sd_seg(x, y, cx - e, cy - e, cx + e, cy - e);
        float d2 = sd_seg(x, y, cx + e, cy - e, cx + e, cy + e);
        float d3 = sd_seg(x, y, cx + e, cy + e, cx - e, cy + e);
        float d4 = sd_seg(x, y, cx - e, cy + e, cx - e, cy - e);
        float d = d1 < d2 ? d1 : d2;
        if (d3 < d) d = d3;
        if (d4 < d) d = d4;
        return d;
    }
    /* Triangle */
    float ty = cy - s * 1.04f, by = cy + s * 0.82f, bx = s * 1.02f;
    float d1 = sd_seg(x, y, cx, ty, cx + bx, by);
    float d2 = sd_seg(x, y, cx + bx, by, cx - bx, by);
    float d3 = sd_seg(x, y, cx - bx, by, cx, ty);
    float d = d1 < d2 ? d1 : d2;
    return d3 < d ? d3 : d;
}

/* Directional arrow SDF centered at (cx, cy) with half-size s.
 * dir: 0=Left, 1=Up, 2=Right, 3=Down, 4=Up/Down, 5=Left/Right, 6=4-way. */
static float sd_arrow(float x, float y, float cx, float cy, float s, int dir) {
    float d = 1e9f;
    if (dir == 0) { /* Left */
        float d1 = sd_seg(x, y, cx - s, cy, cx + s, cy);
        float d2 = sd_seg(x, y, cx - s, cy, cx - s * 0.08f, cy - s * 0.78f);
        float d3 = sd_seg(x, y, cx - s, cy, cx - s * 0.08f, cy + s * 0.78f);
        d = d1 < d2 ? d1 : d2; if (d3 < d) d = d3;
    } else if (dir == 1) { /* Up */
        float d1 = sd_seg(x, y, cx, cy - s, cx, cy + s);
        float d2 = sd_seg(x, y, cx, cy - s, cx - s * 0.78f, cy - s * 0.08f);
        float d3 = sd_seg(x, y, cx, cy - s, cx + s * 0.78f, cy - s * 0.08f);
        d = d1 < d2 ? d1 : d2; if (d3 < d) d = d3;
    } else if (dir == 2) { /* Right */
        float d1 = sd_seg(x, y, cx - s, cy, cx + s, cy);
        float d2 = sd_seg(x, y, cx + s, cy, cx + s * 0.08f, cy - s * 0.78f);
        float d3 = sd_seg(x, y, cx + s, cy, cx + s * 0.08f, cy + s * 0.78f);
        d = d1 < d2 ? d1 : d2; if (d3 < d) d = d3;
    } else if (dir == 3) { /* Down */
        float d1 = sd_seg(x, y, cx, cy - s, cx, cy + s);
        float d2 = sd_seg(x, y, cx, cy + s, cx - s * 0.78f, cy + s * 0.08f);
        float d3 = sd_seg(x, y, cx, cy + s, cx + s * 0.78f, cy + s * 0.08f);
        d = d1 < d2 ? d1 : d2; if (d3 < d) d = d3;
    } else if (dir == 4) { /* Up/Down */
        float d1 = sd_seg(x, y, cx, cy - s * 1.05f, cx - s * 0.68f, cy - s * 0.25f);
        float d2 = sd_seg(x, y, cx, cy - s * 1.05f, cx + s * 0.68f, cy - s * 0.25f);
        float d3 = sd_seg(x, y, cx, cy + s * 1.05f, cx - s * 0.68f, cy + s * 0.25f);
        float d4 = sd_seg(x, y, cx, cy + s * 1.05f, cx + s * 0.68f, cy + s * 0.25f);
        d = d1 < d2 ? d1 : d2; if (d3 < d) d = d3; if (d4 < d) d = d4;
    } else if (dir == 5) { /* Left/Right */
        float d1 = sd_seg(x, y, cx - s * 1.05f, cy, cx - s * 0.25f, cy - s * 0.68f);
        float d2 = sd_seg(x, y, cx - s * 1.05f, cy, cx - s * 0.25f, cy + s * 0.68f);
        float d3 = sd_seg(x, y, cx + s * 1.05f, cy, cx + s * 0.25f, cy - s * 0.68f);
        float d4 = sd_seg(x, y, cx + s * 1.05f, cy, cx + s * 0.25f, cy + s * 0.68f);
        d = d1 < d2 ? d1 : d2; if (d3 < d) d = d3; if (d4 < d) d = d4;
    } else { /* 4-way arrows */
        float o = s * 1.12f, h = s * 0.36f, m = s * 0.68f;
        float segs[10][4] = {
            {cx, cy - o, cx, cy + o}, {cx - o, cy, cx + o, cy},
            {cx, cy - o, cx - h, cy - m}, {cx, cy - o, cx + h, cy - m},
            {cx, cy + o, cx - h, cy + m}, {cx, cy + o, cx + h, cy + m},
            {cx - o, cy, cx - m, cy - h}, {cx - o, cy, cx - m, cy + h},
            {cx + o, cy, cx + m, cy - h}, {cx + o, cy, cx + m, cy + h},
        };
        for (int k = 0; k < 10; k++) {
            float dk = sd_seg(x, y, segs[k][0], segs[k][1], segs[k][2], segs[k][3]);
            if (dk < d) d = dk;
        }
    }
    return d;
}

/* ================================================================ Virtual key -> label / icon kind */
/* Returns: 0 = text in `out`, -1..-3 = mouse LMB/RMB/MMB, -10..-13 = arrow L/U/R/D. */
static int vk_describe(int vk, char *out, size_t cap) {
    vk &= 0xff;
    if (!vk) { snprintf(out, cap, "-"); return 0; }
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) { snprintf(out, cap, "%c", vk); return 0; }
    switch (vk) {
    case 0x01: return -1;  /* VK_LBUTTON -> LMB */
    case 0x02: return -2;  /* VK_RBUTTON -> RMB */
    case 0x04: return -3;  /* VK_MBUTTON -> MMB */
    case 0x05: snprintf(out, cap, "M4"); return 0;
    case 0x06: snprintf(out, cap, "M5"); return 0;
    case 0x08: snprintf(out, cap, "BS"); return 0;
    case 0x09: snprintf(out, cap, "TAB"); return 0;
    case 0x0D: snprintf(out, cap, "ENT"); return 0;
    case 0x10: case 0xA0: case 0xA1: snprintf(out, cap, "SHF"); return 0;
    case 0x11: case 0xA2: case 0xA3: snprintf(out, cap, "CTL"); return 0;
    case 0x12: case 0xA4: case 0xA5: snprintf(out, cap, "ALT"); return 0;
    case 0x14: snprintf(out, cap, "CAP"); return 0;
    case 0x1B: snprintf(out, cap, "ESC"); return 0;
    case 0x20: snprintf(out, cap, "SPC"); return 0;
    case 0x6A: snprintf(out, cap, "N*"); return 0;         /* the numpad's operators and the punctuation keys controllers.ini can name */
    case 0x6B: snprintf(out, cap, "N+"); return 0;
    case 0x6D: snprintf(out, cap, "N-"); return 0;
    case 0x6E: snprintf(out, cap, "N."); return 0;
    case 0x6F: snprintf(out, cap, "N/"); return 0;
    case 0xBB: snprintf(out, cap, "+"); return 0;
    case 0xBC: snprintf(out, cap, ","); return 0;
    case 0xBD: snprintf(out, cap, "-"); return 0;
    case 0xBE: snprintf(out, cap, "."); return 0;
    case 0xBF: snprintf(out, cap, "/"); return 0;
    case 0x25: return -10; /* VK_LEFT */
    case 0x26: return -11; /* VK_UP */
    case 0x27: return -12; /* VK_RIGHT */
    case 0x28: return -13; /* VK_DOWN */
    default:
        if (vk >= 0x60 && vk <= 0x69) { snprintf(out, cap, "N%d", vk - 0x60); return 0; }
        if (vk >= 0x70 && vk <= 0x7B) { snprintf(out, cap, "F%d", vk - 0x70 + 1); return 0; }
        snprintf(out, cap, "K");
        return 0;
    }
}

/* Primary bound virtual key from nnpad_kb_vk's packed value (primary | secondary << 8). */
static inline int primary_vk(int packed) {
    return (packed & 0xff) ? (packed & 0xff) : ((packed >> 8) & 0xff);
}

/* ================================================================ core_sys_btn (dual-channel RGB=back, A=front) */
static void core_swap_rows(uint8_t *rgba, int w, int row_a, int row_b) {
    int ya = row_a * CORE_CELL_STEP, yb = row_b * CORE_CELL_STEP;
    uint8_t tmp[CORE_CELL_W * 4];
    for (int j = 0; j < CORE_CELL_H; j++) {
        uint8_t *pa = rgba + ((size_t)(ya + j) * w) * 4;
        uint8_t *pb = rgba + ((size_t)(yb + j) * w) * 4;
        memcpy(tmp, pa, sizeof tmp);
        memcpy(pa, pb, sizeof tmp);
        memcpy(pb, tmp, sizeof tmp);
    }
}

/* Generic 4x4 supersampled dual-channel rasterizer for one 56x42 cell of core_sys_btn.
 * `eval(x, y, ud, &back, &front)` sets back=1 inside backing fill, front=1 on rim or glyph stroke. */
typedef void (*DualEval)(float x, float y, const void *ud, int *back, int *front);

static void core_render_cell(uint8_t *rgba, int w, int row, DualEval eval, const void *ud) {
    int y0 = row * CORE_CELL_STEP;
    for (int j = 0; j < CORE_CELL_H; j++) {
        uint8_t *dst = rgba + ((size_t)(y0 + j) * w) * 4;
        for (int i = 0; i < CORE_CELL_W; i++) {
            int cb = 0, cf = 0;
            for (int sy = 0; sy < 4; sy++) {
                float py = (float)j + (sy + 0.5f) * 0.25f;
                for (int sx = 0; sx < 4; sx++) {
                    float px = (float)i + (sx + 0.5f) * 0.25f;
                    int b = 0, f = 0;
                    eval(px, py, ud, &b, &f);
                    cb += b;
                    cf += f;
                }
            }
            uint8_t bv = (uint8_t)((cb * 255 + 8) / 16);
            uint8_t fv = (uint8_t)((cf * 255 + 8) / 16);
            dst[i * 4 + 0] = bv;
            dst[i * 4 + 1] = bv;
            dst[i * 4 + 2] = bv;
            dst[i * 4 + 3] = fv;
        }
    }
}

/* Standard rim rule matching Bayonetta Origins' core_sys_btn:
 * backing = (d <= 0.0), rim = (d >= -1.25 && d <= 0.90) -> crisp 2.15px outline around the backing. */
#define CORE_RIM_IN  (-1.25f)
#define CORE_RIM_OUT (0.90f)
#define CORE_CX      28.0f
#define CORE_CY      21.0f
#define CORE_DISC_R  12.2f

/* ---- PlayStation face button on core_sys_btn */
typedef struct { int sym; } PsFaceArgs;
static void eval_ps_face(float x, float y, const void *ud, int *back, int *front) {
    const PsFaceArgs *a = ud;
    float d = sd_circle(x, y, CORE_CX, CORE_CY, CORE_DISC_R);
    *back = d <= 0.0f;
    int rim = (d >= CORE_RIM_IN && d <= CORE_RIM_OUT);
    float ds = sd_ps_sym(x, y, CORE_CX, CORE_CY, 6.2f, a->sym);
    *front = rim || (ds <= 1.10f);
}

/* ---- System disc (kind: 0=Options/Menu 3 bars, 1=PS Create 3 rays, 2=Xbox View 2 windows) */
typedef struct { int kind; } SysDiscArgs;
static void eval_sys_disc(float x, float y, const void *ud, int *back, int *front) {
    const SysDiscArgs *a = ud;
    float d = sd_circle(x, y, CORE_CX, CORE_CY, CORE_DISC_R);
    *back = d <= 0.0f;
    int rim = (d >= CORE_RIM_IN && d <= CORE_RIM_OUT);
    int hit = 0;
    if (a->kind == 0) { /* 3 horizontal bars */
        for (int k = -1; k <= 1; k++)
            if (sd_seg(x, y, CORE_CX - 5.2f, CORE_CY + k * 4.0f, CORE_CX + 5.2f, CORE_CY + k * 4.0f) <= 1.05f) hit = 1;
    } else if (a->kind == 1) { /* PlayStation Create: 3 fanned rays */
        float by = CORE_CY + 4.4f, ty = CORE_CY - 4.8f;
        if (sd_seg(x, y, CORE_CX, by, CORE_CX, ty) <= 1.0f) hit = 1;
        if (sd_seg(x, y, CORE_CX - 2.6f, by, CORE_CX - 5.2f, ty + 1.4f) <= 1.0f) hit = 1;
        if (sd_seg(x, y, CORE_CX + 2.6f, by, CORE_CX + 5.2f, ty + 1.4f) <= 1.0f) hit = 1;
    } else { /* Xbox View: two overlapping rectangular frames */
        float d_back = fabsf(sd_rbox(x, y, CORE_CX - 5.8f, CORE_CY - 5.2f, CORE_CX + 1.8f, CORE_CY + 1.4f, 0.7f));
        float d_front_in = sd_rbox(x, y, CORE_CX - 1.8f, CORE_CY - 1.4f, CORE_CX + 5.8f, CORE_CY + 5.2f, 0.7f);
        if (fabsf(d_front_in) <= 0.95f) hit = 1;
        else if (d_back <= 0.95f && d_front_in > 0.45f) hit = 1;
    }
    *front = rim || hit;
}

/* ---- Bumper (L1/R1/LB/RB) & Trigger (L2/R2/LT/RT) on core_sys_btn */
typedef struct {
    float x0, y0, x1, y1, big_r, small_r;
    int left_curve;
    const char *label;
    float k, gap, hw, text_cy;
} ShoulderArgs;

static void eval_shoulder(float x, float y, const void *ud, int *back, int *front) {
    const ShoulderArgs *a = ud;
    float d = sd_shoulder(x, y, a->x0, a->y0, a->x1, a->y1, a->big_r, a->small_r, a->left_curve);
    *back = d <= 0.0f;
    int rim = (d >= CORE_RIM_IN && d <= CORE_RIM_OUT);
    float dt = sd_text_box(x, y, (a->x0 + a->x1) * 0.5f, a->text_cy, a->label, a->k, a->gap);
    *front = rim || (dt <= a->hw);
}

static void core_draw_bumper(uint8_t *rgba, int w, int row, const char *label, int left_curve) {
    ShoulderArgs a = { 14.0f, 10.5f, 42.0f, 31.5f, 6.2f, 2.8f, left_curve, label, 0, 0, 0, CORE_CY + 0.3f };
    text_fit(label, 19.0f, 11.0f, &a.k, &a.gap, &a.hw);
    core_render_cell(rgba, w, row, eval_shoulder, &a);
}

static void core_draw_trigger(uint8_t *rgba, int w, int row, const char *label, int left_curve) {
    ShoulderArgs a = { 15.0f, 8.5f, 41.0f, 33.5f, 10.0f, 3.0f, left_curve, label, 0, 0, 0, CORE_CY + 1.2f };
    text_fit(label, 18.0f, 11.5f, &a.k, &a.gap, &a.hw);
    core_render_cell(rgba, w, row, eval_shoulder, &a);
}

/* ---- Keyboard keycap on core_sys_btn */
typedef struct {
    float x0, y0, x1, y1, r;
    const char *label;
    float k, gap, hw;
} KeycapArgs;

static void eval_keycap(float x, float y, const void *ud, int *back, int *front) {
    const KeycapArgs *a = ud;
    float d = sd_rbox(x, y, a->x0, a->y0, a->x1, a->y1, a->r);
    *back = d <= 0.0f;
    int rim = (d >= CORE_RIM_IN && d <= CORE_RIM_OUT);
    float dt = sd_text_box(x, y, (a->x0 + a->x1) * 0.5f, (a->y0 + a->y1) * 0.5f, a->label, a->k, a->gap);
    *front = rim || (dt <= a->hw);
}

static void core_draw_keycap(uint8_t *rgba, int w, int row, const char *label) {
    int n = (int)strlen(label);
    float half_w = n <= 1 ? 12.5f : n == 2 ? 15.0f : n == 3 ? 17.5f : 20.0f;
    float half_h = 11.8f;
    KeycapArgs a = { CORE_CX - half_w, CORE_CY - half_h, CORE_CX + half_w, CORE_CY + half_h, 4.0f, label, 0, 0, 0 };
    text_fit(label, (half_w - 2.6f) * 2.0f, (half_h - 4.0f) * 2.0f, &a.k, &a.gap, &a.hw);
    core_render_cell(rgba, w, row, eval_keycap, &a);
}

/* ---- Pair of keycaps side by side (e.g. W / S or A / D) */
typedef struct {
    float x0a, x1a, x0b, x1b, y0, y1, r;
    const char *la, *lb;
    float ka, gapa, hwa, kb, gapb, hwb;
} KeyPairArgs;

static void eval_keypair(float x, float y, const void *ud, int *back, int *front) {
    const KeyPairArgs *a = ud;
    float da = sd_rbox(x, y, a->x0a, a->y0, a->x1a, a->y1, a->r);
    float db = sd_rbox(x, y, a->x0b, a->y0, a->x1b, a->y1, a->r);
    float d = da < db ? da : db;
    *back = d <= 0.0f;
    int rim = (da >= -1.15f && da <= 0.85f) || (db >= -1.15f && db <= 0.85f);
    float dta = sd_text_box(x, y, (a->x0a + a->x1a) * 0.5f, (a->y0 + a->y1) * 0.5f, a->la, a->ka, a->gapa);
    float dtb = sd_text_box(x, y, (a->x0b + a->x1b) * 0.5f, (a->y0 + a->y1) * 0.5f, a->lb, a->kb, a->gapb);
    *front = rim || (dta <= a->hwa) || (dtb <= a->hwb);
}

static void core_draw_keypair(uint8_t *rgba, int w, int row, const char *la, const char *lb) {
    KeyPairArgs a = { 6.5f, 26.2f, 29.8f, 49.5f, 9.8f, 32.2f, 3.6f, la, lb, 0, 0, 0, 0, 0, 0 };
    text_fit(la, 13.5f, 12.0f, &a.ka, &a.gapa, &a.hwa);
    text_fit(lb, 13.5f, 12.0f, &a.kb, &a.gapb, &a.hwb);
    core_render_cell(rgba, w, row, eval_keypair, &a);
}

/* ---- Arrow keycap on core_sys_btn (dir: 0=L, 1=U, 2=R, 3=D, 4=UD, 5=LR, 6=4-way) */
typedef struct { int dir; } ArrowArgs;
static void eval_arrow_key(float x, float y, const void *ud, int *back, int *front) {
    const ArrowArgs *a = ud;
    float d = sd_rbox(x, y, CORE_CX - 13.0f, CORE_CY - 12.0f, CORE_CX + 13.0f, CORE_CY + 12.0f, 4.2f);
    *back = d <= 0.0f;
    int rim = (d >= CORE_RIM_IN && d <= CORE_RIM_OUT);
    float da = sd_arrow(x, y, CORE_CX, CORE_CY, 5.8f, a->dir);
    *front = rim || (da <= 1.05f);
}

static void core_draw_arrow(uint8_t *rgba, int w, int row, int dir) {
    ArrowArgs a = { dir };
    core_render_cell(rgba, w, row, eval_arrow_key, &a);
}

/* ---- Mouse icon on core_sys_btn (button: 0=move camera, 1=LMB, 2=RMB, 3=MMB) */
typedef struct { int button; } MouseArgs;
static void eval_mouse(float x, float y, const void *ud, int *back, int *front) {
    const MouseArgs *a = ud;
    float mx0 = CORE_CX - 9.5f, mx1 = CORE_CX + 9.5f;
    float my0 = CORE_CY - 13.5f, my1 = CORE_CY + 13.5f;
    float mr = 9.2f;
    float split_y = my0 + 11.8f;
    float d = sd_rbox(x, y, mx0, my0, mx1, my1, mr);
    *back = d <= 0.0f;
    int rim = (d >= CORE_RIM_IN && d <= CORE_RIM_OUT);
    int hit = 0;
    if (d <= 0.0f) {
        /* horizontal split line & top vertical divider */
        if (fabsf(y - split_y) <= 0.90f) hit = 1;
        if (y <= split_y && fabsf(x - CORE_CX) <= 0.90f) hit = 1;
        /* active button highlight fill */
        if (a->button == 1 && y < split_y - 0.6f && x < CORE_CX - 0.6f) hit = 1;
        if (a->button == 2 && y < split_y - 0.6f && x > CORE_CX + 0.6f) hit = 1;
        /* scroll wheel */
        float dw = sd_rbox(x, y, CORE_CX - 2.1f, my0 + 3.2f, CORE_CX + 2.1f, my0 + 9.2f, 1.8f);
        if (a->button == 3 && dw <= 0.4f) hit = 1;
        else if (a->button != 3 && fabsf(dw) <= 0.75f && a->button == 0) hit = 1;
    }
    if (a->button == 0) {
        /* subtle left/right camera movement chevrons beside the mouse */
        float ax = 12.2f;
        float d1 = sd_seg(x, y, CORE_CX - ax - 3.2f, CORE_CY, CORE_CX - ax, CORE_CY - 3.2f);
        float d2 = sd_seg(x, y, CORE_CX - ax - 3.2f, CORE_CY, CORE_CX - ax, CORE_CY + 3.2f);
        float d3 = sd_seg(x, y, CORE_CX + ax + 3.2f, CORE_CY, CORE_CX + ax, CORE_CY - 3.2f);
        float d4 = sd_seg(x, y, CORE_CX + ax + 3.2f, CORE_CY, CORE_CX + ax, CORE_CY + 3.2f);
        float dm = d1 < d2 ? d1 : d2;
        if (d3 < dm) dm = d3;
        if (d4 < dm) dm = d4;
        if (dm <= 1.15f) { hit = 1; *back = 1; }
    }
    *front = rim || hit;
}

static void core_draw_mouse(uint8_t *rgba, int w, int row, int button) {
    MouseArgs a = { button };
    core_render_cell(rgba, w, row, eval_mouse, &a);
}

static void core_draw_kb_vk(uint8_t *rgba, int w, int row, int vk) {
    char buf[12];
    int kind = vk_describe(vk, buf, sizeof buf);
    if (kind == -1 || kind == -2 || kind == -3) { core_draw_mouse(rgba, w, row, -kind); return; }
    if (kind <= -10 && kind >= -13) { core_draw_arrow(rgba, w, row, -(kind + 10)); return; }
    core_draw_keycap(rgba, w, row, buf);
}

static void core_draw_kb_pair(uint8_t *rgba, int w, int row, int vk_a, int vk_b, int arrow_dir) {
    char a[12], b[12];
    int ka = vk_describe(vk_a, a, sizeof a);
    int kb = vk_describe(vk_b, b, sizeof b);
    if (ka <= -10 && kb <= -10) { core_draw_arrow(rgba, w, row, arrow_dir); return; }
    if (ka == -1) snprintf(a, sizeof a, "M1");
    else if (ka == -2) snprintf(a, sizeof a, "M2");
    else if (ka == -3) snprintf(a, sizeof a, "M3");
    else if (ka <= -10) snprintf(a, sizeof a, "%c", "LURD"[-(ka + 10)]);
    if (kb == -1) snprintf(b, sizeof b, "M1");
    else if (kb == -2) snprintf(b, sizeof b, "M2");
    else if (kb == -3) snprintf(b, sizeof b, "M3");
    else if (kb <= -10) snprintf(b, sizeof b, "%c", "LURD"[-(kb + 10)]);
    core_draw_keypair(rgba, w, row, a, b);
}

/* 4-way cluster (vk4 = {left, up, right, down}): arrows if all arrow keys, else "WASD"/"IJKL". */
static void core_draw_kb_4way(uint8_t *rgba, int w, int row, const int vk4[4]) {
    int all_arrows = 1;
    for (int i = 0; i < 4; i++) {
        char tmp[12];
        int k = vk_describe(vk4[i], tmp, sizeof tmp);
        if (k > -10 || k < -13) all_arrows = 0;
    }
    if (all_arrows) { core_draw_arrow(rgba, w, row, 6); return; }
    static const int order[4] = { 1, 0, 3, 2 }; /* U, L, D, R -> WASD */
    char lbl[5] = {0};
    for (int i = 0; i < 4; i++) {
        char tmp[12];
        int k = vk_describe(vk4[order[i]], tmp, sizeof tmp);
        lbl[i] = (k == 0 && tmp[0]) ? tmp[0] : (k <= -10 && k >= -13 ? "LURD"[-(k + 10)] : '?');
    }
    core_draw_keycap(rgba, w, row, lbl);
}

static void patch_core_sys_btn(uint8_t *rgba, int w, int fam, int by_letter, int mouse_cam, const int kb[25]) {
    if (fam == 1) return; /* Switch: keep original unmodified */
    if (fam == 2) {       /* PlayStation */
        PsFaceArgs a = { by_letter ? 0 : 1 }; /* Cross or Circle */
        PsFaceArgs b = { by_letter ? 1 : 0 }; /* Circle or Cross */
        PsFaceArgs x = { by_letter ? 2 : 3 }; /* Square or Triangle */
        PsFaceArgs y = { by_letter ? 3 : 2 }; /* Triangle or Square */
        core_render_cell(rgba, w, ROW_A, eval_ps_face, &a);
        core_render_cell(rgba, w, ROW_B, eval_ps_face, &b);
        core_render_cell(rgba, w, ROW_X, eval_ps_face, &x);
        core_render_cell(rgba, w, ROW_Y, eval_ps_face, &y);
        core_draw_bumper(rgba, w, ROW_L, "L1", 1);
        core_draw_bumper(rgba, w, ROW_R, "R1", 0);
        core_draw_trigger(rgba, w, ROW_ZL, "L2", 1);
        core_draw_trigger(rgba, w, ROW_ZR, "R2", 0);
        SysDiscArgs opt = { 0 }, crt = { 1 };
        core_render_cell(rgba, w, ROW_PLUS, eval_sys_disc, &opt);
        core_render_cell(rgba, w, ROW_MINUS, eval_sys_disc, &crt);
        return;
    }
    if (fam == 3) {       /* Xbox */
        if (!by_letter) {
            core_swap_rows(rgba, w, ROW_A, ROW_B);
            core_swap_rows(rgba, w, ROW_X, ROW_Y);
        }
        core_draw_bumper(rgba, w, ROW_L, "LB", 1);
        core_draw_bumper(rgba, w, ROW_R, "RB", 0);
        core_draw_trigger(rgba, w, ROW_ZL, "LT", 1);
        core_draw_trigger(rgba, w, ROW_ZR, "RT", 0);
        SysDiscArgs menu = { 0 }, vw = { 2 };
        core_render_cell(rgba, w, ROW_PLUS, eval_sys_disc, &menu);
        core_render_cell(rgba, w, ROW_MINUS, eval_sys_disc, &vw);
        return;
    }
    /* Family 4: Keyboard & Mouse */
    core_draw_kb_vk(rgba, w, ROW_A,     kb[0]);
    core_draw_kb_vk(rgba, w, ROW_B,     kb[1]);
    core_draw_kb_vk(rgba, w, ROW_X,     kb[2]);
    core_draw_kb_vk(rgba, w, ROW_Y,     kb[3]);
    core_draw_kb_vk(rgba, w, ROW_L3,    kb[4]);
    core_draw_kb_vk(rgba, w, ROW_R3,    kb[5]);
    core_draw_kb_vk(rgba, w, ROW_L,     kb[6]);
    core_draw_kb_vk(rgba, w, ROW_R,     kb[7]);
    core_draw_kb_vk(rgba, w, ROW_ZL,    kb[8]);
    core_draw_kb_vk(rgba, w, ROW_ZR,    kb[9]);
    core_draw_kb_vk(rgba, w, ROW_PLUS,  kb[10]);
    core_draw_kb_vk(rgba, w, ROW_MINUS, kb[11]);

    /* Left stick: kb[16..19] = L, U, R, D */
    core_draw_kb_4way(rgba, w, ROW_LS, &kb[16]);
    core_draw_kb_vk(rgba, w, ROW_LS_U, kb[17]);
    core_draw_kb_vk(rgba, w, ROW_LS_D, kb[19]);
    core_draw_kb_vk(rgba, w, ROW_LS_L, kb[16]);
    core_draw_kb_vk(rgba, w, ROW_LS_R, kb[18]);
    core_draw_kb_pair(rgba, w, ROW_LS_UD, kb[17], kb[19], 4);
    core_draw_kb_pair(rgba, w, ROW_LS_LR, kb[16], kb[18], 5);

    /* Right stick: mouse move if mouse_camera is on, else kb[20..23] */
    if (mouse_cam) {
        for (int r = ROW_RS; r <= ROW_RS_LR; r++) core_draw_mouse(rgba, w, r, 0);
    } else {
        core_draw_kb_4way(rgba, w, ROW_RS, &kb[20]);
        core_draw_kb_vk(rgba, w, ROW_RS_U, kb[21]);
        core_draw_kb_vk(rgba, w, ROW_RS_D, kb[23]);
        core_draw_kb_vk(rgba, w, ROW_RS_L, kb[20]);
        core_draw_kb_vk(rgba, w, ROW_RS_R, kb[22]);
        core_draw_kb_pair(rgba, w, ROW_RS_UD, kb[21], kb[23], 4);
        core_draw_kb_pair(rgba, w, ROW_RS_LR, kb[20], kb[22], 5);
    }

    /* D-pad (btn_030..036) & Joy-Con directional buttons (btn_060..066): kb[12..15] = L, U, R, D */
    const int dp_bases[2] = { ROW_DP, ROW_JDP };
    for (int b = 0; b < 2; b++) {
        int base = dp_bases[b];
        core_draw_kb_4way(rgba, w, base + 0, &kb[12]);
        core_draw_kb_vk(rgba, w, base + 1, kb[13]);
        core_draw_kb_vk(rgba, w, base + 2, kb[15]);
        core_draw_kb_vk(rgba, w, base + 3, kb[12]);
        core_draw_kb_vk(rgba, w, base + 4, kb[14]);
        core_draw_kb_pair(rgba, w, base + 5, kb[13], kb[15], 4);
        core_draw_kb_pair(rgba, w, base + 6, kb[12], kb[14], 5);
    }
}

/* ================================================================ hud_icon (512x512 RGBA8 QTE buttons) */
/* hud_qte_01..04 are 40x40 discs: RGB=255 inside r=15.5 (0 outside -> 1.5px dark outer border),
 * Alpha=255 inside r=17.0 with the glyph cut out (Alpha=0). */
static void hud_qte_swap(uint8_t *rgba, int w, RectPos a, RectPos b) {
    uint8_t tmp[40 * 4];
    for (int j = 0; j < 40; j++) {
        uint8_t *pa = rgba + ((size_t)(a.y + j) * w + a.x) * 4;
        uint8_t *pb = rgba + ((size_t)(b.y + j) * w + b.x) * 4;
        memcpy(tmp, pa, sizeof tmp);
        memcpy(pa, pb, sizeof tmp);
        memcpy(pb, tmp, sizeof tmp);
    }
}

static void hud_qte_draw_ps(uint8_t *rgba, int w, RectPos pos, int sym) {
    const float cx = 20.0f, cy = 20.0f;
    for (int j = 0; j < 40; j++) {
        uint8_t *dst = rgba + ((size_t)(pos.y + j) * w + pos.x) * 4;
        for (int i = 0; i < 40; i++) {
            int cw = 0, ca = 0;
            for (int sy = 0; sy < 4; sy++) {
                float py = j + (sy + 0.5f) * 0.25f;
                for (int sx = 0; sx < 4; sx++) {
                    float px = i + (sx + 0.5f) * 0.25f;
                    float dc = sd_circle(px, py, cx, cy, 17.0f);
                    float di = sd_circle(px, py, cx, cy, 15.5f);
                    float ds = sd_ps_sym(px, py, cx, cy, 8.2f, sym);
                    int cut = (ds <= 1.55f);
                    if (di <= 0.0f) cw++;
                    if (dc <= 0.0f && !cut) ca++;
                }
            }
            uint8_t rgb = (uint8_t)((cw * 255 + 8) / 16);
            uint8_t alp = (uint8_t)((ca * 255 + 8) / 16);
            dst[i * 4 + 0] = rgb;
            dst[i * 4 + 1] = rgb;
            dst[i * 4 + 2] = rgb;
            dst[i * 4 + 3] = alp;
        }
    }
}

static void hud_qte_draw_kb(uint8_t *rgba, int w, RectPos pos, int vk) {
    char buf[12];
    int kind = vk_describe(vk, buf, sizeof buf);
    float k = 1.0f, gap = 0.0f, hw = 1.0f;
    if (kind == 0) text_fit(buf, 23.0f, 15.0f, &k, &gap, &hw);
    const float cx = 20.0f, cy = 20.0f;
    for (int j = 0; j < 40; j++) {
        uint8_t *dst = rgba + ((size_t)(pos.y + j) * w + pos.x) * 4;
        for (int i = 0; i < 40; i++) {
            int cw = 0, ca = 0;
            for (int sy = 0; sy < 4; sy++) {
                float py = j + (sy + 0.5f) * 0.25f;
                for (int sx = 0; sx < 4; sx++) {
                    float px = i + (sx + 0.5f) * 0.25f;
                    float dout, din;
                    int cut = 0;
                    if (kind == -1 || kind == -2 || kind == -3) {
                        dout = sd_rbox(px, py, 8.5f, 3.0f, 31.5f, 37.0f, 11.2f);
                        din  = sd_rbox(px, py, 10.0f, 4.5f, 30.0f, 35.5f, 9.7f);
                        float split_y = 17.5f;
                        if (din <= 0.0f) {
                            if (fabsf(py - split_y) <= 1.05f) cut = 1;
                            if (py <= split_y && fabsf(px - cx) <= 1.05f) cut = 1;
                            if (kind == -1 && py < split_y - 0.8f && px < cx - 0.8f) cut = 1;
                            if (kind == -2 && py < split_y - 0.8f && px > cx + 0.8f) cut = 1;
                            if (kind == -3 && sd_rbox(px, py, cx - 2.6f, 8.0f, cx + 2.6f, 15.0f, 2.2f) <= 0.0f) cut = 1;
                        }
                    } else {
                        dout = sd_rbox(px, py, 3.0f, 4.0f, 37.0f, 36.0f, 5.5f);
                        din  = sd_rbox(px, py, 4.5f, 5.5f, 35.5f, 34.5f, 4.2f);
                        if (kind <= -10 && kind >= -13) cut = sd_arrow(px, py, cx, cy, 7.5f, -(kind + 10)) <= 1.35f;
                        else cut = sd_text_box(px, py, cx, cy, buf, k, gap) <= hw * 1.15f;
                    }
                    if (din <= 0.0f) cw++;
                    if (dout <= 0.0f && !cut) ca++;
                }
            }
            uint8_t rgb = (uint8_t)((cw * 255 + 8) / 16);
            uint8_t alp = (uint8_t)((ca * 255 + 8) / 16);
            dst[i * 4 + 0] = rgb;
            dst[i * 4 + 1] = rgb;
            dst[i * 4 + 2] = rgb;
            dst[i * 4 + 3] = alp;
        }
    }
}

static void patch_hud_icon(uint8_t *rgba, int w, int fam, int by_letter, const int kb[25]) {
    if (fam == 1) return;
    if (fam == 3) {
        if (!by_letter) {
            hud_qte_swap(rgba, w, k_hud_qte_a, k_hud_qte_b);
            hud_qte_swap(rgba, w, k_hud_qte_x, k_hud_qte_y);
        }
        return;
    }
    if (fam == 2) {
        hud_qte_draw_ps(rgba, w, k_hud_qte_a, by_letter ? 0 : 1);
        hud_qte_draw_ps(rgba, w, k_hud_qte_b, by_letter ? 1 : 0);
        hud_qte_draw_ps(rgba, w, k_hud_qte_x, by_letter ? 2 : 3);
        hud_qte_draw_ps(rgba, w, k_hud_qte_y, by_letter ? 3 : 2);
        return;
    }
    hud_qte_draw_kb(rgba, w, k_hud_qte_a, kb[0]);
    hud_qte_draw_kb(rgba, w, k_hud_qte_b, kb[1]);
    hud_qte_draw_kb(rgba, w, k_hud_qte_x, kb[2]);
    hud_qte_draw_kb(rgba, w, k_hud_qte_y, kb[3]);
}

/* ================================================================ hud_main (L-stick QTE wiggle sprites for KBM) */
static void hud_qbtn_draw_kb(uint8_t *rgba, int w, RectPos pos, int vk) {
    char buf[12];
    int kind = vk_describe(vk, buf, sizeof buf);
    float k = 1.0f, gap = 0.0f, hw = 1.0f;
    if (kind == 0) text_fit(buf, 22.0f, 14.0f, &k, &gap, &hw);
    const float cx = 28.0f, cy = 21.0f;
    for (int j = 0; j < 42; j++) {
        uint8_t *dst = rgba + ((size_t)(pos.y + j) * w + pos.x) * 4;
        for (int i = 0; i < 56; i++) {
            float cr = 0.0f, cg = 0.0f, cb = 0.0f, ca = 0.0f;
            for (int sy = 0; sy < 4; sy++) {
                float py = j + (sy + 0.5f) * 0.25f;
                for (int sx = 0; sx < 4; sx++) {
                    float px = i + (sx + 0.5f) * 0.25f;
                    float d = sd_rbox(px, py, 12.0f, 6.0f, 44.0f, 36.0f, 6.0f);
                    if (d > 1.8f) continue;
                    float sr, sg, sb, sa = 1.0f;
                    int glyph = 0;
                    if (kind <= -10 && kind >= -13) glyph = sd_arrow(px, py, cx, cy, 7.0f, -(kind + 10)) <= 1.3f;
                    else if (kind == 0) glyph = sd_text_box(px, py, cx, cy, buf, k, gap) <= hw * 1.1f;
                    if (d > 0.0f) {
                        /* slate outer border matching hud_qbtn */
                        sr = 68.0f; sg = 76.0f; sb = 92.0f;
                        sa = clampf(1.0f - d / 1.8f, 0.0f, 1.0f);
                    } else if (d > -2.0f || glyph) {
                        /* dark slate rim & letter */
                        sr = 68.0f; sg = 76.0f; sb = 92.0f;
                    } else {
                        /* warm coral-pink face matching hud_qbtn */
                        sr = 242.0f; sg = 138.0f; sb = 134.0f;
                    }
                    cr += sr * sa; cg += sg * sa; cb += sb * sa; ca += sa;
                }
            }
            if (ca > 0.0f) {
                dst[i * 4 + 0] = (uint8_t)clampf(cr / ca + 0.5f, 0.0f, 255.0f);
                dst[i * 4 + 1] = (uint8_t)clampf(cg / ca + 0.5f, 0.0f, 255.0f);
                dst[i * 4 + 2] = (uint8_t)clampf(cb / ca + 0.5f, 0.0f, 255.0f);
                dst[i * 4 + 3] = (uint8_t)clampf((ca / 16.0f) * 255.0f + 0.5f, 0.0f, 255.0f);
            } else {
                dst[i * 4 + 0] = dst[i * 4 + 1] = dst[i * 4 + 2] = dst[i * 4 + 3] = 0;
            }
        }
    }
}

static void patch_hud_main(uint8_t *rgba, int w, int fam, const int kb[25]) {
    if (fam != 4) return;
    for (int i = 0; i < 4; i++) hud_qbtn_draw_kb(rgba, w, k_hud_qbtn[i], kb[k_hud_qbtn_kb[i]]);
}

/* ================================================================ Public patching entry (also unit-testable) */
void prompts_patch_ex(int atlas_id, uint8_t *linear_rgba, int w, int h, int nvn_format,
                      int fam, int by_letter, int mouse_cam, const int kb[25]) {
    if (!linear_rgba || fam <= 1) return;
    if (atlas_id == ATLAS_CORE_SYS_BTN && nvn_format == FMT_RGBA8 && w == 64 && h == 2048) {
        patch_core_sys_btn(linear_rgba, w, fam, by_letter, mouse_cam, kb);
    } else if (atlas_id == ATLAS_HUD_ICON && nvn_format == FMT_RGBA8 && w == 512 && h == 512) {
        patch_hud_icon(linear_rgba, w, fam, by_letter, kb);
    } else if (atlas_id == ATLAS_HUD_MAIN && w == 2048 && h == 2048) {
        patch_hud_main(linear_rgba, w, fam, kb);
    }
}

/* ================================================================ Runtime state, hashing, & hooks */
static uint64_t fnv1a64(const uint8_t *p, size_t n) {
    uint64_t h = 0xcbf29ce484222325ULL;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 0x100000001b3ULL;
    return h;
}

static int eq_ci(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++; b++;
    }
    return *a == 0 && *b == 0;
}

static int parse_env_family(void) {
    const char *e = getenv("SB_PROMPTS");
    if (!e || !e[0]) return 0;
    if (eq_ci(e, "switch")) return 1;
    if (eq_ci(e, "playstation") || eq_ci(e, "ps") || eq_ci(e, "ps4") || eq_ci(e, "ps5")) return 2;
    if (eq_ci(e, "xbox")) return 3;
    if (eq_ci(e, "keyboard") || eq_ci(e, "kbm") || eq_ci(e, "kb")) return 4;
    return 0;
}

static int active_family(void) {
    int ov = parse_env_family();
    if (ov) return ov;
#ifndef PROMPTS_STANDALONE
    return nnpad_button_prompts();
#else
    return 1;
#endif
}

static const char *family_name(int fam) {
    switch (fam) {
    case 2: return "PlayStation";
    case 3: return "Xbox";
    case 4: return "Keyboard & Mouse";
    default: return "Switch";
    }
}

int prompts_identify(int nvn_format, int w, int h, int levels, int layers, size_t data_size, const uint8_t *swizzled) {
    (void)levels;
    if (!swizzled || layers != 1) return 0;
    int id = 0;
    const char *tag = NULL;
    if (nvn_format == FMT_RGBA8 && w == 64 && h == 2048 && data_size == 524288) {
        if (fnv1a64(swizzled, data_size) == HASH_CORE_SYS_BTN) { id = ATLAS_CORE_SYS_BTN; tag = "core_sys_btn (64x2048 RGBA8)"; }
    } else if (nvn_format == FMT_RGBA8 && w == 512 && h == 512 && data_size == 1048576) {
        if (fnv1a64(swizzled, data_size) == HASH_HUD_ICON) { id = ATLAS_HUD_ICON; tag = "hud_icon (512x512 RGBA8)"; }
    } else if (nvn_format == FMT_ASTC4 && w == 2048 && h == 2048 && data_size == 4194304) {
        if (fnv1a64(swizzled, data_size) == HASH_HUD_MAIN) { id = ATLAS_HUD_MAIN; tag = "hud_main (2048x2048 ASTC4)"; }
    }
    if (id && getenv("SB_PROMPTS_LOG"))
        printf("prompts: identified %s (family=%s)\n", tag, family_name(active_family()));
    return id;
}

uint64_t prompts_state_key(int atlas_id) {
    int fam = active_family();
    if (atlas_id == ATLAS_HUD_MAIN) {
        /* hud_main only changes for Keyboard L-stick bindings (W/A/S/D). */
        if (fam != 4) return 1ULL;
        uint64_t k = 0x9e3779b97f4a7c15ULL ^ 4ULL;
#ifndef PROMPTS_STANDALONE
        for (int i = 16; i < 20; i++) k = (k ^ (uint64_t)primary_vk(nnpad_kb_vk(i))) * 0x100000001b3ULL;
#endif
        return k;
    }
    int by_letter = 0, mouse_cam = 0;
#ifndef PROMPTS_STANDALONE
    if (fam == 2 || fam == 3) by_letter = nnpad_prompts_by_letter() != 0;
    if (fam == 4) mouse_cam = nnpad_mouse_cfg(NULL, NULL) != 0;
#endif
    uint64_t k = ((uint64_t)fam << 8) | ((uint64_t)by_letter << 1) | (uint64_t)mouse_cam;
    if (fam == 4) {
#ifndef PROMPTS_STANDALONE
        for (int i = 0; i < 25; i++) k = (k ^ (uint64_t)primary_vk(nnpad_kb_vk(i))) * 0x100000001b3ULL;
#endif
    }
    return k;
}

int prompts_needs_rgba_patch(int atlas_id) {
    int fam = active_family();
    if (atlas_id == ATLAS_HUD_MAIN) return fam == 4;
    return atlas_id > 0 && fam > 1;
}

void prompts_patch(int atlas_id, uint8_t *linear_rgba, int w, int h, int nvn_format) {
    int fam = active_family();
    int by_letter = 0, mouse_cam = 0;
    int kb[25] = {0};
#ifndef PROMPTS_STANDALONE
    if (fam == 2 || fam == 3) by_letter = nnpad_prompts_by_letter() != 0;
    if (fam == 4) {
        mouse_cam = nnpad_mouse_cfg(NULL, NULL) != 0;
        for (int i = 0; i < 25; i++) kb[i] = primary_vk(nnpad_kb_vk(i));
    }
#endif
    static int last_fam = -1, last_letter = -1;
    if (atlas_id == ATLAS_CORE_SYS_BTN && (fam != last_fam || by_letter != last_letter)) {
        last_fam = fam;
        last_letter = by_letter;
        printf("button prompts: %s%s\n", family_name(fam), by_letter ? ", face buttons by printed letter" : "");
    }
    prompts_patch_ex(atlas_id, linear_rgba, w, h, nvn_format, fam, by_letter, mouse_cam, kb);
}
