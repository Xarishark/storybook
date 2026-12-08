/* Self-test of the PC settings menu without the game: graphics.ini rewritten in place (gfx_option_set, gfx_ini_get) and the
 * panel drawn at two window sizes (pcmenu.c), the pictures written as BMP into the folder given (for a look).
 *   clang -D_GNU_SOURCE -D'__declspec(x)=' -Iruntime/posix -Iruntime -Iruntime/gen tests/pcmenu_selftest.c runtime/gfx_options.c \
 *         runtime/plat_posix.c -lm -o /tmp/pcmenu_selftest && /tmp/pcmenu_selftest /tmp/pcmenu_test */
#include "../runtime/pcmenu.c"
#include <assert.h>
#include <sys/stat.h>

volatile LONG g_guest_frozen, g_display_close;
volatile int game_cutscene_fps;
static int g_vsync_applied, g_win_applied;
void nnhid_menu_read(uint64_t *b, int *lx, int *ly) { *b = 0; *lx = *ly = 0; }
int nnhid_menu_key(int vk) { (void)vk; return 0; }
int nvn_front_post_pcmenu(void) { return 1; }
static int g_hdr_on;
int nvn_vk_hdr_on(void) { return g_hdr_on; }
void display_vsync_apply(void) { g_vsync_applied++; }
int display_window_apply(void) { g_win_applied++; return 1; }
static int g_quits;
void display_quit(void) { g_quits++; }
void display_mouse_want(int on) { (void)on; }
int nnpad_mouse_cfg(float *s, int *i) { (void)s; (void)i; return 0; }
static const char *g_prompts = "playstation";
const char *nnpad_prompts_setting(void) { return g_prompts; }
int nnpad_prompts_set(const char *val) { g_prompts = val; return 1; }
static const char *g_layout = "auto";
const char *nnpad_layout_setting(void) { return g_layout; }
int nnpad_layout_set(const char *val) { g_layout = val; return 1; }
static const char *g_deadzone = "0.10";
const char *nnpad_deadzone_setting(void) { return g_deadzone; }
int nnpad_deadzone_set(const char *val) { g_deadzone = val; return 1; }
int nnpad_button_prompts(void) { return 3; }
int nnpad_prompts_by_letter(void) { return 1; }
static uint32_t g_pad;
static int g_scan_vk;
static int row_of(const char *key) { for (int i = 0; i < NROW; i++) if (!strcmp(k_rows[i].key, key)) return i; return -1; }
uint32_t nnhid_menu_pad(void) { return g_pad; }
int nnhid_menu_scan_vk(void) { return g_scan_vk; }
static int g_mxy[2] = {-1, -1}, g_lmb;                /* the pointer and the left button, for the scrollbar check */
int display_mouse_pixels(int *x, int *y) { *x = g_mxy[0]; *y = g_mxy[1]; return 0; }
SHORT GetAsyncKeyState(int vk) { return vk == VK_LBUTTON && g_lmb ? (SHORT)0x8000 : 0; }

