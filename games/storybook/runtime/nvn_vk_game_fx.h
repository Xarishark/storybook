/* Game-specific fragment stage classification (included by runtime/nvn_vk_m4.c before stage_fx).
 *
 * Bayonetta Origins: Cereza and the Lost Demon (PRJ_041):
 *   - FX_GRAIN (tonemap + film grain): shader2.dat / filtershadertonemap.pso (1,936 bytes)
 *     The game's sole tonemap stage: reads the 1600x900 R11G11B10F HDR scene buffer (u0), 256x16 color grading LUT (u1),
 *     200x112 R11G11B10F bloom (u2) and exposure SSBO (s5[0]), applies the Uchimura curve (c4[16..23]), film grain (c4[13]),
 *     sRGB encoding, LUT grading, and gamma/tint (c4[3..4]), and writes into a 1600x900 R11G11B10F target consumed by FXAA.
 *   - FX_DOWN (bloom first downsample): shader.dat / filterdownsample.pso (400 bytes)
 *     Reads the finished 1600x900 R11G11B10F HDR scene buffer into the 800x450 bloom pyramid. */
static int game_stage_fx(uint64_t h) {
    if (h == 0x291c2d2d12212825ULL) return FX_GRAIN;
    if (h == 0x10e253590a65e8e9ULL) return FX_DOWN;
    return 0;
}
