/* Shim of the game DLL generated WITH landing-pad resume entries (tools/sbbuild/src/lifter/eh.rs).
 * Everything of game_shim.c, plus what the exception unwinder needs from main: the resume table, and the host's
 * nro_catch_call for the functions that have a catch handler. The host finds game_eh_bind with GetProcAddress
 * (nncxxrt.c), so an exe works with either kind of DLL. */
#include "game_shim.c"
#include "scene_step.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Weak references to lifted game functions so stand-in / smoke builds (tools/sbbuild/src/smoke.rs) still link. */
#define B3_FN __attribute__((weak))

typedef struct { uint64_t lp; void (*fn)(Ctx *, uint64_t); } NroResume;
extern const NroResume resume_table_main[];
extern const int resume_count_main;

static void (*host_catch_call)(Ctx *, void (*)(Ctx *, uint64_t));
void nro_catch_call(Ctx *c, void (*body)(Ctx *, uint64_t)) { host_catch_call(c, body); }

__declspec(dllexport) void game_eh_bind(void (*catch_call)(Ctx *, void (*)(Ctx *, uint64_t)), const NroResume **table, int *count) {
    host_catch_call = catch_call;
    *table = resume_table_main;
    *count = resume_count_main;
}

/* What the runtime's FSR pass (runtime/nvn_vk_fsr.c) tells the game while it runs: the scene image's size (0 = off) and
 * AMD's jitter phase count. A game that supports FSR shifts its projection by them, each frame, in a host override. */
__declspec(dllexport) volatile int game_fsr_w, game_fsr_h, game_fsr_phases;

/* Motion vectors for moving objects (runtime/nvn_vk_fsr.c fsr_mv_last): by the address of an object's constant-buffer
 * slot this frame, the slot it used last frame. A game fills it from a host override of its upload; empty, objects keep
 * the camera's vector. */
typedef struct { volatile uint64_t dst, prev; } GameMvPair;
__declspec(dllexport) GameMvPair game_mv_pairs[1 << 16];

/* ============================================================================
 * Arbitrary FPS support (60 .. 960 FPS) for Bayonetta Origins (PRJ_041.nss)
 *
 * Bayonetta Origins is built on the Platinum Engine's 60 Hz base cadence with
 * an explicit 30 FPS throttle bit (bit 23 of state_flags at 0x7101db5260),
 * driven by a 30/60 FPS mode mailbox at 0x7104b27ed8 (uint32 mode, uint32 prio).
 *
 * - state_flags (0x7101db5260):
 *     bit 23 (0x00800000): 30 fps mode (halves 60 Hz counts, fixed step 2.0)
 *     bit 27 (0x08000000): Pass 1 vs Pass 2 marker in 2-pass fixed-step scenes
 *     bits 28 & 30 (0x50000000): fixed-step 30 fps cutscene/event mode
 * - fps mailbox (0x7104b27ed8): (mode: 0=30fps, 1=60fps; prio: writers use 0/1)
 *     Writing (mode=1, prio=2) in h_frame_clock after the main loop resets it
 *     to (~0ULL) keeps all 5 30fps writers out and lets all 9 readers see 60fps.
 * - present-interval request (0x71050ce170) & current (0x71050ce174):
 *     0 -> interval 1 (60 / target fps), 1 -> interval 2 (30 fps), 2 -> interval 4 (15 fps)
 * - frame clock (0x7101db5750, updated by f_710146f1b4):
 *     +272 (0x110): float step (in 60 Hz frames)
 *     +276 (0x114): float carry
 *     +284 (0x11c): float per (ms per 60 Hz frame, 1000/60)
 *     +288 (0x120): float ms (measured last frame length in ms)
 * - global step override: *(float *)0x7101d5bbd8 (wins if > 0.0f)
 * ============================================================================ */
#define SB_STATE_FLAGS_ADDR   0x7101db5260ULL
#define SB_FPS_MAILBOX_ADDR   0x7104b27ed8ULL
#define SB_PRESENT_REQ_ADDR   0x71050ce170ULL
#define SB_PRESENT_CUR_ADDR   0x71050ce174ULL
#define SB_GLOBAL_STEP_ADDR   0x7101d5bbd8ULL
#define SB_MAIN_PASS_RET      0x7100ff9ee0ULL
#define SB_IMP_SIGNAL_LEVENT  175