/* In-memory stubs for nnpad remapping APIs so pcmenu_selftest runs standalone without SDL */
static int g_kb_stub[KB_N] = {
    VK_SPACE | (VK_RETURN << 8), VK_BACK | ('V' << 8), 'R' | (VK_XBUTTON1 << 8), 'F' | (VK_XBUTTON2 << 8),
    'C', VK_MBUTTON | ('H' << 8), 'Q', VK_RBUTTON | ('U' << 8), VK_LSHIFT | ('E' << 8), VK_LBUTTON | ('O' << 8),
    VK_ESCAPE, VK_TAB, VK_LEFT | ('1' << 8), VK_UP | ('2' << 8), VK_RIGHT | ('3' << 8), VK_DOWN | ('4' << 8),
    'A', 'W', 'D', 'S', 'J', 'I', 'L', 'K', VK_LCONTROL
};
static uint16_t g_pad_stub[16] = {1,2,4,8,16,32,64,128,256,512,1024,2048,4096,8192,16384,32768};
static const char *g_mcam = "off", *g_minv = "off", *g_msens = "1.0";
int nnpad_kb_vk(int idx) { return idx >= 0 && idx < KB_N ? g_kb_stub[idx] : 0; }
int nnpad_kb_bind_key(int idx, int vk, int clear_conflicts) {
    if (idx < 0 || idx >= KB_N) return 0;
    if (vk && clear_conflicts) for (int j = 0; j < KB_N; j++) if (j != idx) {
        int k1 = g_kb_stub[j] & 0xff, k2 = (g_kb_stub[j] >> 8) & 0xff;
        if (k1 == vk) k1 = 0;
        if (k2 == vk) k2 = 0;
        if (!k1 && k2) { k1 = k2; k2 = 0; }
        g_kb_stub[j] = k1 | (k2 << 8);
    }
    g_kb_stub[idx] = vk & 0xff;
    return 1;
}
int nnpad_kb_bind_col(int idx, int col, int vk) {      /* as nnpad_sdl.c's */
    if (idx < 0 || idx >= KB_N || (col != 0 && col != 1)) return 0;
    int cur = g_kb_stub[idx], p = cur & 0xff, s = (cur >> 8) & 0xff, next;
    if (!vk) next = col ? p : s;
    else if ((col ? s : p) == vk) next = cur;
    else if ((col ? p : s) == vk) next = col ? (s ? s | vk << 8 : vk) : vk | p << 8;
    else {
        for (int j = 0; j < KB_N; j++) if (j != idx) {
            int k1 = g_kb_stub[j] & 0xff, k2 = (g_kb_stub[j] >> 8) & 0xff;
            if (k1 == vk) k1 = 0;
            if (k2 == vk) k2 = 0;
            if (!k1 && k2) { k1 = k2; k2 = 0; }
            g_kb_stub[j] = k1 | (k2 << 8);
        }
        next = col ? (p ? p | vk << 8 : vk) : vk | s << 8;
    }
    if (!(next & 0xff) && next >> 8) next >>= 8;
    g_kb_stub[idx] = next;
    return 1;
}
static int g_wheel;
int display_mouse_wheel_take(void) { int w = g_wheel; g_wheel = 0; return w; }
int nnpad_kb_reset(void) { g_kb_stub[6] = 'Q'; g_kb_stub[8] = VK_LSHIFT | ('E' << 8); g_mcam = "off"; g_minv = "off"; g_msens = "1.0"; return 1; }
const char *nnpad_kb_key_name(int idx) { static char b[16]; snprintf(b, sizeof b, "KB%d", idx); return b; }
const char *nnpad_pro_name(int btn) { static const char *const n[16] = {"A","B","X","Y","STICK_L","STICK_R","L","R","ZL","ZR","PLUS","MINUS","LEFT","UP","RIGHT","DOWN"}; return btn >= 0 && btn < 16 ? n[btn] : ""; }
void nnpad_vk_label(int vk, char *out, size_t n) {
    if (!vk) snprintf(out, n, "Unbound");
    else if (vk == VK_LBUTTON) snprintf(out, n, "LMB");
    else if (vk == VK_RBUTTON) snprintf(out, n, "RMB");
    else if (vk == VK_SPACE) snprintf(out, n, "Space");
    else if (vk == VK_LSHIFT) snprintf(out, n, "L-Shift");
    else if (vk == VK_LCONTROL) snprintf(out, n, "L-Ctrl");
    else if (vk >= 'A' && vk <= 'Z') snprintf(out, n, "%c", vk);
    else snprintf(out, n, "0x%02X", vk);
}
void nnpad_kb_format(int p, char *out, size_t n, int for_ini) {
    (void)for_ini;
    int k1 = p & 0xff, k2 = (p >> 8) & 0xff;
    if (!k1 && k2) { k1 = k2; k2 = 0; }
    if (!k1) { snprintf(out, n, "Unbound"); return; }
    char a[16], b[16]; nnpad_vk_label(k1, a, sizeof a);
    if (k2) { nnpad_vk_label(k2, b, sizeof b); snprintf(out, n, "%s / %s", a, b); } else snprintf(out, n, "%s", a);
}
const char *nnpad_mouse_cam_setting(void) { return g_mcam; }
int nnpad_mouse_cam_set(const char *v) { g_mcam = v; return 1; }
const char *nnpad_mouse_inv_setting(void) { return g_minv; }
int nnpad_mouse_inv_set(const char *v) { g_minv = v; return 1; }
void nnpad_mouse_sens_setting(char *o, size_t n) { snprintf(o, n, "%s", g_msens); }
int nnpad_mouse_sens_set(const char *v) { g_msens = v; return 1; }
uint16_t nnpad_pad_bind_mask(int b) { return b >= 0 && b < 16 ? g_pad_stub[b] : 0; }
int nnpad_pad_prompt_button(int b) { uint16_t m = nnpad_pad_bind_mask(b); for (int i = 0; i < 16; i++) if (m & (1u << i)) return i; return -1; }
int nnpad_pad_bind(int b, int phys, int swap) {
    if (b < 0 || b >= 16 || phys < -1 || phys >= 16) return 0;
    uint16_t old = g_pad_stub[b], nm = phys < 0 ? 0 : (uint16_t)(1u << phys);
    if (phys >= 0 && swap) for (int j = 0; j < 16; j++) if (j != b && g_pad_stub[j] == nm) g_pad_stub[j] = old;
    g_pad_stub[b] = nm;
    return 1;
}
int nnpad_pad_reset(void) { for (int i = 0; i < 16; i++) g_pad_stub[i] = (uint16_t)(1u << i); return 1; }

