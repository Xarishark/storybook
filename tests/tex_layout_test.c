/* runtime/tex_decode.c tex_layout: a packaged layout's block height of 32 GOBs (byte 0 = 5) is kept. The dream's 1024x1024
 * R8 fog mask has it; read with the rule's 16 GOBs its 64x128 half blocks change places (square patches in the fog).
 *   clang -O2 -Wall -I runtime tests/tex_layout_test.c runtime/tex_decode.c -lm -o /tmp/tex_layout_test && /tmp/tex_layout_test */
#include <stdio.h>
#include <stdlib.h>
#include "tex_decode.h"

int main(void) {
    enum { W = 1024, H = 1024 };
    TexLayout L;
    int bad = 0;
    uint8_t *bl = calloc(W, H), *lin = calloc(W, H);
    if (tex_layout(&L, TEX_TARGET_2D, 0x1, W, H, 1, 1, 0, 0, 5, 2) || L.lvl_bh_log2[0] != 5 || L.lvl_size[0] != (size_t)W * H) { printf("FAILED: layout: block height log2 %d, size %zu\n", L.lvl_bh_log2[0], L.lvl_size[0]); return 1; }
    /* one block is 64 bytes x 256 rows = 16384 bytes, blocks in x then y: the byte of block n is n */
    for (size_t i = 0; i < (size_t)W * H; i++) bl[i] = (uint8_t)(i / 16384);
    tex_deswizzle_level(&L, 0, bl, lin);
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) bad += lin[(size_t)y * W + x] != (uint8_t)(y / 256 * 16 + x / 64);
    if (bad) { printf("FAILED: %d texels of a 32-GOB block layout are in the wrong block\n", bad); return 1; }
    if (tex_layout(&L, TEX_TARGET_2D, 0x1, W, H, 1, 1, 0, 0, -1, 0) || L.lvl_bh_log2[0] != 4) { printf("FAILED: the rule gives block height log2 %d for 1024 rows, not 4\n", L.lvl_bh_log2[0]); return 1; }
    printf("tex_layout_test: ok\n");
    return 0;
}