static int uncap_on(void) {
    static int v = -1;
    if (v < 0) { const char *e = getenv("RECOMPS_UNCAP"); v = e && atoi(e) != 0; }
    return v;
}
static int stock30_on(void) {
    static int v = -1;
    if (v < 0) { const char *e = getenv("SB_STOCK_30"); v = e && atoi(e) != 0; }
    return v;
}
static int target_fps_cfg(void) {
    static int v = -1;
    if (v < 0) {
        const char *e = getenv("RECOMPS_TARGET_FPS");
        int n = e && e[0] ? atoi(e) : 60;
        v = n < 60 ? 60 : n > 960 ? 960 : n;
    }
    return v;
}
static uint32_t state_flags(void) {
    uint32_t f;
    memcpy(&f, (void *)(uintptr_t)SB_STATE_FLAGS_ADDR, 4);
    return f;
}
static void state_flags_set(uint32_t f) {
    memcpy((void *)(uintptr_t)SB_STATE_FLAGS_ADDR, &f, 4);
}

__declspec(dllexport) volatile int game_cutscene_fps;      /* 0 = not read yet, 30 / 60; pcmenu.c changes it live */
__declspec(dllexport) volatile int game_cutscene_now;      /* 1 while the game runs a cutscene (its fixed-step mode, whatever cutscene_fps is); nvn_vk_draw.c uw2d_begin */
static int g_fps_forced;                                   /* this fixed-step frame forces present interval 1 (mode 0) */
static int g_one_pass;                                     /* this fixed-step frame runs 1 alternating logic pass instead of 2 */
static int g_half;                                         /* last fixed-step frame ran Kind 1 alone -> next runs Kind 2 */