static char *slurp(const char *path) { FILE *f = fopen(path, "rb"); static char b[16384]; size_t n = fread(b, 1, sizeof b - 1, f); fclose(f); b[n] = 0; return strdup(b); }
static void spit(const char *path, const char *s) { FILE *f = fopen(path, "wb"); fputs(s, f); fclose(f); }
static void save_bmp(const char *path, const uint8_t *px, int w, int h) {
    FILE *f = fopen(path, "wb");
    uint8_t head[54] = {'B', 'M'};
    uint32_t row = ((uint32_t)w * 3 + 3) & ~3u, size = 54 + row * (uint32_t)h, v;
    memcpy(head + 2, &size, 4); v = 54; memcpy(head + 10, &v, 4); v = 40; memcpy(head + 14, &v, 4); memcpy(head + 18, &w, 4); memcpy(head + 22, &h, 4); head[26] = 1; head[28] = 24;
    fwrite(head, 1, 54, f);
    uint8_t *r = calloc(1, row);
    for (int y = h - 1; y >= 0; y--) { for (int x = 0; x < w; x++) memcpy(r + x * 3, px + ((size_t)y * w + x) * 4, 3); fwrite(r, 1, row, f); }
    free(r); fclose(f);
}
static void panel(const char *dir, const char *name, int W, int H) {
    int r[4]; unsigned gen;
    assert(pcmenu_panel_size(W, H, r, &gen));
    assert(r[0] >= 0 && r[1] >= 0 && r[0] + r[2] <= W && r[1] + r[3] <= H && r[2] > 100 && r[3] > 100);
    uint8_t *px = malloc((size_t)r[2] * r[3] * 4);
    pcmenu_panel_read(px, r[2], r[3]);
    char path[300]; snprintf(path, sizeof path, "%s/%s.bmp", dir, name);
    save_bmp(path, px, r[2], r[3]);
    printf("panel %dx%d in a %dx%d window: %s\n", r[2], r[3], W, H, path);
    free(px);
}

