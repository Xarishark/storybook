/* Unit tests for Bayonetta Origins (Storybook) dynamic button prompts (games/storybook/runtime/prompts.c).
 * Build & run:
 *   cc -O2 -Wall -Wextra -Iruntime -I. tests/prompts_test.c -lm -o /tmp/prompts_test && /tmp/prompts_test */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PROMPTS_STANDALONE
#include "games/storybook/runtime/prompts.c"

static int g_pass, g_fail;
static void check(int ok, const char *msg) {
    if (ok) { g_pass++; }
    else { g_fail++; fprintf(stderr, "FAIL: %s\n", msg); }
}

static int cell_sum(const uint8_t *rgba, int w, int x0, int y0, int cw, int ch, int chan) {
    int s = 0;
    for (int j = 0; j < ch; j++)
        for (int i = 0; i < cw; i++)
            s += rgba[((size_t)(y0 + j) * w + x0 + i) * 4 + chan];
    return s;
}

static int cell_eq(const uint8_t *a, const uint8_t *b, int w, int x0, int y0, int cw, int ch) {
    for (int j = 0; j < ch; j++)
        if (memcmp(a + ((size_t)(y0 + j) * w + x0) * 4, b + ((size_t)(y0 + j) * w + x0) * 4, (size_t)cw * 4) != 0)
            return 0;
    return 1;
}