/* ---- Frame-counter census & runtime counter scaling (lifter/fps.rs, lifter/fps_counters.txt) ---- */
static volatile uint64_t g_upd;                 /* frame clock updates so far */
static Ctx *volatile g_clock_ctx;               /* guest thread that runs the frame clock */
typedef struct { uint64_t site, field, last; } FcRec;
typedef struct { uint64_t site, visits, fields, consec, same, later, off, upds, last; double dsum, dmin, dmax; } FcSite;
#define FC_RECS (1u << 21)
#define FC_SITES (1u << 16)
static FcRec *fc_rec; static FcSite *fc_site; static volatile int fc_lock; static int fc_on = -1; static const char *fc_path;
static uint64_t fc_hash(uint64_t a) { a ^= a >> 33; a *= 0xff51afd7ed558ccdull; a ^= a >> 33; return a; }
static void fc_dump(void) {
    FILE *f = fopen(fc_path, "w");
    if (!f) return;
    fprintf(f, "updates %llu\n", (unsigned long long)g_upd);
    for (uint32_t i = 0; i < FC_SITES; i++) {
        FcSite *t = &fc_site[i];
        if (t->site) fprintf(f, "%llx %llu %llu %llu %llu %llu %llu %llu %.6g %.6g %.6g\n",
                             (unsigned long long)t->site, (unsigned long long)t->visits, (unsigned long long)t->fields,
                             (unsigned long long)t->consec, (unsigned long long)t->same, (unsigned long long)t->later,
                             (unsigned long long)t->off, (unsigned long long)t->upds,
                             t->dsum / (double)(t->visits ? t->visits : 1), t->dmin, t->dmax);
    }
    fclose(f);
}
void fps_census(Ctx *c, uint64_t site, uint64_t field, uint64_t v, int code) {
    if (fc_on <= 0) {
        if (fc_on == 0) return;
        fc_path = getenv("SB_FPS_CENSUS");
        if (fc_path && *fc_path) { fc_rec = calloc(FC_RECS, sizeof *fc_rec); fc_site = calloc(FC_SITES, sizeof *fc_site); }
        fc_on = fc_rec && fc_site;
        if (!fc_on) return;
        printf("fps census: counter sites recorded to %s\n", fc_path);
        fflush(stdout);
    }
    uint64_t u = g_upd;
    double d;
    if (code) {
        uint32_t o = 0; memcpy(&o, (void *)(uintptr_t)field, (size_t)code);
        int sh = 64 - 8 * code;
        d = (double)((int64_t)((v - o) << sh) >> sh);
    } else {
        float a, b; uint32_t w = (uint32_t)v; memcpy(&a, (void *)(uintptr_t)field, 4); memcpy(&b, &w, 4);
        d = (double)b - (double)a;
        if (d != d) d = 0.0;
    }
    while (__atomic_exchange_n(&fc_lock, 1, __ATOMIC_ACQUIRE)) {}
    FcSite *t = 0;
    for (uint32_t i = (uint32_t)fc_hash(site) & (FC_SITES - 1), n = 0; n < FC_SITES; i = (i + 1) & (FC_SITES - 1), n++)
        if (fc_site[i].site == site || !fc_site[i].site) { t = &fc_site[i]; break; }
    FcRec *r = 0;
    for (uint32_t i = (uint32_t)fc_hash(site * 31 + field) & (FC_RECS - 1), n = 0; n < 64; i = (i + 1) & (FC_RECS - 1), n++)
        if ((fc_rec[i].site == site && fc_rec[i].field == field) || !fc_rec[i].site) { r = &fc_rec[i]; break; }
    if (t) {
        if (!t->site) { t->site = site; t->last = ~0ull; t->dmin = t->dmax = d; }
        t->visits++;
        t->dsum += d < 0 ? -d : d; if (d < t->dmin) t->dmin = d; if (d > t->dmax) t->dmax = d;
        if (t->last != u) { t->upds++; t->last = u; }
        if (c != g_clock_ctx) t->off++;
        if (r && !r->site) { r->site = site; r->field = field; t->fields++; }
        else if (r) { if (r->last == u) t->same++; else if (r->last + 1 == u) t->consec++; else t->later++; }
        if (r) r->last = u;
    }
    __atomic_store_n(&fc_lock, 0, __ATOMIC_RELEASE);
}