int main(int argc, char **argv) {
    const char *dir = argc > 1 ? argv[1] : "/tmp";
    char ini[300], buf[64];
    snprintf(ini, sizeof ini, "%s/graphics_test.ini", dir);
    mkdir(dir, 0755);
    /* a file of CRLF lines with comments, an unknown key, a key twice, no newline at the end */
    spit(ini, "; comment = not a key\r\nwindow = windowed\r\nvsync   =   auto   \r\nmystery = 7\r\naspect_ratio = 21:9\r\nhud_area = 16:9\r\n[section]\r\nvsync = clock\r\nresolution_scale = 1.0");
    setenv("SB_GRAPHICS_CONFIG", ini, 1);
    /* a value not in a row's list (v0.5.2's 1.4, a hand-edited 16:10): the nearest one that way; none: left / right stay */
    int rs = row_of("resolution_scale"), ws = row_of("size");
    snprintf(g_raw[rs], sizeof g_raw[rs], "1.4");
    assert(!strcmp(k_rows[rs].val[nearest(rs, 1, 0)], "1.6") && !strcmp(k_rows[rs].val[nearest(rs, -1, 0)], "1.2"));
    snprintf(g_raw[rs], sizeof g_raw[rs], "9");
    assert(nearest(rs, 1, 0) == -1 && nearest(rs, 1, 1) == 0 && !strcmp(k_rows[rs].val[nearest(rs, -1, 0)], "3.0"));
    snprintf(g_raw[ws], sizeof g_raw[ws], "1280x800");
    assert(!strcmp(k_rows[ws].val[nearest(ws, -1, 0)], "1280x720") && !strcmp(k_rows[ws].val[nearest(ws, 1, 0)], "1600x900"));
    int vs = row_of("vsync");                              /* a number in a row of words: the ends, as before */
    snprintf(g_raw[vs], sizeof g_raw[vs], "1");
    assert(nearest(vs, 1, 0) == 0 && nearest(vs, -1, 0) == row_count(vs) - 1);
    g_raw[rs][0] = g_raw[ws][0] = g_raw[vs][0] = 0;
    assert(gfx_options()->present == 0);                   /* the last vsync line wins: clock */
    assert(gfx_ini_get("vsync", buf, sizeof buf) && !strcmp(buf, "clock"));
    assert(fabsf(gfx_options()->aspect_ratio - 21.0f / 9.0f) < 1e-5f && fabs(atof(getenv("RECOMPS_ASPECT")) - 21.0 / 9.0) < 1e-5);      /* <w>:<h>, handed on */
    assert(gfx_options()->hud_centre == 1 && !strcmp(getenv("RECOMPS_HUD_CENTRE"), "1"));
    {   /* windowed size: picture shape at the file's height, scaled down to fit the screen */
        int w, h;
        gfx_window_size(0, 0, &w, &h); assert(w == gfx_options()->height * 21 / 9 && h == gfx_options()->height);
        gfx_window_size(h, h, &w, &h); assert(w == gfx_options()->height && h == (gfx_options()->height * 9 + 10) / 21);
        setenv("RECOMPS_ASPECT", "1.6", 1);
        gfx_window_size(0, 0, &w, &h); assert(w == (int)(gfx_options()->height * 1.6 + 0.5) && h == gfx_options()->height);
        setenv("RECOMPS_ASPECT", "2.333333", 1);
    }
    assert(gfx_option_set("hud_area", "screen") && gfx_options()->hud_centre == 0 && !strcmp(getenv("RECOMPS_HUD_CENTRE"), "0"));
    assert(gfx_option_set("hud_area", "16:9") && gfx_options()->hud_centre == 1 && !strcmp(getenv("RECOMPS_HUD_CENTRE"), "1"));
    assert(!gfx_ini_get("aspect", buf, sizeof buf));
    assert(gfx_option_set("vsync", "off") && gfx_options()->present == 2);
    char *s = slurp(ini);
    assert(!strcmp(s, "; comment = not a key\r\nwindow = windowed\r\nvsync   =   off   \r\nmystery = 7\r\naspect_ratio = 21:9\r\nhud_area = 16:9\r\n[section]\r\nvsync = off\r\nresolution_scale = 1.0"));
    free(s);
    assert(gfx_option_set("aspect", "stretch") && gfx_options()->aspect_stretch == 1);
    s = slurp(ini);
    assert(strstr(s, "resolution_scale = 1.0\r\naspect = stretch\r\n") && strstr(s, "mystery = 7\r\n"));
    free(s);
    assert(gfx_option_set("resolution_scale", "2.4") && gfx_options()->scale == 2.4f);
    assert(gfx_option_set("hdr", "on") && gfx_options()->hdr == 2);
    assert(gfx_option_set("hdr_format", "scrgb") && gfx_options()->hdr_scrgb == 1);
    assert(gfx_option_set("hdr_paper_white", "250") && gfx_options()->hdr_paper_white == 250.0f);
    assert(gfx_option_set("hdr_peak", "1500") && gfx_options()->hdr_peak == 1500.0f);
    assert(gfx_option_set("hdr_gamma", "srgb") && gfx_options()->hdr_srgb == 1);
    assert(gfx_option_set("hdr_format", "hdr10") && gfx_options()->hdr_scrgb == 0);
    assert(gfx_option_set("hdr_gamma", "2.2") && gfx_options()->hdr_srgb == 0);
    spit(ini, "window = windowed\nwidth = 1280\nheight = 720\nvsync = auto\nresolution_scale = 1.6\nanisotropic_filtering = 8\n");      /* LF file */
    assert(gfx_option_set("width", "1920") && gfx_option_set("height", "1080") && gfx_options()->width == 1920 && gfx_options()->height == 1080);
    s = slurp(ini);
    assert(!strcmp(s, "window = windowed\nwidth = 1920\nheight = 1080\nvsync = auto\nresolution_scale = 1.6\nanisotropic_filtering = 8\n"));
    free(s);
    /* opening from the pad: Start + Select together, not one of them and not the sticks */
    assert(pcmenu_gate(0, 0x30) == 0 && pcmenu_gate(0, 0) == 0 && pcmenu_gate(0, 1u << 10) == 0 && pcmenu_gate(0, 1u << 11) == 0 && !g_open);
    assert(pcmenu_gate(0, 0) == 0 && pcmenu_gate(0, 0xc00) == 1 && g_open);
    InterlockedExchange(&g_open, 0); Sleep(200);
    /* the menu's rows from that file; changes through the menu */
    menu_open("test");                              /* (its thread runs on with the stubs' idle input) */
    int vsr = row_of("vsync");
    int hdrr = row_of("hdr"), hfmt = row_of("hdr_format"), hpw = row_of("hdr_paper_white"), hpk = row_of("hdr_peak"), hgam = row_of("hdr_gamma");
    assert(hdrr >= 0 && hfmt >= 0 && hpw >= 0 && hpk >= 0 && hgam >= 0);
    sec_go(1);
    assert(row_on(hdrr) && !row_on(hfmt) && !row_on(hpw) && !row_on(hpk) && !row_on(hgam));
    g_hdr_on = 1;
    assert(row_on(hdrr) && row_on(hfmt) && row_on(hpw) && row_on(hpk) && row_on(hgam));
    g_sel = hfmt; g_ver++;
    panel(dir, "pcmenu_hdr_1280x720", 1280, 720);
    g_hdr_on = 0;
    assert(!strcmp(k_rows[rs].val[g_cur[rs]], "1.6"));
    assert(!strcmp(val_name(rs), "1440p"));
    { GfxOptions *go = (GfxOptions *)gfx_options(); go->handheld = 1; assert(!strcmp(val_name(rs), "1152p")); go->handheld = 0; }      /* 1.6 of handheld's 720 */
    assert(gfx_options()->aniso == 16 && gfx_options()->texture_lod_bias == -1.0f);      /* fixed: the file's anisotropic_filtering = 8 is not used */
    change(vsr, 1, 0); assert(gfx_options()->present == 4 && g_vsync_applied == 1 && (g_work & 2));      /* auto -> display */
    pcmenu_take_work(); change(rs, 1, 0); assert(row_restart(rs) && !(g_work & 4));      /* 1.6 -> 2.0: applies when the panel closes */
    change(rs, 1, 0); change(rs, 1, 0); change(rs, 1, 0); assert(g_cur[rs] == 10);      /* 3.0, the last: right stops there */
    change(rs, 1, 1); assert(g_cur[rs] == 0);              /* A goes round */
    int up = row_of("upscaler");                           /* off, FSR 3.1 (1 .. 5), DLSS (6 .. 10), FSR 4 (11 .. 15), XeSS (16 .. 20), in Graphics */
    assert(up >= 0 && row_sec(up) == 1 && row_count(up) == 21 && !gfx_options()->upscaler);
    for (int k = 0; k < 15; k++) change(up, 1, 0);
    assert(gfx_options()->upscaler == 15 && !strcmp(val_name(up), "FSR 4 Ultra Performance") && row_restart(up));      /* applies when the panel closes */
    assert(gfx_ini_get("upscaler", buf, sizeof buf) && !strcmp(buf, "fsr4_ultra_performance"));
    for (int k = 0; k < 5; k++) change(up, 1, 0);
    assert(gfx_options()->upscaler == 20 && !strcmp(val_name(up), "XeSS Ultra Performance"));
    assert(gfx_ini_get("upscaler", buf, sizeof buf) && !strcmp(buf, "xess_ultra_performance"));
    change(up, 1, 0); assert(g_cur[up] == 20);             /* the last: right stops there */
    change(up, 1, 1); assert(!gfx_options()->upscaler);    /* A goes round to off */
    g_sel = rs; g_ver++;
    panel(dir, "pcmenu_1280x720", 1280, 720);
    panel(dir, "pcmenu_3840x2160", 3840, 2160);
    sec_go(0); g_sel = vsr; g_ver++;
    panel(dir, "pcmenu_1920x1080", 1920, 1080);
    {   /* Performance overlay: a live row in Display */
        int po = row_of("frame_time_overlay");
        assert(po >= 0 && row_sec(po) == 0 && k_rows[po].apply == A_LIVE && g_cur[po] == 0);
        change(po, 1, 0); assert(gfx_options()->overlay == 1 && !row_restart(po));
        assert(gfx_ini_get("frame_time_overlay", buf, sizeof buf) && !strcmp(buf, "on"));
        change(po, -1, 0); assert(gfx_options()->overlay == 0);
    }
    {   /* audio_output (next start) and volume (live, 0 .. 200 %) in Display */
        int ao = row_of("audio_output"), vo = row_of("volume");
        assert(!gfx_options()->surround && gfx_options()->volume == 1.0f);
        assert(ao >= 0 && row_sec(ao) == 0 && row_count(ao) == 2 && k_rows[ao].apply == A_RESTART);
        assert(vo >= 0 && row_sec(vo) == 0 && row_count(vo) == 9 && k_rows[vo].apply == A_LIVE && g_cur[vo] == 4);
        change(vo, 1, 0); assert(gfx_options()->volume == 1.25f && !row_restart(vo));
        assert(gfx_option_set("volume", "999") && gfx_options()->volume == 2.0f && gfx_option_set("volume", "-5") && gfx_options()->volume == 0.0f);
        change(vo, -1, 0); assert(gfx_options()->volume == 1.0f);
    }
    /* Quit to desktop (issues 212, 277): the first press asks, a move away forgets it, the second press quits; left / right do nothing */
    int quit = row_of("quit");
    assert(quit >= 0 && row_on(quit) && !strcmp(val_name(quit), "Quit"));
    change(quit, 1, 0); change(quit, -1, 0); assert(!g_quits && !g_quit_ask && !row_restart(quit));
    assert(activate(quit, 1) && !g_quits && !strcmp(val_name(quit), "Press again to quit"));
    AcquireSRWLockExclusive(&g_lock); page_go(); ReleaseSRWLockExclusive(&g_lock);
    assert(!g_quit_ask && activate(quit, 1) && !g_quits && activate(quit, 1) && g_quits == 1);
    g_sel = quit; g_ver++;
    panel(dir, "quit_1280x720", 1280, 720);
    AcquireSRWLockExclusive(&g_lock); page_go(); g_ver++; ReleaseSRWLockExclusive(&g_lock);
    /* Keyboard & Mouse and Controller Buttons remapping pages */
    {
        int kb_page = row_of("kb_controls"), pad_page = row_of("pad_controls");
        sec_go(2);
        {   /* the dead zone row in Controls: its names and help in the fonts, applied at once, a hand-written value between two */
            int dz = row_of("deadzone");
            assert(dz >= 0 && row_sec(dz) == 2 && row_on(dz) && row_count(dz) == 11 && k_rows[dz].apply == A_DEADZONE);
            for (int k = 0; k < row_count(dz); k++) for (const char *c = k_rows[dz].name[k]; *c; c++) assert(*c == ' ' || stbtt_FindGlyphIndex(&g_f_uib, *c));
            for (const char *c = k_rows[dz].help; *c; c++) assert(*c == ' ' || stbtt_FindGlyphIndex(&g_f_ui, *c));
            assert(g_cur[dz] == 2 && !row_restart(dz));
            change(dz, 1, 0); change(dz, 1, 0);                    /* 0.10 -> 0.15 -> 0.20 */
            assert(!strcmp(k_rows[dz].val[g_cur[dz]], "0.20") && !strcmp(g_deadzone, "0.20") && !row_restart(dz));
            snprintf(g_raw[dz], sizeof g_raw[dz], "0.12");
            assert(!strcmp(k_rows[dz].val[nearest(dz, -1, 0)], "0.10") && !strcmp(k_rows[dz].val[nearest(dz, 1, 0)], "0.15"));
            g_raw[dz][0] = 0;
            g_sel = dz; ensure_visible(); g_ver++;
            panel(dir, "pcmenu_controls_1280x720", 1280, 720);
        }
        assert(kb_page >= 0 && pad_page >= 0 && row_on(kb_page) && row_on(pad_page));
        assert(activate(kb_page, 1) && g_page == 1);
        int kb_l = row_of("kb_l"), kb_zl = row_of("kb_zl"), kb_rst = row_of("kb_reset"), mcam = row_of("mouse_camera");
        assert(kb_l >= 0 && kb_zl >= 0 && kb_rst >= 0 && mcam >= 0);
        change(mcam, 1, 0); assert(!strcmp(g_mcam, "on"));
        /* capture mode on L, unbind, reset */
        assert(activate(kb_l, 1) && g_cap == kb_l && !strcmp(val_name(kb_l), "Press a key..."));
        g_sel = kb_l; ensure_visible(); g_ver++;
        panel(dir, "pcmenu_kb_1280x720", 1280, 720);
        g_cap = -1;
        assert(nnpad_kb_bind_key(k_rows[kb_l].slot, 'E', 1) && !strcmp(val_name(kb_l), "E") && !strcmp(val_name(kb_zl), "L-Shift"));
        assert(unbind_row(kb_l) && !strcmp(val_name(kb_l), "Unbound"));
        {   /* two boxes a key row: the second box chosen, emptied, filled; the first emptied moves the second up */
            g_kb_col = 1;
            assert(activate(kb_zl, 1) && g_cap == kb_zl && g_cap_col == 1);
            g_cap = -1;
            assert(unbind_row(kb_zl) && nnpad_kb_vk(k_rows[kb_zl].slot) == VK_LSHIFT);
            assert(nnpad_kb_bind_col(k_rows[kb_zl].slot, 1, 'G') && !strcmp(val_name(kb_zl), "L-Shift / G"));
            g_sel = kb_zl; ensure_visible(); g_ver++;
            panel(dir, "pcmenu_kb_col2_1280x720", 1280, 720);
            g_kb_col = 0;
            assert(unbind_row(kb_zl) && nnpad_kb_vk(k_rows[kb_zl].slot) == 'G');
        }
        {   /* the wheel: a row a notch (down = negative), stopping at the last row */
            int list[NROW], total;
            AcquireSRWLockExclusive(&g_lock); total = page_list(list); g_sel = list[0]; g_scroll = 0; g_ver++; ReleaseSRWLockExclusive(&g_lock);
            g_wheel = -3; Sleep(200);
            assert(g_sel == list[3] && g_wheel == 0);
            g_wheel = -100; Sleep(200);
            assert(g_sel == list[total - 1] && g_scroll > 0);
            g_wheel = 100; Sleep(200);
            assert(g_sel == list[0] && g_scroll == 0);
        }
        {   /* the scrollbar: a zone right of the rows; a press at its foot, then a drag to its head, choose those rows */
            int list[NROW], total = page_list(list);
            g_ver++; panel(dir, "pcmenu_kb_sb_1280x720", 1280, 720);
            assert(g_sb_r[2] > 0 && g_sb_r[3] > 0 && g_sb_r[0] + g_sb_r[2] <= 1280);
            for (int i = 0; i < NROW; i++) if (g_row_y[i] >= 0) assert(g_val_x1[i] < g_sb_r[0] && g_row_x1[i] < g_sb_r[0]);
            assert(g_close_r[1] >= g_sb_r[1] + g_sb_r[3]);
            g_mxy[0] = g_sb_r[0] + g_sb_r[2] / 2; g_mxy[1] = g_sb_r[1] + g_sb_r[3] - 1; g_lmb = 1; Sleep(200);
            assert(g_sel == list[total - 1] && g_scroll > 0);
            g_mxy[1] = g_sb_r[1]; Sleep(200);
            assert(g_sel == list[0] && g_scroll == 0);
            g_lmb = 0; g_mxy[0] = g_mxy[1] = -1; Sleep(100);
        }
        assert(activate(kb_rst, 1) && g_reset_ask == 1 && !strcmp(val_name(kb_rst), "Press again to reset"));
        assert(activate(kb_rst, 1) && !g_reset_ask && !strcmp(val_name(kb_l), "Q") && !strcmp(g_mcam, "off"));
        /* scroll down to bottom of Page 1 */
        g_sel = kb_rst; ensure_visible(); assert(g_scroll > 0);
        /* switch to Page 2: Controller Buttons */
        page_switch(0, g_page0_sel); assert(g_page == 0);
        assert(activate(pad_page, 1) && g_page == 2);
        int pad_l = row_of("pad_l"), pad_zl = row_of("pad_zl"), pad_rst = row_of("pad_reset");
        assert(pad_l >= 0 && pad_zl >= 0 && pad_rst >= 0);
        /* swap L and ZL via set_value (k = phys + 1) */
        set_value(pad_l, 8 + 1);
        assert(nnpad_pad_bind_mask(6) == (1u << 8) && nnpad_pad_bind_mask(8) == (1u << 6));
        assert(unbind_row(pad_l) && !strcmp(val_name(pad_l), "Unbound"));
        g_sel = pad_l; ensure_visible(); g_ver++;
        panel(dir, "pcmenu_pad_1280x720", 1280, 720);
        assert(activate(pad_rst, 1) && activate(pad_rst, 1) && nnpad_pad_bind_mask(6) == (1u << 6) && nnpad_pad_bind_mask(8) == (1u << 8));
        AcquireSRWLockExclusive(&g_lock); page_go(); g_ver++; ReleaseSRWLockExclusive(&g_lock);
    }
    /* closing: every player reads an idle pad until that player has let go (player 2 = a keyboard holding Esc = Plus) */
    InterlockedExchange(&g_open, 0); Sleep(200);           /* the menu's thread ends: what it does at a close */
    assert(g_release == 0xff && !g_guest_frozen && (g_work & 4) && !row_restart(rs));
    pcmenu_take_work();
    assert(pcmenu_gate(1, 1u << 10) == 1);                 /* player 2 still holds Plus: not given */
    assert(pcmenu_gate(0, 0) == 0);                        /* player 1 let go: its input is back at once */
    assert(pcmenu_gate(1, 1u << 10) == 1);                 /* player 1's release does not free player 2 */
    assert(pcmenu_gate(1, 0) == 0 && pcmenu_gate(1, 1u << 10) == 0);      /* let go, then a new press reaches the game */
    assert(pcmenu_gate(0, 1u << 0) == 0);
    /* the performance overlay (kind 2, Witch-Time issue 339): opaque pixels at the top right, drawn again for new text and a new size */
    {
        int r[4], r2[4];
        unsigned g1 = 0, g2 = 0, g3 = 0;
        assert(pcmenu_kind() == 0 && !pcmenu_panel_size(1280, 720, r, &g1));
        assert(gfx_option_set("frame_time_overlay", "on") && gfx_options()->overlay == 1);
        assert(pcmenu_kind() == 0);                        /* until display.c reports the first second */
        pcmenu_perf(60, 16.67);
        assert(pcmenu_kind() == 2 && pcmenu_panel_size(1280, 720, r, &g1) == 2);
        assert(r[0] > 0 && r[1] > 0 && r[2] > 0 && r[3] > 0 && r[0] + r[2] <= 1280 && r[1] + r[3] <= 720);
        uint8_t *px = malloc((size_t)r[2] * r[3] * 4);
        pcmenu_panel_read(px, r[2], r[3]);
        int ink = 0;
        for (int i = 0; i < r[2] * r[3]; i++) { assert(px[i * 4 + 3] == 255); if (px[i * 4 + 2] < 160) ink++; }
        assert(ink > 20);                                  /* the digits were drawn */
        assert(px[((size_t)2 * r[2] + 1) * 4 + 0] == C_PAPER.b && px[((size_t)2 * r[2] + 1) * 4 + 1] == C_PAPER.g && px[((size_t)2 * r[2] + 1) * 4 + 2] == C_PAPER.r);
        memset(g_px, 0xAA, (size_t)g_pw * g_ph * 4);       /* a reused buffer: nothing of it shows through */
        pcmenu_perf(59, 16.95);
        assert(pcmenu_panel_size(1280, 720, r2, &g2) == 2 && g2 != g1);
        pcmenu_panel_read(px, r2[2], r2[3]);
        assert(px[((size_t)2 * r2[2] + 1) * 4 + 0] == C_PAPER.b && px[((size_t)2 * r2[2] + 1) * 4 + 3] == 255);
        { char pp[300]; snprintf(pp, sizeof pp, "%s/pcmenu_perf_1280x720.bmp", dir); save_bmp(pp, px, r2[2], r2[3]); }
        assert(pcmenu_panel_size(1920, 1080, r2, &g3) == 2 && g3 != g2 && r2[0] > r[0] && r2[0] + r2[2] <= 1920);
        free(px);
        assert(gfx_option_set("frame_time_overlay", "off") && gfx_options()->overlay == 0);
        assert(pcmenu_kind() == 0 && !pcmenu_panel_size(1920, 1080, r2, &g3));
    }
    /* a new version over a player's file: its comments and keys, the player's values and keys, the old file kept */
    char old[320], bak[330];
    snprintf(old, sizeof old, "%s/graphics_old.ini", dir); snprintf(bak, sizeof bak, "%s.bak", old);
    const char *player = "; my note\r\n;   The small \"PC SETTINGS  F1 L3 + R3\" note\r\nvsync = off\r\nVSYNC = on\r\nmystery = 7\r\nwindow=borderless\r\nanisotropic_filtering = 8";
    remove(old);
    assert(gfx_ini_refresh(old) == 0);                     /* no file: nothing to do */
    spit(old, player);
    assert(gfx_ini_refresh(old) == 1);
    s = slurp(old);
    assert(!strstr(s, "L3 + R3") && !strstr(s, "my note"));
    assert(strstr(s, "\r\nvsync = on\r\n") && strstr(s, "\r\nwindow = borderless\r\n") && strstr(s, "\r\nanisotropic_filtering = 8\r\n"));      /* the last line with a key won */
    assert(strstr(s, "\r\nhdr = auto\r\n") && strstr(s, "\r\n\r\nmystery = 7\r\n") && !strcmp(slurp(bak), player));
    assert(gfx_ini_refresh(old) == 0 && !strcmp(slurp(old), s));      /* once */
    spit(old, "; my note\r\n"); { FILE *f = fopen(old, "ab"); fputs(s, f); fclose(f); }
    assert(gfx_ini_refresh(old) == 0 && strstr(slurp(old), "my note"));      /* the player's comment stays while the defaults stand */
    {   FILE *cf = fopen("config/graphics.ini", "rb");
        if (cf) {                                          /* the shipped file: LF, and nothing to do at a new install's first start */
            fclose(cf);
            s = slurp("config/graphics.ini");
            assert(!strstr(s, "\r\n"));
            spit(old, s);
            assert(gfx_ini_refresh(old) == 0);
            { char *d = strstr(s, "\nvsync = auto\n") + 1; memmove(d, d + 13, strlen(d + 13) + 1); }      /* a key gone: LF stays */
            spit(old, s);
            assert(gfx_ini_refresh(old) == 1 && !strstr(slurp(old), "\r\n") && strstr(slurp(old), "\nvsync = auto\n"));
            free(s);
        }
    }
    printf("pcmenu self-test: all checks passed\n");
    return 0;
}