int main(void) {
    const int kb_def[25] = {
        0x02, 0x20, 0x01, 'E', 'C', 0x04, 'R', 'F', 'Q', 0xA0, 0x1B, 0x09,
        0x25, 0x26, 0x27, 0x28,
        'A', 'W', 'D', 'S',
        'J', 'I', 'L', 'K',
        0xA2
    };
    const int kb_custom[25] = {
        'K', 'J', 'U', 'I', 'V', 'B', '1', '2', '3', '4', 0x0D, 0x08,
        '5', '6', '7', '8',
        'F', 'T', 'H', 'G',
        'N', 'Y', 'M', 'P',
        0xA2
    };

    /* 1. Identification rejects wrong format / size / unknown hash (e.g., user mod) */
    uint8_t *dummy = calloc(1, 524288);
    check(prompts_identify(FMT_RGBA8, 64, 2048, 1, 1, 524288, dummy) == 0, "identify rejects zeroed core_sys_btn");
    check(prompts_identify(FMT_RGBA8, 64, 2048, 1, 2, 524288, dummy) == 0, "identify rejects layers != 1");
    check(prompts_identify(FMT_RGBA8, 128, 2048, 1, 1, 524288, dummy) == 0, "identify rejects wrong dimensions");
    free(dummy);

    /* 2. core_sys_btn patching: fill synthetic sentinel pattern per row to verify exact swaps & bounds */
    size_t core_sz = (size_t)64 * 2048 * 4;
    uint8_t *orig = malloc(core_sz), *buf = malloc(core_sz);
    for (int r = 0; r < 46; r++) {
        uint8_t tag = (uint8_t)(0x20 + r);
        for (int j = 0; j < CORE_CELL_H; j++)
            memset(orig + ((size_t)(r * CORE_CELL_STEP + j) * 64) * 4, tag, CORE_CELL_W * 4);
    }

    /* Switch: untouched */
    memcpy(buf, orig, core_sz);
    prompts_patch_ex(ATLAS_CORE_SYS_BTN, buf, 64, 2048, FMT_RGBA8, 1, 0, 1, kb_def);
    check(memcmp(buf, orig, core_sz) == 0, "Switch leaves core_sys_btn completely unmodified");

    /* PlayStation: face/shoulders/triggers/+/- painted with both RGB backing and Alpha foreground; sticks/neutral untouched */
    memcpy(buf, orig, core_sz);
    prompts_patch_ex(ATLAS_CORE_SYS_BTN, buf, 64, 2048, FMT_RGBA8, 2, 0, 1, kb_def);
    for (int r = 0; r <= ROW_PLUS; r++) {
        int rb = cell_sum(buf, 64, 0, r * CORE_CELL_STEP, CORE_CELL_W, CORE_CELL_H, 0);
        int af = cell_sum(buf, 64, 0, r * CORE_CELL_STEP, CORE_CELL_W, CORE_CELL_H, 3);
        check(rb > 0 && af > 0, "PlayStation cell has both backing RGB and foreground Alpha");
    }
    check(cell_eq(buf, orig, 64, 0, ROW_LS * CORE_CELL_STEP, CORE_CELL_W, CORE_CELL_H), "PlayStation keeps L-stick untouched");
    check(cell_eq(buf, orig, 64, 0, 35 * CORE_CELL_STEP, CORE_CELL_W, CORE_CELL_H), "PlayStation keeps neutral icons untouched");

    /* PlayStation positional vs printed-letter swaps A<->B and X<->Y */
    uint8_t *buf2 = malloc(core_sz);
    memcpy(buf2, orig, core_sz);
    prompts_patch_ex(ATLAS_CORE_SYS_BTN, buf2, 64, 2048, FMT_RGBA8, 2, 1, 1, kb_def);
    check(cell_eq(buf, buf2, 64, 0, ROW_A * CORE_CELL_STEP, CORE_CELL_W, CORE_CELL_H) == 0, "PlayStation A differs between positional and printed-letter");
    check(memcmp(buf + (size_t)(ROW_A * CORE_CELL_STEP) * 64 * 4, buf2 + (size_t)(ROW_B * CORE_CELL_STEP) * 64 * 4, 64 * 4 * CORE_CELL_H) == 0,
          "PlayStation positional A matches printed-letter B (Circle)");

    /* Xbox positional swaps original A<->B and X<->Y cells */
    memcpy(buf, orig, core_sz);
    prompts_patch_ex(ATLAS_CORE_SYS_BTN, buf, 64, 2048, FMT_RGBA8, 3, 0, 1, kb_def);
    check(memcmp(buf + (size_t)(ROW_A * CORE_CELL_STEP) * 64 * 4, orig + (size_t)(ROW_B * CORE_CELL_STEP) * 64 * 4, CORE_CELL_W * 4) == 0,
          "Xbox positional swaps game A and B cells");
    check(memcmp(buf + (size_t)(ROW_X * CORE_CELL_STEP) * 64 * 4, orig + (size_t)(ROW_Y * CORE_CELL_STEP) * 64 * 4, CORE_CELL_W * 4) == 0,
          "Xbox positional swaps game X and Y cells");
    /* Xbox printed-letter keeps original A/B/X/Y cells */
    memcpy(buf2, orig, core_sz);
    prompts_patch_ex(ATLAS_CORE_SYS_BTN, buf2, 64, 2048, FMT_RGBA8, 3, 1, 1, kb_def);
    check(cell_eq(buf2, orig, 64, 0, ROW_A * CORE_CELL_STEP, CORE_CELL_W, CORE_CELL_H), "Xbox printed-letter keeps original A cell");

    /* Keyboard & Mouse: paints face/shoulders/triggers/sticks/dpad/joy-dpad; leaves neutral rows 33..38 untouched */
    memcpy(buf, orig, core_sz);
    prompts_patch_ex(ATLAS_CORE_SYS_BTN, buf, 64, 2048, FMT_RGBA8, 4, 0, 1, kb_def);
    for (int r = 0; r < 46; r++) {
        if (r >= 33 && r <= 38) {
            check(cell_eq(buf, orig, 64, 0, r * CORE_CELL_STEP, CORE_CELL_W, CORE_CELL_H), "KBM leaves neutral icons untouched");
        } else {
            int rb = cell_sum(buf, 64, 0, r * CORE_CELL_STEP, CORE_CELL_W, CORE_CELL_H, 0);
            int af = cell_sum(buf, 64, 0, r * CORE_CELL_STEP, CORE_CELL_W, CORE_CELL_H, 3);
            check(rb > 0 && af > 0, "KBM cell has both backing RGB and foreground Alpha");
        }
    }

    /* Custom KBM bindings produce different glyphs from default bindings */
    memcpy(buf2, orig, core_sz);
    prompts_patch_ex(ATLAS_CORE_SYS_BTN, buf2, 64, 2048, FMT_RGBA8, 4, 0, 0, kb_custom);
    check(!cell_eq(buf, buf2, 64, 0, ROW_ZL * CORE_CELL_STEP, CORE_CELL_W, CORE_CELL_H), "Custom ZL binding updates cell");
    check(!cell_eq(buf, buf2, 64, 0, ROW_RS * CORE_CELL_STEP, CORE_CELL_W, CORE_CELL_H), "mouse_cam off changes RS from mouse to keys");

    /* 3. hud_icon QTE patching */
    size_t hud_sz = (size_t)512 * 512 * 4;
    uint8_t *horig = calloc(1, hud_sz), *hbuf = malloc(hud_sz);
    memset(horig + ((size_t)k_hud_qte_a.y * 512 + k_hud_qte_a.x) * 4, 0xAA, 40 * 4);
    memset(horig + ((size_t)k_hud_qte_b.y * 512 + k_hud_qte_b.x) * 4, 0xBB, 40 * 4);
    memcpy(hbuf, horig, hud_sz);
    prompts_patch_ex(ATLAS_HUD_ICON, hbuf, 512, 512, FMT_RGBA8, 3, 0, 1, kb_def);
    check(hbuf[((size_t)k_hud_qte_a.y * 512 + k_hud_qte_a.x) * 4] == 0xBB, "hud_icon Xbox positional swaps A and B");
    memcpy(hbuf, horig, hud_sz);
    prompts_patch_ex(ATLAS_HUD_ICON, hbuf, 512, 512, FMT_RGBA8, 2, 0, 1, kb_def);
    check(cell_sum(hbuf, 512, k_hud_qte_a.x, k_hud_qte_a.y, 40, 40, 3) > 0, "hud_icon PlayStation draws Circle QTE");
    memcpy(hbuf, horig, hud_sz);
    prompts_patch_ex(ATLAS_HUD_ICON, hbuf, 512, 512, FMT_RGBA8, 4, 0, 1, kb_def);
    check(cell_sum(hbuf, 512, k_hud_qte_y.x, k_hud_qte_y.y, 40, 40, 3) > 0, "hud_icon KBM draws E keycap QTE");

    free(orig); free(buf); free(buf2); free(horig); free(hbuf);
    {   /* the numpad's operators and the punctuation keys get their own keycap names, each drawn by prompt_art.h */
        static const struct { int vk; const char *s; } k[] = {{0x6A, "N*"}, {0x6B, "N+"}, {0x6D, "N-"}, {0x6E, "N."}, {0x6F, "N/"},
            {0xBB, "+"}, {0xBC, ","}, {0xBD, "-"}, {0xBE, "."}, {0xBF, "/"}, {0x14, "CAP"}};
        int ok = 1;
        for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
            char b[12] = "";
            ok = ok && vk_describe(k[i].vk, b, sizeof b) == 0 && !strcmp(b, k[i].s);
            for (const char *c = b; *c; c++) ok = ok && letter(*c)[0];
        }
        check(ok, "numpad operator and punctuation keys: N* N+ N- N. N/ + , - . / CAP, every character with strokes");
    }
    printf("prompts_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