static int fc_sites_on(void) {
    static int v = -1;
    if (v < 0) { const char *e = getenv("SB_FPS_COUNTERS"); v = uncap_on() && !(e && !atoi(e)); }
    return v;
}
static float fc_stab[256];                  /* the step (in 60 Hz frames) of update n at [n & 255] (fps_fs) */
static uint64_t fc_gtab[256];               /* cumulative whole 60 Hz frames due at update n (fps_ci / fps_cf) */
typedef struct { uint64_t key, field, S, U; int64_t now, carry; float f; } FcCnt;
#define FC_CNTS 4096
static FcCnt fc_cnt[FC_CNTS];
static FcCnt *fc_find(uint64_t key, uint64_t field) {
    uint64_t h = fc_hash(key * 0x9E3779B97F4A7C15ull ^ field);
    FcCnt *victim = 0;
    for (int i = 0; i < 8; i++) {
        FcCnt *r = &fc_cnt[(h + (uint64_t)i) % FC_CNTS];
        uint64_t k = __atomic_load_n(&r->key, __ATOMIC_ACQUIRE);
        if (k == key && r->field == field) return r;
        if (!k) {
            if (__atomic_compare_exchange_n(&r->key, &k, key, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                r->field = field; r->U = ~0ull; r->now = r->carry = 0; return r;
            }
            if (k == key && r->field == field) return r;
            continue;
        }
        if (!victim || r->U < victim->U) victim = r;
    }
    victim->key = key; victim->field = field; victim->U = ~0ull; victim->now = victim->carry = 0;
    return victim;
}
static int64_t fc_visit(uint64_t key, uint64_t field, FcCnt **rp) {
    uint64_t n = __atomic_load_n(&g_upd, __ATOMIC_ACQUIRE), g = fc_gtab[n & 255];
    FcCnt *r = fc_find(key, field);
    int64_t de;
    if (r->U == n) de = r->now;
    else {
        if (r->U == n - 1) { de = (int64_t)(g - r->S); if (de < 0) de = 0; if (de > 4) de = 4; de += r->carry; }
        else de = 1;
        r->carry = 0;
        if (de > 8) { r->carry = de - 8; de = 8; }
        r->now = de;
    }
    r->S = g; r->U = n;
    *rp = r;
    return de;
}
static void fc_limit(FcCnt *r, int64_t *de, int64_t keep) {
    if (*de > keep) { r->carry += *de - keep; if (r->carry > 8) r->carry = 8; *de = keep; }
}
uint32_t fps_ci(Ctx *c, uint64_t key, uint64_t field, uint32_t wb, int k, int sign) {
    (void)c;
    if (!fc_sites_on() || !g_upd) return (uint32_t)k;
    FcCnt *r;
    int64_t de = fc_visit(key, field, &r), w = (int32_t)wb;
    if (sign < 0 && w == 0) { r->carry = 0; return (uint32_t)k; }
    if (sign < 0) fc_limit(r, &de, w > k ? 1 + (w - k) / k : 1);
    else fc_limit(r, &de, 1);
    return (uint32_t)(k * de);
}
int fps_cf(Ctx *c, uint64_t key, uint64_t field, float w, int sign) {
    (void)c;
    if (!fc_sites_on() || !g_upd) return 1;
    FcCnt *r;
    int64_t de = fc_visit(key, field, &r);
    fc_limit(r, &de, sign < 0 ? (w >= 2.0f ? 1 + (int64_t)(w - 1.0f) : 1) : 1);
    return (int)de;
}
float fps_fs(Ctx *c, uint64_t key, uint64_t field) {
    (void)c;
    if (!fc_sites_on() || !g_upd) return 1.0f;
    uint64_t n = __atomic_load_n(&g_upd, __ATOMIC_ACQUIRE);
    FcCnt *r = fc_find(key, field);
    float f = r->U == n ? r->f : r->U == n - 1 ? fc_stab[n & 255] : 1.0f;
    r->f = f; r->U = n; r->S = fc_gtab[n & 255];
    return f;
}

/* ---- Host overrides ---- */
B3_FN void f_710146f1b4(Ctx *c);

void h_frame_clock(Ctx *c) {
    static int last_mode = -1;
    static float owed;
    static int was_fixed;

    uint64_t obj = c->x[0];
    g_clock_ctx = c;

    if (!game_cutscene_fps) {
        const char *e = getenv("SB_CUTSCENE_FPS");
        game_cutscene_fps = e && atoi(e) == 60 ? 60 : 30;
    }

    uint32_t flags = state_flags();
    uint32_t cur_present = 0;
    memcpy(&cur_present, (void *)(uintptr_t)SB_PRESENT_CUR_ADDR, 4);

    if (!stock30_on()) {
        /* Switch Bayonetta Origins from its stock 30 fps flag (bit 23) to its native 60 Hz cadence,
         * and hold the 30/60 fps request mailbox at (mode=1 [60fps], prio=2) so none of the five
         * priority-0/1 writers re-enable 30 fps and all nine per-frame readers see 60 fps mode. */
        int had_bit23 = (flags & 0x00800000u) != 0;
        if (had_bit23) {
            flags &= ~0x00800000u;
            state_flags_set(flags);
        }
        uint64_t req60 = 0x0000000200000001ULL;
        memcpy((void *)(uintptr_t)SB_FPS_MAILBOX_ADDR, &req60, 8);
        /* If the caller passed (s0=2.0, w1=0) solely because bit 23 was set before this first tick,
         * convert immediately to measured 60 Hz mode (s0=1.0, w1=1). */
        if (had_bit23 && (uint32_t)c->x[1] == 0 && (flags & 0x50000000u) != 0x50000000u && cur_present != 2) {
            c->v[0].f[0] = 1.0f;
            c->x[1] = 1;
        }
    }

    int fixed = (uint32_t)c->x[1] == 0;
    float s0 = c->v[0].f[0];
    int cutscene_fixed = fixed && s0 == 1.0f && (flags & 0x50000000u) == 0x50000000u;
    int load_fixed = fixed && s0 == 4.0f;

    game_cutscene_now = cutscene_fixed;
    g_fps_forced = !stock30_on() && cutscene_fixed && (game_cutscene_fps == 60 || uncap_on());
    g_one_pass = g_fps_forced;

    int mode = load_fixed ? 2 : cutscene_fixed ? (g_fps_forced ? 3 : 1) : fixed ? 4 : 0;
    if (mode != last_mode) {
        struct timespec ts;
        timespec_get(&ts, TIME_UTC);
        printf("fps clock: mode=%d (%s) flags=0x%08x target=%d fps (uncap=%d cutscene_fps=%d) at %.3f s\n",
               mode,
               mode == 0 ? "gameplay measured" : mode == 1 ? "cutscene fixed 30fps" : mode == 2 ? "loading 15fps" : mode == 3 ? "cutscene fixed unlocked" : "stock 30fps",
               flags, target_fps_cfg(), uncap_on(), (int)game_cutscene_fps,
               (double)ts.tv_sec + ts.tv_nsec / 1e9);
        fflush(stdout);
        last_mode = mode;
    }

    f_710146f1b4(c);

    if (cutscene_fixed) {
        float v, ms;
        memcpy(&v, (void *)(uintptr_t)(obj + 272), 4);
        memcpy(&ms, (void *)(uintptr_t)(obj + 288), 4);
        float even = g_one_pass ? (30.0f / (float)(uncap_on() ? target_fps_cfg() : 60)) : 1.0f;
        float due = (ms > 0.0f && ms == ms) ? ms / (1000.0f / 30.0f) : even;
        if (!was_fixed || (flags & 0x4001u)) { owed = 0.0f; due = even; }
        float k = scene_step(&owed, due, even);
        v *= g_one_pass ? (2.0f * k) : k;
        memcpy((void *)(uintptr_t)(obj + 272), &v, 4);
    } else if (load_fixed && uncap_on()) {
        float ms, per;
        memcpy(&ms, (void *)(uintptr_t)(obj + 288), 4);
        memcpy(&per, (void *)(uintptr_t)(obj + 284), 4);
        if (per > 0.0f && ms > 0.0f && ms == ms) {
            float v = ms / per;
            if (v < 0.01f) v = 0.01f;
            if (v > 4.0f) v = 4.0f;
            memcpy((void *)(uintptr_t)(obj + 272), &v, 4);
        }
    }
    was_fixed = cutscene_fixed;

    /* Above 60 fps: lower the measured step floor from 1.0 to 0.01 (safely below 60/960 = 0.0625 so
     * sub-ms jitter at 960 fps never hits the floor and speeds up), clear carry, keep the 2.0 ceiling
     * and the global step override (0x7101d5bbd8). */
    if (!fixed && uncap_on()) {
        float ov, ms, per;
        memcpy(&ov, (void *)(uintptr_t)SB_GLOBAL_STEP_ADDR, 4);
        memcpy(&ms, (void *)(uintptr_t)(obj + 288), 4);
        memcpy(&per, (void *)(uintptr_t)(obj + 284), 4);
        if (!(ov > 0.0f) && per > 0.0f && ms == ms) {
            float s = ms / per, z = 0.0f;
            s = s < 0.01f ? 0.01f : s > 2.0f ? 2.0f : s;
            memcpy((void *)(uintptr_t)(obj + 272), &s, 4);
            memcpy((void *)(uintptr_t)(obj + 276), &z, 4);
        }
    }

    {   /* Publish this update's step into the 60 Hz frame-due table for fps_ci / fps_cf / fps_fs. */
        static double acc;
        static uint64_t g;
        float st;
        memcpy(&st, (void *)(uintptr_t)(obj + 272), 4);
        acc += (st > 0.0f && st == st) ? (double)st : 0.0;
        int t = (int)(acc + 1e-6);
        if (t > 4) { t = 4; acc = 4.0; }
        acc -= t;
        if (acc < 0.0) acc = 0.0;
        g += (uint64_t)t;
        fc_gtab[(g_upd + 1) & 255] = g;
        fc_stab[(g_upd + 1) & 255] = (st > 0.0f && st == st) ? st : 1.0f;
    }

    if (fc_on > 0) {
        while (__atomic_exchange_n(&fc_lock, 1, __ATOMIC_ACQUIRE)) {}
        g_upd++;
        if (g_upd % 1200 == 0) fc_dump();
        __atomic_store_n(&fc_lock, 0, __ATOMIC_RELEASE);
    } else {
        __atomic_store_n(&g_upd, g_upd + 1, __ATOMIC_RELEASE);
    }
}

void h_main_pass(Ctx *c) {
    if (c->x[30] == SB_MAIN_PASS_RET) {
        if (g_fps_forced) {
            uint32_t req = 0;
            memcpy(&req, (void *)(uintptr_t)SB_PRESENT_REQ_ADDR, 4);
            if (req == 1) {
                uint32_t zero = 0;
                memcpy((void *)(uintptr_t)SB_PRESENT_REQ_ADDR, &zero, 4);
            }
        }
        if (g_one_pass) {
            /* Skip Pass 2 (bit 28 of x20 checked at L_7100ffa0bc) and alternate Kind 1 / Kind 2
             * (bit 27 of state_flags and x20: clearing both prevents L_7100ffa140 from double-running
             * deferred post-pass hooks that Kind 2 runs inline). */
            c->x[20] &= ~(uint64_t)0x10000000ULL;
            if (scene_second(&g_half, g_one_pass)) {
                state_flags_set(state_flags() & ~0x08000000u);
                c->x[20] &= ~(uint64_t)0x08000000ULL;
            }
        } else {
            g_half = 0;
        }
    }
    host_import(c, SB_IMP_SIGNAL_LEVENT);
}

/* ============================================================================
 * Ultrawide (21:9, 32:9, arbitrary wide) and 16:10 aspect ratio support
 * ============================================================================ */
static float sb_aspect(void) {
    static float a = -1.0f;
    if (a < 0.0f) {
        const char *e = getenv("RECOMPS_ASPECT");
        float v = e ? (float)atof(e) : 0.0f;
        if (v < 0.25f || v > 8.0f || fabsf(v - 16.0f / 9.0f) < 0.005f) v = 0.0f;
        a = v;
    }
    return a;
}

/* Compute aspect-adjusted screen dimensions.
 * Wider than 16:9 (ultrawide: 21:9, 32:9, ...): keep base height (900 docked / 720 handheld) and widen width.
 * Narrower than 16:9 (e.g. 16:10): keep base width (1600 docked / 1280 handheld) and expand height (1600x1000 / 1280x800)
 * so the backing render-target pool is always >= 1600x900 (docked) / 1280x720 (handheld) for hardcoded 16:9 views. */
static void sb_dims(int handheld, uint32_t *w, uint32_t *h) {
    uint32_t bw = handheld ? 1280u : 1600u;
    uint32_t bh = handheld ? 720u : 900u;
    float a = sb_aspect();
    if (a > 0.0f) {
        if (a > 16.0f / 9.0f) {
            uint32_t nw = (uint32_t)((double)bh * (double)a + 2.0) & ~3u;
            if (nw < bw) nw = bw;
            if (nw > 8192u) nw = 8192u;
            bw = nw;
        } else {
            uint32_t nh = (uint32_t)((double)bw / (double)a + 2.0) & ~3u;
            if (nh < bh) nh = bh;
            if (nh > 4320u) nh = 4320u;
            bh = nh;
        }
    }
    *w = bw;
    *h = bh;
}

static double sb_aspect_mem_scale(void) {
    float a = sb_aspect();
    if (a <= 0.0f) return 1.0;
    return a > 16.0f / 9.0f ? (double)a * 9.0 / 16.0 : (16.0 / 9.0) / (double)a;
}

/* Pure double tan(x) and atan(x) for x in [0, 1.4] so game.so needs no extra libm imports under -nostdlib. */
static double sb_tan(double x) {
    double x2 = x * x;
    double cf = 19.0;
    for (int k = 17; k >= 1; k -= 2) cf = (double)k - x2 / cf;
    return x / cf;
}
static double sb_atan(double x) {
    int inv = 0;
    if (x > 1.0) { x = 1.0 / x; inv = 1; }
    double u = x / (1.0 + sqrt(1.0 + x * x));
    double u2 = u * u, sum = 0.0, term = u;
    for (int k = 0; k < 12; k++) {
        sum += term / (double)(2 * k + 1);
        term *= -u2;
    }
    double r = 2.0 * sum;
    return inv ? 1.5707963267948966 - r : r;
}

static void sb_wrf32(uint64_t addr, float v) {
    uint32_t bits;
    memcpy(&bits, &v, 4);
    wr32(addr, bits);
}

B3_FN void f_71015555e4(Ctx *c);
void h_gfx_setup(Ctx *c) {
    double sc = sb_aspect_mem_scale();
    if (sc > 1.001 && c->x[0]) {
        uint64_t rt_heap = rd64(c->x[0] + 0x88ULL);
        uint64_t grown = ((uint64_t)((double)rt_heap * sc) + 0x1fffffULL) & ~0x1fffffULL;
        wr64(c->x[0] + 0x88ULL, grown);
        uint32_t dw, dh, hw, hh;
        sb_dims(0, &dw, &dh);
        sb_dims(1, &hw, &hh);
        printf("storybook: aspect %.6f -> docked %ux%u, handheld %ux%u, RT heap 0x%llx -> 0x%llx\n",
               (double)sb_aspect(), dw, dh, hw, hh, (unsigned long long)rt_heap, (unsigned long long)grown);
        fflush(stdout);
    }
    f_71015555e4(c);
}

/* Patched at 0x71015572f8 (replacing: str w8, [sp, #0x60]) inside Hw::cGraphicDevice::initialize.
 * c->x[23]/c->x[27] are the NVN window texture size (docked), [sp+0x58]/[sp+0x60] are the active mode size. */
void h_win_dims(Ctx *c) {
    wr32(c->x[31] + 0x60ULL, (uint32_t)c->x[8]);
    if (sb_aspect() <= 0.0f) return;
    int handheld = ((uint32_t)c->x[8] == 720u);
    uint32_t dw, dh, aw, ah;
    sb_dims(0, &dw, &dh);
    sb_dims(handheld, &aw, &ah);
    c->x[23] = dw;
    c->x[27] = dh;
    wr32(c->x[31] + 0x58ULL, aw);
    wr32(c->x[31] + 0x60ULL, ah);
}

/* Patched at 0x7100ffa9d0 (replacing: csel w25, w9, w8, eq) in the per-frame window crop check.
 * w26 == 0 means docked, w26 != 0 means handheld; w27 = width, w25 = height. */
void h_crop_dims(Ctx *c) {
    int handheld = ((uint32_t)c->x[26] != 0u);
    uint32_t w, h;
    sb_dims(handheld, &w, &h);
    c->x[27] = w;
    c->x[25] = h;
}

/* Patched at 0x710100262c (replacing: str w21, [x9, #0xb0]) in the 2D ortho camera initializer.
 * x9 = [0x71050cf800] holds three 0x40-byte ortho structs (0..1280 x 0..720).
 * Expand all three symmetrically around 1280x720 to match the active screen aspect ratio so
 * virtual 1280x720 UI elements and 16:9 movies render with 1:1 square pixels centered in the frame. */
void h_ui_ortho(Ctx *c) {
    uint64_t base = c->x[9];
    wr32(base + 0xb0ULL, (uint32_t)c->x[21]);
    float a = sb_aspect();
    if (a <= 0.0f || !base) return;
    uint32_t dw = 0, dh = 0;
    sb_dims(0, &dw, &dh);
    double ra = (dw > 0 && dh > 0) ? (double)dw / (double)dh : (double)a;
    float l = 0.0f, r = 1280.0f, t = 0.0f, b = 720.0f;
    if (ra > 16.0 / 9.0 + 1e-4) {
        double vw = 720.0 * ra;
        double px = (vw - 1280.0) * 0.5;
        l = (float)(-px);
        r = (float)(1280.0 + px);
    } else if (ra < 16.0 / 9.0 - 1e-4) {
        double vh = 1280.0 / ra;
        double py = (vh - 720.0) * 0.5;
        t = (float)(-py);
        b = (float)(720.0 + py);
    }
    printf("storybook: ui_ortho [%.2f..%.2f] x [%.2f..%.2f] (dims %ux%u)\n", (double)l, (double)r, (double)t, (double)b, dw, dh);
    fflush(stdout);
    for (int i = 0; i < 3; i++) {
        uint64_t o = base + (uint64_t)i * 0x40ULL;
        sb_wrf32(o + 0x18ULL, l);
        sb_wrf32(o + 0x1cULL, r);
        sb_wrf32(o + 0x20ULL, t);
        sb_wrf32(o + 0x24ULL, b);
        wr32(o + 0x30ULL, 1u);
    }
}

B3_FN void f_7101049220(Ctx *c);
void h_rt_pool_init(Ctx *c) {
    if (sb_aspect() > 0.0f) {
        int handheld = ((uint32_t)c->x[1] == 720u);
        uint32_t w, h;
        sb_dims(handheld, &w, &h);
        c->x[0] = w;
        c->x[1] = h;
    }
    f_7101049220(c);
}

B3_FN void f_7101049350(Ctx *c);
void h_rt_targets_init(Ctx *c) {
    if (sb_aspect() > 0.0f) {
        int handheld = ((uint32_t)c->x[1] == 720u);
        uint32_t w, h;
        sb_dims(handheld, &w, &h);
        c->x[0] = w;
        c->x[1] = h;
    }
    f_7101049350(c);
}

/* Camera projection & frustum update (0x710152840c).
 * x0 points to a pointer to the camera struct:
 *   +0x270 near, +0x274 far, +0x278 aspect, +0x27c vfov (rad), +0x28c proj_dirty.
 * Only touches screen-aspect cameras (initial aspect near 16:9 or target aspect); leaves 1:1 shadow/reflection cameras alone.
 * For >16:9 (ultrawide): Hor+ (keeps vfov, sets aspect = target).
 * For <16:9 (e.g. 16:10): Vert+ (sets aspect = target, temporarily expands vfov so horizontal FOV matches 16:9). */
B3_FN void f_710152840c(Ctx *c);
void h_cam_proj(Ctx *c) {
    float a = sb_aspect();
    uint64_t cam = (a > 0.0f && c->x[0]) ? rd64(c->x[0]) : 0;
    uint32_t saved_fov_bits = 0;
    int restore_fov = 0;
    if (cam) {
        uint32_t abits = rd32(cam + 0x278ULL);
        float cur_a;
        memcpy(&cur_a, &abits, 4);
        int is_screen = (fabsf(cur_a - 16.0f / 9.0f) < 0.08f) || (fabsf(cur_a - a) < 0.08f);
        if (is_screen) {
            if (fabsf(cur_a - a) > 1e-4f) {
                uint32_t nbits;
                memcpy(&nbits, &a, 4);
                wr32(cam + 0x278ULL, nbits);
                wr32(cam + 0x28cULL, 1u);
            }
            if (a < 16.0f / 9.0f) {
                saved_fov_bits = rd32(cam + 0x27cULL);
                float fov;
                memcpy(&fov, &saved_fov_bits, 4);
                if (fov > 0.01f && fov < 2.8f) {
                    double t = sb_tan((double)fov * 0.5) * (16.0 / 9.0) / (double)a;
                    float nfov = (float)(2.0 * sb_atan(t));
                    if (nfov > 2.95f) nfov = 2.95f;
                    uint32_t fbits;
                    memcpy(&fbits, &nfov, 4);
                    wr32(cam + 0x27cULL, fbits);
                    wr32(cam + 0x28cULL, 1u);
                    restore_fov = 1;
                }
            }
        }
    }
    f_710152840c(c);
    if (restore_fov) wr32(cam + 0x27cULL, saved_fov_bits);
}
