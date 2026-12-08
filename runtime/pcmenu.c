/* [storybook] PC settings menu: a panel drawn by the runtime over the game, for the keys of graphics.ini.
 *
 * Open: F1 on the keyboard, or Start + Select (Plus + Minus) on player 1's controller; seen at the game's own pad reads
 * (pcmenu_gate, nnhid.c), so nothing runs while it is closed but one key and one mask test per read. While it is open:
 *   - the game is held: every guest thread stops at its next SDK call (hostrt.c g_guest_frozen, the console's suspension);
 *     its sound runs dry; the game's pad reads (none while held) get an idle pad, and after the menu
 *     closes too, until the buttons that closed it are let go;
 *   - a thread of its own reads player 1 (nnhid_menu_read: test scripts, the keyboard player's keys, the first controller),
 *     the arrow keys / Enter / Escape / F1 and the mouse, and posts a job to the render thread about 60 times a second that
 *     presents the game's last picture again with the panel over it (nvn_vk_pcmenu.c).
 * Controls: up / down choose a row, left / right (or A / Enter, B / Escape closes) change it; the mouse: point at a row,
 * click on the value (on '‹' for the one before). A change is written to graphics.ini at once (gfx_option_set: comments and
 * other keys kept) and applied while the game runs where the runtime can: cutscene_fps (the game library's switch), vsync
 * (present mode and pacing), the window (Linux), model detail, film grain, aspect,
 * resolution_scale (when the panel closes, so that going past 3.0 does not make its images; from the game's Options rows at
 * once: nvn_vk_draw.c rs_apply). The rest (frame_rate) is marked "applies at the next start". A key set by an environment
 * variable is shown and locked.
 * Rows with `optional` appear only when graphics.ini has their key (for keys of later builds; a frame-rate cap: one more row,
 * and its live field in gfx_option_set). Anisotropic filtering and the mip bias are fixed (16, -1; gfx_options.c) and have no rows since 2026-11-10.
 * The panel: drawn on the CPU (BGRA) when something changes, text with stb_truetype (third_party/, public domain / MIT) in
 * subsets of Marcellus and Source Sans 3 (SIL OFL 1.1, third_party/OFL-*.txt), embedded with #embed, the pictures from
 * runtime/art the same way; opaque, the whole window: the launcher's look (launcher/ui/launcher.rcss). The same drawing
 * makes the first-start screen (draw_prep) for nvn_vk_draw.c.
 * Some rows are not graphics.ini's: button_prompts and layout, of controllers.ini.
 * Test aids: SB_PCMENU_SHOT=<folder> (nvn_vk_pcmenu.c), SB_PCMENU_OPEN=<seconds> opens it that long after the first pad
 * read (for scripted runs without keys), SB_PCMENU_LOG=1 logs each input step. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>
#include <time.h>
#include "gfx_options.h"
#include "nnpad.h"
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "third_party/stb_truetype.h"

static const unsigned char k_font_head[] = {               /* Marcellus (SIL OFL 1.1, third_party/OFL-Marcellus.txt): titles */
#embed "third_party/Marcellus-pcmenu.ttf"
};
static const unsigned char k_font_ui[] = {                 /* Source Sans 3 Regular and SemiBold (SIL OFL 1.1, third_party/OFL-SourceSans3.txt) */
#embed "third_party/SourceSans3-pcmenu.ttf"
};
static const unsigned char k_font_uib[] = {
#embed "third_party/SourceSans3-SemiBold-pcmenu.ttf"
};

extern volatile LONG g_guest_frozen;                       /* hostrt.c */
extern volatile LONG g_display_close;                      /* display.c: the window is being closed (the game must run to exit) */
__declspec(dllimport) extern volatile int game_cutscene_fps; /* game_shim_eh.c (the game library) */
void nnhid_menu_read(uint64_t *buttons, int *lx, int *ly);       /* nnhid.c */
int nnhid_menu_key(int vk);
uint32_t nnhid_menu_pad(void);
int nnhid_menu_scan_vk(void);
int nvn_front_post_pcmenu(void);                           /* nvn_gl.c: 0 = not the Vulkan renderer */
int nvn_vk_hdr_on(void);                                   /* nvn_vk.c: the picture goes out as HDR now */
void display_vsync_apply(void);                            /* display.c */
int display_window_apply(void);
void display_quit(void);                                   /* the window's close, asked from here */
void display_mouse_want(int on);
int display_mouse_wheel_take(void);                        /* the wheel's notches since the last call, up > 0 */

/* A_PROMPTS..A_DEADZONE, A_MCAM..A_PAD_RESET: keys of controllers.ini. A_PAGE_*: subpages for Keyboard & Mouse and Controller remapping. A_QUIT: ends the game. */
enum {
    A_LIVE, A_CUT, A_VSYNC, A_WINDOW, A_SIZE, A_SCALE, A_RESTART,
    A_PROMPTS, A_LAYOUT, A_DEADZONE, A_PAGE_KB, A_PAGE_PAD, A_QUIT,
    A_MCAM, A_MSENS, A_MINV, A_KB_BIND, A_KB_RESET,
    A_PAD_BIND, A_PAD_RESET
};
#define ROW_VALUES 21
typedef struct {
    const char *key, *label, *help, *env, *dflt;           /* dflt: the reader's value when the key is not in the file */
    int apply, optional;
    const char *val[ROW_VALUES], *name[ROW_VALUES];
    int page, slot;                                        /* page: 0 Main, 1 Keyboard & Mouse, 2 Controller; slot: KB_N idx or Pro button 0..15 */
} Row;
#define KB_ROW(key, label, slot) {key, label, "Two keys an action: Left / Right or the pointer picks a box, Enter or a click binds a key or mouse button there, Del or right-click empties it.", NULL, NULL, A_KB_BIND, 0, {0}, {0}, 1, slot}
#define PAD_ROW(key, label, slot) {key, label, "A / Enter to press a controller button (swaps if used), Left / Right to cycle, Del / X / right-click to unbind.", NULL, NULL, A_PAD_BIND, 0, {0}, {0}, 2, slot}
static const Row k_rows[] = {
    {"window", "Display mode", "Windowed: a window of the size below. Borderless and fullscreen cover the monitor the window is on.", NULL, "windowed", A_WINDOW, 0,
     {"windowed", "borderless", "fullscreen"}, {"Windowed", "Borderless", "Fullscreen"}, 0, 0},
    {"size", "Window size", "The window's size in windowed mode. The game is drawn at the internal resolution and shown at this size.", "SB_WINDOW", NULL, A_SIZE, 0,
     {"1280x720", "1600x900", "1920x1080", "2560x1440", "3840x2160"}, {"1280 \xC3\x97 720", "1600 \xC3\x97 900", "1920 \xC3\x97 1080", "2560 \xC3\x97 1440", "3840 \xC3\x97 2160"}, 0, 0},
    {"vsync", "Vertical sync", "Auto: locked to a multiple of the target rate, else the program's own clock. Off: no waiting, tearing allowed. On: the swapchain's FIFO.", "SB_VK_PRESENT", "auto", A_VSYNC, 0,
     {"auto", "display", "clock", "off", "on", "mailbox"}, {"Auto", "Display", "Clock", "Off", "On", "Mailbox"}, 0, 0},
    {"frame_rate", "Frame rate", "Target frame rate (60 to 960 fps; any integer can be set in graphics.ini). Applies at the next start.", "SB_FRAME_RATE", "60", A_RESTART, 0,
     {"60", "90", "120", "144", "165", "180", "240", "360", "480", "720", "960"},
     {"60 fps", "90 fps", "120 fps", "144 fps", "165 fps", "180 fps", "240 fps", "360 fps", "480 fps", "720 fps", "960 fps"}, 0, 0},
    {"cutscene_fps", "Cutscene frame rate", "30 fps as on the console, or 60 fps when frame rate is 60. Above 60 fps cutscenes match the target frame rate.", "SB_CUTSCENE_FPS", "30", A_CUT, 0,
     {"30", "60"}, {"30 fps", "60 fps"}, 0, 0},
    {"frame_time_overlay", "Performance overlay", "The frame rate and the frame time of the last second, at the top right of the picture.", NULL, "off", A_LIVE, 0,
     {"off", "on"}, {"Off", "On"}, 0, 0},
    {"audio_output", "Audio output", "Stereo: the game mixes down to two channels, as a console set to stereo. Surround: the game's own 5.1 mix goes to your sound device (fewer speakers get it mixed down). Applies at the next start.", "SB_AUDIO_CHANNELS", "stereo", A_RESTART, 0,
     {"stereo", "surround"}, {"Stereo", "Surround (5.1)"}, 0, 0},
    {"volume", "Volume", "The game's loudness. 100 % is the game's own level; above it the loudest passages can distort.", NULL, "100", A_LIVE, 0,
     {"0", "25", "50", "75", "100", "125", "150", "175", "200"}, {"Muted", "25 %", "50 %", "75 %", "100 %", "125 %", "150 %", "175 %", "200 %"}, 0, 0},
    {"resolution_scale", "Internal resolution", "The picture's height: 900p (1600 \xC3\x97 900) is its own, 2160p is 4K; above 900p, Upscaling's quality modes draw a smaller scene. Applies when this panel closes. The first time away from 900p the game may stop a while for its shaders.", "SB_VK_SCALE", "1.0", A_SCALE, 0,
     {"0.4", "0.5", "0.6", "0.75", "0.8", "1.0", "1.2", "1.6", "2.0", "2.4", "3.0"},
     {"360p", "450p", "540p", "675p", "720p", "900p", "1080p", "1440p", "1800p", "2160p", "2700p"}, 0, 0},
    {"upscaler", "Upscaling", "Experimental. Native AA smooths edges over frames; Quality to Ultra Performance upscale a smaller scene. DLSS (Windows, Linux), FSR 4 and XeSS (Windows) need Get DLSS / Get FSR 4 / Get XeSS in the launcher's Upscaling settings, else FSR 3.1 runs. Applies when this panel closes.", "SB_UPSCALER", "off", A_SCALE, 0,
     {"off", "fsr3", "fsr3_quality", "fsr3_balanced", "fsr3_performance", "fsr3_ultra_performance", "dlaa", "dlss_quality", "dlss_balanced", "dlss_performance", "dlss_ultra_performance",
      "fsr4", "fsr4_quality", "fsr4_balanced", "fsr4_performance", "fsr4_ultra_performance", "xess", "xess_quality", "xess_balanced", "xess_performance", "xess_ultra_performance"},
     {"Off", "FSR 3 Native AA", "FSR 3 Quality", "FSR 3 Balanced", "FSR 3 Performance", "FSR 3 Ultra Performance", "DLAA", "DLSS Quality", "DLSS Balanced", "DLSS Performance", "DLSS Ultra Performance",
      "FSR 4 Native AA", "FSR 4 Quality", "FSR 4 Balanced", "FSR 4 Performance", "FSR 4 Ultra Performance", "XeSS Native AA", "XeSS Quality", "XeSS Balanced", "XeSS Performance", "XeSS Ultra Performance"}, 0, 0},      /* [storybook] Witch-Time issue 190: the DLSS values need an NVIDIA RTX GPU and the player's nvngx_dlss.dll (Linux: libnvidia-ngx-dlss.so.<version>); else FSR runs */
    {"hdr", "HDR", "Auto: HDR output while the desktop's HDR is on for this monitor. The scene's lights go above white, up to HDR peak; menus and the HUD stay at white.", NULL, "auto", A_LIVE, 0,
     {"auto", "off", "on"}, {"Auto", "Off", "On"}, 0, 0},
    {"hdr_format", "HDR format", "HDR10: 10-bit PQ BT.2020. scRGB: 16-bit linear float (where supported by the display driver).", NULL, "hdr10", A_LIVE, 0,
     {"hdr10", "scrgb"}, {"HDR10", "scRGB"}, 0, 0},
    {"hdr_paper_white", "HDR white", "How bright the game's white is with HDR on. Auto: the desktop's brightness of SDR programs.", NULL, "auto", A_LIVE, 0,
     {"auto", "100", "150", "200", "250", "300", "400"}, {"Auto", "100 nits", "150 nits", "200 nits", "250 nits", "300 nits", "400 nits"}, 0, 0},
    {"hdr_peak", "HDR peak", "How bright the scene's brightest parts get with HDR on: your monitor's peak brightness. Auto: what the desktop says (Linux), 1000 on Windows.", NULL, "auto", A_LIVE, 0,
     {"auto", "400", "600", "800", "1000", "1500", "2000", "4000"}, {"Auto", "400 nits", "600 nits", "800 nits", "1000 nits", "1500 nits", "2000 nits", "4000 nits"}, 0, 0},
    {"hdr_gamma", "HDR gamma", "How the game's colours are read with HDR on. Gamma 2.2: deep blacks, like an SDR monitor. sRGB: lighter dark tones.", NULL, "2.2", A_LIVE, 0,
     {"2.2", "srgb"}, {"Gamma 2.2", "sRGB"}, 0, 0},
    {"aspect", "Picture fit", "Keep shape: the picture keeps its shape, with black bars on a window of another shape. Stretch: it fills the window.", NULL, "keep", A_LIVE, 0,
     {"keep", "stretch"}, {"Keep shape", "Stretch"}, 0, 0},
    {"aspect_ratio", "Aspect ratio", "The shape of the game's picture. Auto follows the monitor's shape. Wider than 16:9 expands horizontally; 16:10 expands vertically. Applies at the next start.", "RECOMPS_ASPECT", "16:9", A_RESTART, 0,
     {"16:9", "auto"}, {"16:9", "Auto"}, 0, 0},
    {"hud_area", "HUD area", "Screen: corner HUD elements anchor to the screen edges on 16:10 and ultrawide. 16:9: kept inside a centred 16:9 safe area.", "RECOMPS_HUD_CENTRE", "screen", A_LIVE, 0,
     {"screen", "16:9"}, {"Screen", "16:9"}, 0, 0},
    {"button_prompts", "Button prompts", "Which buttons the game shows. Auto follows what you use, pad, keyboard or mouse. The others always show that set.", NULL, "auto", A_PROMPTS, 0,
     {"auto", "playstation", "xbox", "switch", "keyboard"}, {"Auto", "PlayStation", "Xbox", "Switch", "Keyboard"}, 0, 0},
    {"layout", "Face buttons", "Which button is A, and so confirms. Nintendo: the right one. Xbox / PlayStation: the one marked A, or Cross. Menus, gameplay and prompts follow.", NULL, "auto", A_LAYOUT, 0,
     {"auto", "positional", "labels"}, {"Auto", "Nintendo", "Xbox / PlayStation"}, 0, 0},
    {"deadzone", "Stick dead zone", "How far a stick moves before the game sees it, both sticks. Raise it if Cereza or Cheshire moves on its own.", NULL, "0.10", A_DEADZONE, 0,
     {"0.00", "0.05", "0.10", "0.15", "0.20", "0.25", "0.30", "0.35", "0.40", "0.45", "0.50"},
     {"0 %", "5 %", "10 %", "15 %", "20 %", "25 %", "30 %", "35 %", "40 %", "45 %", "50 %"}, 0, 0},
    {"kb_controls", "Keyboard & Mouse", "Rebind every key, mouse button and stick direction for Cereza and Cheshire. Saved to config/controllers.ini.", NULL, "open", A_PAGE_KB, 0,
     {"open"}, {"Configure"}, 0, 0},
    {"pad_controls", "Controller Buttons", "Remap any Switch controller button to another button or unbind it. Saved to config/controllers.ini.", NULL, "open", A_PAGE_PAD, 0,
     {"open"}, {"Configure"}, 0, 0},
    {"quit", "Quit to desktop", "Ends the game, as closing its window does. Progress since the last save is lost. A asks once more first.", NULL, "quit", A_QUIT, 0,
     {"quit"}, {"Quit"}, 0, 0},      /* issues 212, 277: a pad-only player in fullscreen had no way out */

    /* ---- Page 1: Keyboard & Mouse remapping (Storybook dual-character controls) ---- */
    {"mouse_camera", "Mouse right stick", "Steer Cheshire (right stick) with the mouse in addition to keys. Captures the cursor when clicking the game window.", NULL, "off", A_MCAM, 0,
     {"off", "on"}, {"Off", "On"}, 1, 0},
    {"mouse_sensitivity", "Mouse sensitivity", "How fast mouse movement deflects the right stick when Mouse right stick is on.", NULL, "1.0", A_MSENS, 0,
     {"0.4", "0.6", "0.8", "1.0", "1.25", "1.5", "2.0", "3.0"}, {"0.4 \xC3\x97", "0.6 \xC3\x97", "0.8 \xC3\x97", "1.0 \xC3\x97", "1.25 \xC3\x97", "1.5 \xC3\x97", "2.0 \xC3\x97", "3.0 \xC3\x97"}, 1, 0},
    {"mouse_invert_y", "Mouse invert Y", "Flip vertical mouse movement for the right stick.", NULL, "off", A_MINV, 0,
     {"off", "on"}, {"Off", "On"}, 1, 0},
    KB_ROW("kb_ls_up",    "Cereza: Move Up (LS)",      17),
    KB_ROW("kb_ls_down",  "Cereza: Move Down (LS)",    19),
    KB_ROW("kb_ls_left",  "Cereza: Move Left (LS)",    16),
    KB_ROW("kb_ls_right", "Cereza: Move Right (LS)",   18),
    KB_ROW("kb_walk",     "Cereza: Walk (Slow)",       24),
    KB_ROW("kb_l",        "Cereza: Hug / Interact (L)", 6),
    KB_ROW("kb_zl",       "Cereza: Witch Pulse (ZL)",   8),
    KB_ROW("kb_l3",       "Cereza: Stick Press (L3)",   4),
    KB_ROW("kb_rs_up",    "Cheshire: Move Up (RS)",    21),
    KB_ROW("kb_rs_down",  "Cheshire: Move Down (RS)",  23),
    KB_ROW("kb_rs_left",  "Cheshire: Move Left (RS)",  20),
    KB_ROW("kb_rs_right", "Cheshire: Move Right (RS)", 22),
    KB_ROW("kb_zr",       "Cheshire: Attack (ZR)",      9),
    KB_ROW("kb_r",        "Cheshire: Skill (R)",        7),
    KB_ROW("kb_r3",       "Cheshire: Stick Press (R3)", 5),
    KB_ROW("kb_a",        "Confirm / A",                0),
    KB_ROW("kb_b",        "Cancel / B",                 1),
    KB_ROW("kb_x",        "Action / X",                 2),
    KB_ROW("kb_y",        "Action / Y",                 3),
    KB_ROW("kb_up",       "D-Pad Up",                  13),
    KB_ROW("kb_down",     "D-Pad Down",                15),
    KB_ROW("kb_left",     "D-Pad Left",                12),
    KB_ROW("kb_right",    "D-Pad Right",               14),
    KB_ROW("kb_plus",     "Pause (Plus)",              10),
    KB_ROW("kb_minus",    "Storybook / Map (Minus)",   11),
    {"kb_reset", "Reset keyboard defaults", "Restores all Storybook keyboard & mouse bindings to their built-in defaults. Press twice to confirm.", NULL, "reset", A_KB_RESET, 0,
     {"reset"}, {"Reset"}, 1, 0},

    /* ---- Page 2: Controller Button remapping (all 16 Switch Pro buttons) ---- */
    PAD_ROW("pad_l",      "Cereza: Hug / Interact (L)", 6),
    PAD_ROW("pad_zl",     "Cereza: Witch Pulse (ZL)",   8),
    PAD_ROW("pad_l3",     "Cereza: Stick Press (L3)",   4),
    PAD_ROW("pad_zr",     "Cheshire: Attack (ZR)",      9),
    PAD_ROW("pad_r",      "Cheshire: Skill (R)",        7),
    PAD_ROW("pad_r3",     "Cheshire: Stick Press (R3)", 5),
    PAD_ROW("pad_a",      "Confirm / A",                0),
    PAD_ROW("pad_b",      "Cancel / B",                 1),
    PAD_ROW("pad_x",      "Action / X",                 2),
    PAD_ROW("pad_y",      "Action / Y",                 3),
    PAD_ROW("pad_plus",   "Pause (Plus)",              10),
    PAD_ROW("pad_minus",  "Storybook / Map (Minus)",   11),
    PAD_ROW("pad_up",     "D-Pad Up",                  13),
    PAD_ROW("pad_down",   "D-Pad Down",                15),
    PAD_ROW("pad_left",   "D-Pad Left",                12),
    PAD_ROW("pad_right",  "D-Pad Right",               14),
    {"pad_reset", "Reset controller defaults", "Restores all controller button remaps to the standard Switch layout. Press twice to confirm.", NULL, "reset", A_PAD_RESET, 0,
     {"reset"}, {"Reset"}, 2, 0},
};
#define NROW ((int)(sizeof k_rows / sizeof k_rows[0]))
#define PCM_MAX_VIS 11                                     /* max visible rows per page before scrolling */

static SRWLOCK g_lock = SRWLOCK_INIT;
static volatile LONG g_open, g_work, g_job;
static ULONGLONG g_open_at, g_close_at;                    /* the opening's and the closing's start (the GPU path animates them: pcmenu_gpu_scene) */
#define PCM_OPEN_MS 320                                        /* the opening: a quick start, a gradual finish (ease_out) */
#define PCM_CLOSE_MS 220                                       /* the closing: the same way back, quicker */
static volatile LONG g_release;                            /* a bit per npad id: that player still holds what was pressed in the menu */
static int g_sel, g_cur[NROW], g_start[NROW], g_shown[NROW], g_lock_why[NROW], g_inited, g_said_restart[NROW], g_nowin;
static char g_raw[NROW][32];                               /* a value of the file that is none of the row's: shown as it is */
static unsigned g_ver;
static int g_env_cut, g_env_set[NROW];
static int g_quit_ask, g_reset_ask;                        /* two-press confirmation for Quit and Reset rows */
static int g_page, g_scroll, g_page0_sel;                  /* 0 Main, 1 Keyboard & Mouse, 2 Controller; viewport scroll; saved Page 0 selection */
static int g_sec, g_tab_x[3][2], g_tab_y[2];               /* Main's section shown (row_sec), and where its tabs were drawn (for clicks) */
static int g_cap = -1, g_cap_armed;                        /* row index currently waiting for press-to-bind capture (-1 = none) */
static int g_kb_col, g_cap_col, g_kb_split[NROW];          /* Keyboard & Mouse rows: the box chosen (0 first key, 1 second), the one a capture fills, where the boxes meet */
static ULONGLONG g_cap_t;
static char g_status[96];                                  /* transient confirmation note under the rows */
static int g_fam, g_letter;                                /* the button names of the hints */
/* the environment as the program started (gfx_options sets SB_CUTSCENE_FPS itself, later) */
__attribute__((constructor)) static void pcmenu_env(void) {
    for (int i = 0; i < NROW; i++) g_env_set[i] = k_rows[i].env && getenv(k_rows[i].env) != NULL;
}
static int row_sec(int i) {                                /* Main's sections: 0 Display, 1 Graphics, 2 Controls, by the rows that start them; -1 = on all three (Quit) */
    static int g, c;
    if (!c) for (int k = 0; k < NROW; k++) { if (!strcmp(k_rows[k].key, "resolution_scale")) g = k; if (!strcmp(k_rows[k].key, "button_prompts")) c = k; }
    return k_rows[i].apply == A_QUIT ? -1 : i >= c ? 2 : i >= g ? 1 : 0;
}
static int row_on(int i) { return g_shown[i] && k_rows[i].page == g_page && (g_page || row_sec(i) < 0 || row_sec(i) == g_sec) && (strncmp(k_rows[i].key, "hdr_", 4) || nvn_vk_hdr_on()); }      /* HDR's two brightness rows: while the picture goes out as HDR */
static int row_count(int i) {
    if (k_rows[i].apply == A_PAD_BIND) return 17;          /* 0 = Unbound, 1..16 = Pro button 0..15 */
    int n = 0; while (n < ROW_VALUES && k_rows[i].val[n]) n++; return n;
}
static int find_val(int i, const char *v) {
    for (int k = 0; k < row_count(i); k++) {
        if (!_stricmp(k_rows[i].val[k], v)) return k;
        char *e; double a = strtod(v, &e), b = atof(k_rows[i].val[k]);       /* numbers: 1 = 1.0, 0.50 = 0.5 */
        if (e != v && !*e && strspn(k_rows[i].val[k], "+-.0123456789") == strlen(k_rows[i].val[k]) && fabs(a - b) < 1e-6) return k;
    }
    return -1;
}
static int page_list(int out[NROW]) {
    int n = 0;
    for (int i = 0; i < NROW; i++) if (row_on(i)) out[n++] = i;
    return n;
}
static void ensure_visible(void) {
    int list[NROW], total = page_list(list), pos = 0;
    for (int k = 0; k < total; k++) if (list[k] == g_sel) { pos = k; break; }
    int vis = total <= PCM_MAX_VIS ? total : PCM_MAX_VIS;
    if (vis <= 0) { g_scroll = 0; return; }
    if (pos < g_scroll) g_scroll = pos;
    if (pos >= g_scroll + vis) g_scroll = pos - vis + 1;
    if (g_scroll > total - vis) g_scroll = total - vis;
    if (g_scroll < 0) g_scroll = 0;
}
static void controls_sync(void) {                          /* refresh Page 1 & Page 2 row states from nnpad_sdl.c */
    char v[64];
    for (int i = 0; i < NROW; i++) {
        const Row *r = &k_rows[i];
        if (r->apply == A_MCAM) { g_cur[i] = find_val(i, nnpad_mouse_cam_setting()); g_start[i] = g_cur[i]; }
        else if (r->apply == A_MINV) { g_cur[i] = find_val(i, nnpad_mouse_inv_setting()); g_start[i] = g_cur[i]; }
        else if (r->apply == A_MSENS) {
            nnpad_mouse_sens_setting(v, sizeof v);
            if ((g_cur[i] = find_val(i, v)) < 0) snprintf(g_raw[i], sizeof g_raw[i], "%s", v);
            g_start[i] = g_cur[i];
        } else if (r->apply == A_PAD_BIND) {
            int pb = nnpad_pad_prompt_button(r->slot);
            g_cur[i] = pb >= 0 ? pb + 1 : 0;
            g_start[i] = g_cur[i];
        }
    }
}
static void page_switch(int page, int restore_sel) {
    if (g_page == 0 && page != 0) g_page0_sel = g_sel;
    g_page = page; g_cap = -1; g_quit_ask = 0; g_reset_ask = 0; g_status[0] = 0; g_scroll = 0;
    if (page != 0) controls_sync();
    if (page == 0 && restore_sel >= 0 && restore_sel < NROW && row_on(restore_sel)) {
        g_sel = restore_sel;
    } else {
        g_sel = 0;
        while (g_sel < NROW - 1 && !row_on(g_sel)) g_sel++;
    }
    ensure_visible();
}
static void page_go(void) { page_switch(0, -1); }          /* the first row shown on Main */
static void sec_go(int sec) { g_sec = (sec + 3) % 3; page_switch(0, -1); }      /* another of Main's sections, at its first row */
static void menu_init(void) {                              /* the first opening: the file's values = what runs */
    const GfxOptions *o = gfx_options();
    char v[64];
    for (int i = 0; i < NROW; i++) {
        const Row *r = &k_rows[i];
        if (r->apply == A_KB_BIND || r->apply == A_PAD_BIND || r->apply == A_KB_RESET || r->apply == A_PAD_RESET || r->apply == A_PAGE_KB || r->apply == A_PAGE_PAD || r->apply == A_QUIT) {
            g_shown[i] = 1; g_cur[i] = 0; g_start[i] = 0; g_lock_why[i] = 0; continue;
        }
        int have = r->apply == A_SIZE || r->apply == A_PROMPTS || r->apply == A_LAYOUT || r->apply == A_DEADZONE ||
                   r->apply == A_MCAM || r->apply == A_MSENS || r->apply == A_MINV || gfx_ini_get(r->key, v, sizeof v);
        if (r->apply == A_WINDOW) { static const char *const w[3] = {"windowed", "borderless", "fullscreen"}; snprintf(v, sizeof v, "%s", w[o->window_mode]); have = 1; }      /* [storybook] what runs: Big Picture's borderless included (gfx_options.c) */
        else if (r->apply == A_SIZE) snprintf(v, sizeof v, "%dx%d", o->width, o->height);      /* SB_WINDOW included */
        else if (!strcmp(r->key, "frame_rate")) snprintf(v, sizeof v, "%d", o->frame_rate);      /* SB_FRAME_RATE and 60..960 clamp included */
        else if (r->apply == A_CUT) snprintf(v, sizeof v, "%d", o->cutscene_fps == 60 ? 60 : 30);
        else if (r->apply == A_PROMPTS) snprintf(v, sizeof v, "%s", nnpad_prompts_setting());
        else if (r->apply == A_LAYOUT) snprintf(v, sizeof v, "%s", nnpad_layout_setting());
        else if (r->apply == A_DEADZONE) snprintf(v, sizeof v, "%s", nnpad_deadzone_setting());
        else if (r->apply == A_MCAM) snprintf(v, sizeof v, "%s", nnpad_mouse_cam_setting());
        else if (r->apply == A_MINV) snprintf(v, sizeof v, "%s", nnpad_mouse_inv_setting());
        else if (r->apply == A_MSENS) nnpad_mouse_sens_setting(v, sizeof v);
        else if (!have) snprintf(v, sizeof v, "%s", r->dflt ? r->dflt : "");
        g_shown[i] = !r->optional || have;
        if ((g_cur[i] = find_val(i, v)) < 0) {
            if (!strcmp(r->key, "frame_rate")) snprintf(g_raw[i], sizeof g_raw[i], "%s fps", v);
            else snprintf(g_raw[i], sizeof g_raw[i], "%s", v);
        }
        g_start[i] = g_cur[i];
        g_lock_why[i] = g_env_set[i] ? 1 : o->profile == 1 && (!strcmp(r->key, "vsync") || !strcmp(r->key, "resolution_scale")) ? 2 : r->apply == A_SIZE && g_cur[i - 1] ? 3 : 0;   /* 3: not windowed (the window row is the one above) */
    }
    controls_sync();
    if (!row_on(g_sel)) page_go();
    g_inited = 1;
}

/* ---------------------------------------------------------------- drawing (BGRA, on the CPU) */
/* Storybook picture-book aesthetic (matching docs/mockup/launcher-picturebook.html and launcher/ui/launcher.rcss):
 * warm parchment paper (#eeebe3) with subtle paper grain, organic sage/fairy-blue watercolor edge washes, hand-cut
 * botanical leaves/ferns/tendrils, delicate spine vine, faint pale pine stand + moon silhouette, slate ink (#46586e),
 * forest green accents (#5f8f7f), and a ragged slate-blue ink brush (#4f6a8a) behind the chosen row.
 * The in-game panel is a vertical right-hand book page sliding over the paused game on the GPU path (the CPU fallback
 * fills the left side with a calm book-cover slate). The first-start shader screen is a full two-page book spread
 * whose 7-pine forest drawing fills in from left to right as shaders are prepared. */
static stbtt_fontinfo g_f_head, g_f_ui, g_f_uib;          /* Marcellus (headings, labels); Source Sans 3 Regular & SemiBold */
static uint8_t *g_px;                                      /* the panel (BGRA) */
static int g_pw, g_ph, g_rect[4], g_for_w, g_for_h;
typedef struct { uint8_t *px; int n, x0, y0, x1, y1; } Layer;
static Layer *g_to;
static void layer_clear(Layer *l) {
    if (!l->px || l->n != g_pw * g_ph) { free(l->px); l->px = calloc((size_t)g_pw * g_ph, 4); l->n = g_pw * g_ph; }
    else memset(l->px, 0, (size_t)g_pw * g_ph * 4);
    l->x0 = g_pw; l->y0 = g_ph; l->x1 = l->y1 = 0;
}
static void layer_free(Layer *l) { free(l->px); l->px = NULL; l->n = 0; }
static void layer_over(const Layer *l) {
    if (!l->px) return;
    for (int j = l->y0; j < l->y1; j++) for (int i = l->x0; i < l->x1; i++) {
        const uint8_t *q = l->px + ((size_t)j * g_pw + i) * 4;
        if (!q[3]) continue;
        uint8_t *p = g_px + ((size_t)j * g_pw + i) * 4;
        float k = 1 - q[3] / 255.0f;
        p[0] = (uint8_t)(p[0] * k + q[0] + 0.5f); p[1] = (uint8_t)(p[1] * k + q[1] + 0.5f); p[2] = (uint8_t)(p[2] * k + q[2] + 0.5f);
    }
}
static void layer_blend(int x, int y, float b, float g, float r, float a) {
    Layer *l = g_to;
    uint8_t *p = l->px + ((size_t)y * g_pw + x) * 4;
    float k = 1 - a;
    p[0] = (uint8_t)(p[0] * k + b + 0.5f); p[1] = (uint8_t)(p[1] * k + g + 0.5f); p[2] = (uint8_t)(p[2] * k + r + 0.5f); p[3] = (uint8_t)(p[3] * k + a * 255 + 0.5f);
    if (x < l->x0) l->x0 = x; if (y < l->y0) l->y0 = y; if (x + 1 > l->x1) l->x1 = x + 1; if (y + 1 > l->y1) l->y1 = y + 1;
}
static unsigned g_drawn_ver = ~0u, g_gen;
static int g_row_y[NROW], g_row_h, g_row_x0[NROW], g_row_x1[NROW], g_val_x0[NROW], g_val_x1[NROW], g_close_r[4], g_sb_r[4];   /* sb_r: the scrollbar's click zone (w 0: none) */
/* Palette in BGRA byte order {b, g, r} */
typedef struct { uint8_t b, g, r; } Rgb;
static const Rgb C_PAPER    = {227, 235, 238}, C_CREAM    = {239, 245, 247}, C_INK      = {110, 88, 70},
                 C_INK_SOFT = {140, 122, 107}, C_MUTE     = {163, 147, 133}, C_RING     = {203, 198, 191},
                 C_BRUSH    = {138, 106, 79},  C_FOREST   = {127, 143, 95},  C_SAGE     = {180, 192, 156},
                 C_TEAL     = {166, 169, 127}, C_FAIRY    = {220, 211, 185}, C_WASH_L   = {173, 179, 143},
                 C_PINE_BG  = {224, 221, 207}, C_MOON_BG  = {236, 235, 227}, C_CRIMSON  = {86, 86, 184},
                 C_COVER0   = {76, 62, 50},    C_COVER1   = {96, 80, 66},    C_WHITE    = {255, 255, 255};
static const Rgb k_pb_tints[7] = {
    {166, 169, 127}, {180, 192, 156}, {147, 154, 111}, {220, 211, 185},
    {173, 179, 143}, {127, 143, 95},  {196, 199, 169}
};
static int fonts_init(void) {
    return stbtt_InitFont(&g_f_head, k_font_head, stbtt_GetFontOffsetForIndex(k_font_head, 0)) &&
           stbtt_InitFont(&g_f_ui, k_font_ui, stbtt_GetFontOffsetForIndex(k_font_ui, 0)) &&
           stbtt_InitFont(&g_f_uib, k_font_uib, stbtt_GetFontOffsetForIndex(k_font_uib, 0));
}
static void put(int x, int y, Rgb c, float a) {
    if (x < 0 || y < 0 || x >= g_pw || y >= g_ph || a <= 0) return;
    if (a > 1) a = 1;
    if (g_to) { layer_blend(x, y, c.b * a, c.g * a, c.r * a, a); return; }
    uint8_t *p = g_px + ((size_t)y * g_pw + x) * 4;
    if (a >= 1) { p[0] = c.b; p[1] = c.g; p[2] = c.r; p[3] = 255; return; }
    p[0] = (uint8_t)(p[0] + (c.b - p[0]) * a); p[1] = (uint8_t)(p[1] + (c.g - p[1]) * a); p[2] = (uint8_t)(p[2] + (c.r - p[2]) * a);
}
static Rgb mix(Rgb a, Rgb b, float t) { Rgb c = {(uint8_t)(a.b + (b.b - a.b) * t), (uint8_t)(a.g + (b.g - a.g) * t), (uint8_t)(a.r + (b.r - a.r) * t)}; return c; }
static void rect(int x, int y, int w, int h, Rgb c, float a) { for (int j = y; j < y + h; j++) for (int i = x; i < x + w; i++) put(i, j, c, a); }
static void hgrad_a(int x, int y, int w, int h, Rgb a, Rgb b, float a0, float a1) {
    for (int i = 0; i < w; i++) { float t = (float)i / (w > 1 ? w - 1 : 1); rect(x + i, y, 1, h, mix(a, b, t), a0 + (a1 - a0) * t); }
}
static void disc(float cx, float cy, float r, Rgb c, float ring) {      /* ring > 0: only the outline */
    for (int y = (int)(cy - r - 1); y <= (int)(cy + r + 1); y++) for (int x = (int)(cx - r - 1); x <= (int)(cx + r + 1); x++) {
        float d = sqrtf((x + 0.5f - cx) * (x + 0.5f - cx) + (y + 0.5f - cy) * (y + 0.5f - cy)), a = r - d + 0.5f;
        if (ring > 0) { float b = d - (r - ring) + 0.5f; a = a < b ? a : b; }
        put(x, y, c, a > 1 ? 1 : a);
    }
}

/* ---- procedural picture-book vector art (matching launcher/src/ui_render.cpp) ---- */
typedef struct { float x, y; } PbPt;
static inline float pb_clamp(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static inline float pb_hash2(int x, int y, uint32_t s) {
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u + s * 1442695041u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return (float)((h ^ (h >> 16)) & 0xffffu) / 65535.0f;
}
static float pb_vnoise(float x, float y, uint32_t s) {
    int xi = (int)floorf(x), yi = (int)floorf(y);
    float fx = x - xi, fy = y - yi;
    fx = fx * fx * (3.0f - 2.0f * fx); fy = fy * fy * (3.0f - 2.0f * fy);
    float a = pb_hash2(xi, yi, s), b = pb_hash2(xi + 1, yi, s);
    float c = pb_hash2(xi, yi + 1, s), d = pb_hash2(xi + 1, yi + 1, s);
    return a + (b - a) * fx + (c - a) * fy + (a - b - c + d) * fx * fy;
}
static float pb_fbm(float x, float y, uint32_t s, int oct) {
    float sum = 0, amp = 0.5f, freq = 1.0f, norm = 0;
    for (int i = 0; i < oct; i++) { sum += pb_vnoise(x * freq, y * freq, s + (uint32_t)i * 31u) * amp; norm += amp; amp *= 0.5f; freq *= 2.03f; }
    return sum / norm;
}
static float pb_rng(uint64_t *seed) { *seed = (*seed * 16807ULL) % 2147483647ULL; return (float)(*seed) / 2147483647.0f; }
static float pb_range(uint64_t *seed, float a, float b) { return a + pb_rng(seed) * (b - a); }
static int pb_pick(uint64_t *seed, int n) { int i = (int)(pb_rng(seed) * n); return i >= n ? n - 1 : i; }

static int pb_append_quad(PbPt *out, int n, int maxn, PbPt a, PbPt c, PbPt b, int steps) {
    for (int i = 1; i <= steps && n < maxn; i++) {
        float t = (float)i / steps, u = 1.0f - t;
        out[n].x = u * u * a.x + 2 * u * t * c.x + t * t * b.x;
        out[n].y = u * u * a.y + 2 * u * t * c.y + t * t * b.y;
        n++;
    }
    return n;
}
static int pb_append_cubic(PbPt *out, int n, int maxn, PbPt a, PbPt c1, PbPt c2, PbPt b, int steps) {
    for (int i = 1; i <= steps && n < maxn; i++) {
        float t = (float)i / steps, u = 1.0f - t;
        out[n].x = u * u * u * a.x + 3 * u * u * t * c1.x + 3 * u * t * t * c2.x + t * t * t * b.x;
        out[n].y = u * u * u * a.y + 3 * u * u * t * c1.y + 3 * u * t * t * c2.y + t * t * t * b.y;
        n++;
    }
    return n;
}
static void pb_xform(PbPt *pts, int n, float cx, float cy, float rot_deg, float sx, float sy, float tx, float ty) {
    float r = rot_deg * 3.14159265f / 180.0f, cs = cosf(r), sn = sinf(r);
    for (int i = 0; i < n; i++) {
        float x = (pts[i].x - cx) * sx, y = (pts[i].y - cy) * sy;
        pts[i].x = tx + x * cs - y * sn;
        pts[i].y = ty + x * sn + y * cs;
    }
}
static void pb_fill_poly(const PbPt *poly, int n, Rgb col, float alpha, int x_clip_min, int y_clip_max) {
    if (n < 3) return;
    float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
    for (int i = 0; i < n; i++) {
        if (poly[i].x < minx) minx = poly[i].x; if (poly[i].x > maxx) maxx = poly[i].x;
        if (poly[i].y < miny) miny = poly[i].y; if (poly[i].y > maxy) maxy = poly[i].y;
    }
    int x0 = (int)floorf(minx), x1 = (int)ceilf(maxx);
    int y0 = (int)floorf(miny), y1 = (int)ceilf(maxy);
    if (x0 < x_clip_min) x0 = x_clip_min; if (x1 >= g_pw) x1 = g_pw - 1;
    if (y0 < 0) y0 = 0; if (y1 >= g_ph) y1 = g_ph - 1;
    if (y_clip_max > 0 && y1 >= y_clip_max) y1 = y_clip_max - 1;
    if (x0 > x1 || y0 > y1) return;
    int span = x1 - x0 + 1;
    uint8_t *cov = (uint8_t *)malloc((size_t)span);
    if (!cov) return;
    float xs[64];
    for (int y = y0; y <= y1; y++) {
        memset(cov, 0, (size_t)span);
        for (int sy = 0; sy < 4; sy++) {
            float py = y + (sy + 0.5f) * 0.25f;
            int nx = 0;
            for (int i = 0, j = n - 1; i < n && nx < 64; j = i++) {
                PbPt a = poly[j], b = poly[i];
                if ((a.y <= py && b.y > py) || (b.y <= py && a.y > py))
                    xs[nx++] = a.x + (py - a.y) * (b.x - a.x) / (b.y - a.y);
            }
            for (int a = 1; a < nx; a++) { float key = xs[a]; int b = a - 1; while (b >= 0 && xs[b] > key) { xs[b + 1] = xs[b]; b--; } xs[b + 1] = key; }
            for (int k = 0; k + 1 < nx; k += 2) {
                int ix0 = (int)floorf(xs[k]), ix1 = (int)ceilf(xs[k + 1]);
                if (ix0 < x0) ix0 = x0; if (ix1 > x1) ix1 = x1;
                for (int x = ix0; x <= ix1; x++) {
                    float l = xs[k] > (float)x ? xs[k] : (float)x, r = xs[k + 1] < (float)(x + 1) ? xs[k + 1] : (float)(x + 1);
                    if (r > l) { int v = cov[x - x0] + (int)((r - l) * 63.75f + 0.5f); cov[x - x0] = (uint8_t)(v > 255 ? 255 : v); }
                }
            }
        }
        for (int x = x0; x <= x1; x++) if (cov[x - x0]) put(x, y, col, alpha * (cov[x - x0] / 255.0f));
    }
    free(cov);
}
static float pb_seg_dist(float px, float py, PbPt a, PbPt b) {
    float dx = b.x - a.x, dy = b.y - a.y, l2 = dx * dx + dy * dy;
    float t = l2 > 1e-6f ? pb_clamp(((px - a.x) * dx + (py - a.y) * dy) / l2, 0.0f, 1.0f) : 0.0f;
    return hypotf(px - (a.x + dx * t), py - (a.y + dy * t));
}
static void pb_stroke_poly(const PbPt *pts, int n, int closed, float width, Rgb col, float alpha, float dash_on, float dash_off, float max_frac, int x_clip_min, int y_clip_max) {
    if (n < 2) return;
    int segs = closed ? n : n - 1;
    float total_len = 0;
    for (int i = 0; i < segs; i++) {
        PbPt a = pts[i], b = pts[(i + 1) % n];
        total_len += hypotf(b.x - a.x, b.y - a.y);
    }
    float limit = total_len * pb_clamp(max_frac, 0.0f, 1.0f);
    float half = width * 0.5f, period = dash_on + dash_off, acc = 0;
    for (int i = 0; i < segs; i++) {
        PbPt a = pts[i], b = pts[(i + 1) % n];
        float seg_len = hypotf(b.x - a.x, b.y - a.y);
        if (seg_len < 1e-4f) continue;
        if (acc >= limit) break;
        if (acc + seg_len > limit) {
            float f = (limit - acc) / seg_len;
            b.x = a.x + (b.x - a.x) * f; b.y = a.y + (b.y - a.y) * f;
            seg_len = limit - acc;
        }
        int x0 = (int)floorf((a.x < b.x ? a.x : b.x) - half - 1.5f), x1 = (int)ceilf((a.x > b.x ? a.x : b.x) + half + 1.5f);
        int y0 = (int)floorf((a.y < b.y ? a.y : b.y) - half - 1.5f), y1 = (int)ceilf((a.y > b.y ? a.y : b.y) + half + 1.5f);
        if (x0 < x_clip_min) x0 = x_clip_min; if (x1 >= g_pw) x1 = g_pw - 1;
        if (y0 < 0) y0 = 0; if (y1 >= g_ph) y1 = g_ph - 1;
        if (y_clip_max > 0 && y1 >= y_clip_max) y1 = y_clip_max - 1;
        float dx = b.x - a.x, dy = b.y - a.y, inv_l2 = 1.0f / (seg_len * seg_len);
        for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
            float px = x + 0.5f, py = y + 0.5f;
            float d = pb_seg_dist(px, py, a, b) - half;
            if (d >= 1.0f) continue;
            float cov = pb_clamp(0.5f - d, 0.0f, 1.0f);
            if (period > 0.0f) {
                float proj = pb_clamp(((px - a.x) * dx + (py - a.y) * dy) * inv_l2, 0.0f, 1.0f);
                float pos = fmodf(acc + proj * seg_len, period);
                if (pos > dash_on) continue;
            }
            put(x, y, col, alpha * cov);
        }
        acc += seg_len;
    }
}
static int pb_pine_poly(PbPt *out, int maxn, float cx, float base, float h, float w, int tiers) {
    float top = base - h;
    float P[8][4];
    for (int i = 0; i < tiers; i++) {
        float t = (float)(i + 1) / tiers, y = top + h * t * 0.92f, hw = w * 0.5f * (0.35f + 0.65f * t);
        P[i][0] = cx + hw; P[i][1] = y; P[i][2] = cx + hw * 0.55f; P[i][3] = y - h * 0.06f;
    }
    int n = 0;
    out[n++] = (PbPt){cx, top};
    PbPt cur = {cx, top};
    for (int i = 0; i < tiers; i++) {
        PbPt tip = {P[i][0], P[i][1]}, c1 = {P[i][0] - (P[i][0] - cx) * 0.25f, P[i][1] - h * 0.08f};
        n = pb_append_quad(out, n, maxn, cur, c1, tip, 4);
        cur = tip;
        if (i < tiers - 1) {
            PbPt in = {P[i][2], P[i][3] + h * 0.02f}, c2 = {(P[i][0] + P[i][2]) * 0.5f, P[i][1] - h * 0.01f};
            n = pb_append_quad(out, n, maxn, cur, c2, in, 3);
            cur = in;
        }
    }
    if (n < maxn) out[n++] = (PbPt){cx + w * 0.05f, base + 30.0f};
    if (n < maxn) out[n++] = (PbPt){cx - w * 0.05f, base + 30.0f};
    cur = out[n - 1];
    for (int i = tiers - 1; i >= 0; i--) {
        float lx = 2 * cx - P[i][0], y = P[i][1], lix = 2 * cx - P[i][2], iy = P[i][3];
        if (i < tiers - 1) {
            PbPt in = {lix, iy + h * 0.02f};
            if (n < maxn) out[n++] = in;
            cur = in;
            PbPt tip = {lx, y}, c2 = {(lx + lix) * 0.5f, y - h * 0.01f};
            n = pb_append_quad(out, n, maxn, cur, c2, tip, 3);
            cur = tip;
        } else {
            PbPt tip = {lx, y};
            if (n < maxn) out[n++] = tip;
            cur = tip;
        }
        PbPt next = i > 0 ? (PbPt){2 * cx - P[i - 1][2], P[i - 1][3] + h * 0.02f} : (PbPt){cx, top};
        PbPt c1 = {lx + (cx - lx) * 0.25f, y - h * 0.08f};
        n = pb_append_quad(out, n, maxn, cur, c1, next, 4);
        cur = next;
    }
    return n;
}
static void pb_draw_leaf(float x, float y, float w, float h, float rot_deg, Rgb col, float alpha, int veined, int x_clip_min) {
    PbPt pts[32]; int n = 0;
    pts[n++] = (PbPt){0, 0};
    n = pb_append_cubic(pts, n, 32, (PbPt){0, 0}, (PbPt){-14, -14}, (PbPt){-16, -34}, (PbPt){0, -50}, 7);
    n = pb_append_cubic(pts, n, 32, (PbPt){0, -50}, (PbPt){16, -34}, (PbPt){14, -14}, (PbPt){0, 0}, 7);
    pb_xform(pts, n, -20.0f, -50.0f, rot_deg, w / 40.0f, h / 50.0f, x, y);
    pb_fill_poly(pts, n, col, alpha, x_clip_min, 0);
    if (veined) {
        PbPt vein[2] = {{0, -4}, {0, -44}};
        pb_xform(vein, 2, -20.0f, -50.0f, rot_deg, w / 40.0f, h / 50.0f, x, y);
        pb_stroke_poly(vein, 2, 0, 1.5f * (w / 40.0f), C_PAPER, alpha * 0.55f, 0, 0, 1.0f, x_clip_min, 0);
    }
}
static void pb_draw_fern(float tx, float ty, float rot_deg, float sc, Rgb col, float alpha, int x_clip_min) {
    PbPt stem[16]; int n = 0;
    stem[n++] = (PbPt){0, 0};
    n = pb_append_cubic(stem, n, 16, (PbPt){0, 0}, (PbPt){2, -40}, (PbPt){0, -80}, (PbPt){-4, -118}, 10);
    pb_xform(stem, n, 0, 0, rot_deg, sc, sc, tx, ty);
    pb_stroke_poly(stem, n, 0, 2.8f * sc, col, alpha, 0, 0, 1.0f, x_clip_min, 0);
    static const float fr[5][6] = {
        {1, -14, -32, -12, 32, -16}, {1, -36, -29, -36, 29, -38}, {0, -58, -24, -59, 24, -60},
        {-1, -80, -19, -81, 18, -82}, {-3, -100, -14, -101, 11, -102}
    };
    for (int i = 0; i < 5; i++) {
        PbPt fl[24], frt[24];
        PbPt o = {fr[i][0], fr[i][1]}, lp = {fr[i][2], fr[i][3]}, rp = {fr[i][4], fr[i][5]};
        int nl = 0, nr = 0;
        fl[nl++] = o;
        nl = pb_append_cubic(fl, nl, 24, o, (PbPt){o.x + (lp.x - o.x) * 0.35f, o.y - 4.5f}, (PbPt){o.x + (lp.x - o.x) * 0.72f, o.y - 4.5f}, lp, 5);
        nl = pb_append_cubic(fl, nl, 24, lp, (PbPt){o.x + (lp.x - o.x) * 0.70f, o.y + 4.5f}, (PbPt){o.x + (lp.x - o.x) * 0.35f, o.y + 4.5f}, o, 5);
        pb_xform(fl, nl, 0, 0, rot_deg, sc, sc, tx, ty);
        pb_fill_poly(fl, nl, col, alpha, x_clip_min, 0);
        frt[nr++] = o;
        nr = pb_append_cubic(frt, nr, 24, o, (PbPt){o.x + (rp.x - o.x) * 0.35f, o.y - 5.5f}, (PbPt){o.x + (rp.x - o.x) * 0.72f, o.y - 5.5f}, rp, 5);
        nr = pb_append_cubic(frt, nr, 24, rp, (PbPt){o.x + (rp.x - o.x) * 0.70f, o.y + 4.0f}, (PbPt){o.x + (rp.x - o.x) * 0.35f, o.y + 4.0f}, o, 5);
        pb_xform(frt, nr, 0, 0, rot_deg, sc, sc, tx, ty);
        pb_fill_poly(frt, nr, col, alpha, x_clip_min, 0);
    }
}
static void pb_draw_curl(float tx, float ty, float rot_deg, float sc, Rgb col, float alpha, int x_clip_min) {
    PbPt c[40]; int n = 0;
    c[n++] = (PbPt){-50, 40};
    n = pb_append_cubic(c, n, 40, (PbPt){-50, 40}, (PbPt){-40, -10}, (PbPt){0, -40}, (PbPt){30, -30}, 10);
    n = pb_append_cubic(c, n, 40, (PbPt){30, -30}, (PbPt){55, -22}, (PbPt){52, 10}, (PbPt){30, 14}, 9);
    n = pb_append_cubic(c, n, 40, (PbPt){30, 14}, (PbPt){14, 17}, (PbPt){6, 2}, (PbPt){16, -6}, 7);
    n = pb_append_cubic(c, n, 40, (PbPt){16, -6}, (PbPt){22, -10}, (PbPt){30, -6}, (PbPt){28, 0}, 5);
    pb_xform(c, n, 0, 0, rot_deg, sc, sc, tx, ty);
    pb_stroke_poly(c, n, 0, 5.8f * sc, col, alpha, 0, 0, 1.0f, x_clip_min, 0);
}
static void pb_draw_vine(float vx, float y0, float y1, float s, uint64_t *rng, int x_clip_min) {
    PbPt vine[128]; int nv = 0;
    float step = 60.0f * s;
    vine[nv++] = (PbPt){vx, y0};
    int k = 0;
    for (float y = y0; y < y1 - 1.0f && nv < 120; y += step, k++) {
        float ny = y + step < y1 ? y + step : y1;
        float sway = (k & 1) ? 12.0f * s : -12.0f * s;
        nv = pb_append_quad(vine, nv, 128, (PbPt){vx, y}, (PbPt){vx + sway, (y + ny) * 0.5f}, (PbPt){vx, ny}, 5);
    }
    pb_stroke_poly(vine, nv, 0, 2.0f * s, C_SAGE, 0.72f, 0, 0, 1.0f, x_clip_min, 0);
    k = 0;
    for (float y = y0 + 24.0f * s; y < y1 - 12.0f * s; y += step, k++) {
        float sgn = (k & 1) ? 1.0f : -1.0f;
        pb_draw_leaf(vx + sgn * 5.0f * s, y, 15.0f * s, 21.0f * s, sgn * 60.0f, k_pb_tints[pb_pick(rng, 7)], 0.85f, 0, x_clip_min);
    }
}
/* Ragged hand-painted ink-brush ribbon (selected row & first-start progress fill) */
static void pb_draw_brush(float bx, float by, float bw, float bh, Rgb col, int dots, uint64_t seed) {
    if (bw < 6.0f || bh < 4.0f) return;
    int x0 = (int)floorf(bx) - 1, x1 = (int)ceilf(bx + bw) + 2;
    int y0 = (int)floorf(by) - 1, y1 = (int)ceilf(by + bh) + 2;
    if (x0 < 0) x0 = 0; if (x1 >= g_pw) x1 = g_pw - 1;
    if (y0 < 0) y0 = 0; if (y1 >= g_ph) y1 = g_ph - 1;
    float s = bh / 44.0f;
    float tail = dots ? 18.0f * s : 8.0f * s;
    float body_w = bw - tail - 4.0f * s;
    if (body_w < 4.0f) body_w = 4.0f;
    float top_off[15], bot_off[15];
    for (int i = 0; i <= 14; i++) { top_off[i] = pb_range(&seed, -1.8f, 2.2f) * s; bot_off[i] = pb_range(&seed, -2.2f, 1.8f) * s; }
    for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
        float lx = x + 0.5f - bx, ly = y + 0.5f - by;
        float disp_x = (pb_fbm(lx * 0.055f, ly * 0.055f, 17, 2) - 0.5f) * 3.8f * s;
        float disp_y = (pb_fbm(lx * 0.055f, ly * 0.055f, 41, 2) - 0.5f) * 3.8f * s;
        float px = lx + disp_x, py = ly + disp_y;
        float u = pb_clamp((px - 4.0f * s) / body_w, 0.0f, 1.0f);
        float fi = u * 14.0f; int idx = (int)fi; if (idx > 13) idx = 13;
        float fr = fi - idx;
        float y_top = bh * 0.10f + top_off[idx] * (1.0f - fr) + top_off[idx + 1] * fr;
        float y_bot = bh * 0.90f + bot_off[idx] * (1.0f - fr) + bot_off[idx + 1] * fr;
        float left_cap = 3.0f * s + fabsf(py - bh * 0.5f) * 0.14f;
        float right_cap = 4.0f * s + body_w + 6.0f * s * (1.0f - pb_clamp(fabsf(py - bh * 0.5f) / (bh * 0.48f), 0.0f, 1.0f));
        float d_in = px - left_cap;
        if (right_cap - px < d_in) d_in = right_cap - px;
        if (py - y_top < d_in) d_in = py - y_top;
        if (y_bot - py < d_in) d_in = y_bot - py;
        float cov = pb_clamp(0.5f + d_in, 0.0f, 1.0f);
        if (cov > 0.0f) put(x, y, col, cov);
    }
    if (dots && bw > 180.0f * s) {
        disc(bx + bw - 7.0f * s, by + bh * 0.50f, 3.4f * s, col, 0);
        disc(bx + bw - 13.5f * s, by + bh * 0.36f, 2.0f * s, col, 0);
    }
}
/* Progressive 7-pine forest + moon drawing (480x400 logical, scaled by sc at ox, oy) */
static void pb_draw_forest(float ox, float oy, float sc, float prog) {
    prog = pb_clamp(prog, 0.0f, 1.0f);
    float mcx = ox + 330.0f * sc, mcy = oy + 120.0f * sc, mr = 54.0f * sc;
    disc(mcx, mcy, mr, C_MOON_BG, 0);
    disc(mcx, mcy, mr, C_MUTE, 1.8f * sc);
    static const float trees[7][3] = {
        {50, 150, 70}, {115, 210, 88}, {185, 175, 76},
        {250, 240, 100}, {320, 190, 80}, {385, 220, 90}, {445, 150, 66}
    };
    const Rgb fills[3] = {C_SAGE, C_TEAL, C_WASH_L};
    int y_ground = (int)floorf(oy + 382.0f * sc);
    uint64_t rng = 21;
    PbPt poly[128];
    for (int k = 0; k < 7; k++) {
        Rgb fcol = fills[pb_pick(&rng, 3)];
        float t0 = (float)k / 7.0f, t1 = (float)(k + 1) / 7.0f;
        int np = pb_pine_poly(poly, 128, ox + trees[k][0] * sc, oy + 380.0f * sc, trees[k][1] * sc, trees[k][2] * sc, 6);
        if (prog >= t1 || prog >= 0.999f) {
            pb_fill_poly(poly, np, fcol, 0.75f, 0, y_ground);
            pb_stroke_poly(poly, np, 1, 1.7f * sc, C_INK, 0.95f, 0, 0, 1.0f, 0, y_ground);
        } else if (prog > t0) {
            float local = (prog - t0) / (t1 - t0);
            pb_stroke_poly(poly, np, 1, 1.4f * sc, C_INK, 0.25f, 3.0f * sc, 7.0f * sc, 1.0f, 0, y_ground);
            pb_stroke_poly(poly, np, 1, 1.8f * sc, C_INK, 0.95f, 0, 0, local, 0, y_ground);
        } else {
            pb_stroke_poly(poly, np, 1, 1.5f * sc, C_INK, 0.35f, 3.0f * sc, 7.0f * sc, 1.0f, 0, y_ground);
        }
    }
    PbPt line[2] = {{ox, oy + 383.0f * sc}, {ox + 480.0f * sc, oy + 383.0f * sc}};
    pb_stroke_poly(line, 2, 0, 1.8f * sc, C_INK, 0.95f, 0, 0, 1.0f, 0, 0);
}

/* ---- GPU sprite bridge (nvn_vk_pcmenu.c) ---- */
#define NOCLIP (-1e9f)
typedef struct {
    int art;                                               /* 0 flat parchment; -1 unused layer, -2 words layer, -3 ground */
    float x, y, w, h, deg, alpha, ann0, ann1;
    float clip_top; int clip_right;
    float clip2_top; int clip2_right;
    float y0, y1;
} PcmSprite;
static PcmSprite *g_emit; static int g_emit_n, g_emit_max, g_gpu;
void *pcmenu_art_pixels(int id, int *w, int *h) {
    if (id != 0) return NULL;
    uint8_t *px = malloc(4);
    if (!px) return NULL;
    px[0] = C_PAPER.b; px[1] = C_PAPER.g; px[2] = C_PAPER.r; px[3] = 255;
    *w = *h = 1;
    return px;
}

/* ---- text ---- */
static int utf8(const char **s) {
    const unsigned char *p = (const unsigned char *)*s;
    int c = *p++;
    if (c >= 0xF0) { c = (c & 7) << 18 | (p[0] & 63) << 12 | (p[1] & 63) << 6 | (p[2] & 63); p += 3; }
    else if (c >= 0xE0) { c = (c & 15) << 12 | (p[0] & 63) << 6 | (p[1] & 63); p += 2; }
    else if (c >= 0xC0) { c = (c & 31) << 6 | (p[0] & 63); p += 1; }
    *s = (const char *)p;
    return c;
}
static float text_w(const stbtt_fontinfo *f, const char *s, float px, float track) {
    float sc = stbtt_ScaleForPixelHeight(f, px), w = 0;
    int prev = 0, adv, lsb;
    while (*s) { int c = utf8(&s); if (prev) w += sc * stbtt_GetCodepointKernAdvance(f, prev, c); stbtt_GetCodepointHMetrics(f, c, &adv, &lsb); w += adv * sc + track; prev = c; }
    return w - (prev ? track : 0);
}
static float text_a(const stbtt_fontinfo *f, float x, int base, const char *s, float px, Rgb col, float track, float alpha) {
    static uint8_t buf[256 * 256];
    float sc = stbtt_ScaleForPixelHeight(f, px);
    int prev = 0, adv, lsb;
    while (*s) {
        int c = utf8(&s), x0, y0, x1, y1;
        if (prev) x += sc * stbtt_GetCodepointKernAdvance(f, prev, c);
        float fx = x - floorf(x);
        stbtt_GetCodepointBitmapBoxSubpixel(f, c, sc, sc, fx, 0, &x0, &y0, &x1, &y1);
        int w = x1 - x0, h = y1 - y0;
        if (w > 0 && h > 0 && w <= 256 && h <= 256) {
            stbtt_MakeCodepointBitmapSubpixel(f, buf, w, h, w, sc, sc, fx, 0, c);
            for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) if (buf[j * w + i]) put((int)floorf(x) + x0 + i, base + y0 + j, col, buf[j * w + i] / 255.0f * alpha);
        }
        stbtt_GetCodepointHMetrics(f, c, &adv, &lsb);
        x += adv * sc + track;
        prev = c;
    }
    return x;
}
static float text(const stbtt_fontinfo *f, float x, int base, const char *s, float px, Rgb col, float track) { return text_a(f, x, base, s, px, col, track, 1); }
static int wrap(const stbtt_fontinfo *f, char lines[][160], int maxl, const char *s, float px, float track, float width) {
    int n = 0;
    while (*s && n < maxl) {
        char line[160] = "";
        const char *best = s;
        for (const char *p = s; ; p++) {
            if (*p == ' ' || !*p) {
                char t[160]; size_t len = (size_t)(p - s) < sizeof t - 1 ? (size_t)(p - s) : sizeof t - 1;
                memcpy(t, s, len); t[len] = 0;
                if (text_w(f, t, px, track) > width && best != s) break;
                memcpy(line, t, len + 1); best = p;
                if (!*p) break;
            }
        }
        snprintf(lines[n++], 160, "%s", line);
        s = *best ? best + 1 : best;
    }
    return n;
}
static const char *pad_name(int b) {
    static const char *const sw[16] = {"A", "B", "X", "Y", "L3", "R3", "L", "R", "ZL", "ZR", "Plus", "Minus", "D-Left", "D-Up", "D-Right", "D-Down"};
    static const char *const face[2][2][4] = {{{"Circle", "Cross", "Triangle", "Square"}, {"Cross", "Circle", "Square", "Triangle"}}, {{"B", "A", "Y", "X"}, {"A", "B", "X", "Y"}}};
    static const char *const ps[6] = {"L1", "R1", "L2", "R2", "Options", "Create"}, *const xb[6] = {"LB", "RB", "LT", "RT", "Menu", "View"};
    if (b < 0 || b >= 16) return "Unbound";
    if (g_fam != 2 && g_fam != 3) return sw[b];
    if (b < 4) return face[g_fam == 3][g_letter][b];
    if (b == 4) return g_fam == 3 ? "LS" : "L3";
    if (b == 5) return g_fam == 3 ? "RS" : "R3";
    if (b >= 6 && b <= 11) return (g_fam == 3 ? xb : ps)[b - 6];
    return sw[b];
}
static const char *val_name(int i) {
    static char buf[64];
    const Row *r = &k_rows[i];
    if (i == g_cap) return r->apply == A_KB_BIND ? "Press a key..." : "Press a button...";
    if (r->apply == A_QUIT && g_quit_ask) return "Press again to quit";
    if ((r->apply == A_KB_RESET || r->apply == A_PAD_RESET) && g_reset_ask) return "Press again to reset";
    if (r->apply == A_KB_BIND) { nnpad_kb_format(nnpad_kb_vk(r->slot), buf, sizeof buf, 0); return buf; }
    if (r->apply == A_PAD_BIND) {
        uint16_t m = nnpad_pad_bind_mask(r->slot);
        if (!m) return "Unbound";
        buf[0] = 0;
        size_t o = 0;
        for (int b = 0; b < 16; b++) if (m & (1u << b)) o += (size_t)snprintf(buf + o, sizeof buf - o, "%s%s", o ? " / " : "", pad_name(b));
        return buf;
    }
    if (g_cur[i] >= 0 && r->apply == A_SCALE && !strcmp(r->key, "resolution_scale") && gfx_options()->handheld) {      /* the names are docked heights; handheld scenes are 720 high (game_shim_eh.c sb_dims) */
        snprintf(buf, sizeof buf, "%dp", (int)(atof(r->val[g_cur[i]]) * 720 + 0.5));
        return buf;
    }
    return g_cur[i] >= 0 ? r->name[g_cur[i]] : g_raw[i];
}
static int row_restart(int i) {
    if (g_cur[i] == g_start[i]) return 0;
    return k_rows[i].apply == A_RESTART || (k_rows[i].apply == A_SCALE && g_open) || ((k_rows[i].apply == A_WINDOW || k_rows[i].apply == A_SIZE) && g_nowin);
}
static float hint_btn(float x, int base, float px, int b, const char *what, Rgb disc_c, Rgb mark_c, Rgb text_c, int draw) {
    float r = px * 0.58f, cx = x + r, cy = base - px * 0.33f, gw;
    if (g_fam == 4) {
        const char *key = b ? "ESC" : "ENT";
        float kpx = px * 0.50f, kw = text_w(&g_f_uib, key, kpx, 1 * px / 20) + px * 0.58f, kh = 2 * r * 0.86f, rr = px * 0.16f;
        gw = kw;
        if (draw) {
            float x0 = x, y0 = cy - kh / 2;
            for (int j = (int)y0 - 1; j <= (int)(y0 + kh) + 1; j++) for (int i = (int)x0 - 1; i <= (int)(x0 + kw) + 1; i++) {
                float dx = fabsf(i + 0.5f - (x0 + kw / 2)) - (kw / 2 - rr), dy = fabsf(j + 0.5f - (y0 + kh / 2)) - (kh / 2 - rr);
                float ox = dx > 0 ? dx : 0, oy = dy > 0 ? dy : 0, in = dx > dy ? dx : dy, d = sqrtf(ox * ox + oy * oy) + (in < 0 ? in : 0) - rr;
                float a = 0.5f - d;
                if (a > 0) put(i, j, disc_c, a > 1 ? 1 : a);
            }
            float lw = text_w(&g_f_uib, key, kpx, 1 * px / 20);
            text(&g_f_uib, x0 + (kw - lw) / 2, (int)(cy + kpx * 0.36f), key, kpx, mark_c, 1 * px / 20);
        }
    } else {
        gw = 2 * r;
        if (draw) {
            disc(cx, cy, r, disc_c, 0);
            if (g_fam == 2) {
                int cross = (b == 0) == (g_letter != 0);
                if (cross) {
                    float L = r * 0.4f, w = px * 0.07f;
                    for (int j = (int)(cy - L - 1); j <= (int)(cy + L + 1); j++) for (int i = (int)(cx - L - 1); i <= (int)(cx + L + 1); i++) {
                        float dx = i + 0.5f - cx, dy = j + 0.5f - cy, u = fabsf(dx + dy) * 0.70710678f, v = fabsf(dx - dy) * 0.70710678f;
                        float d1 = u > w ? u - w : 0, e1 = v > L ? v - L : 0, d2 = v > w ? v - w : 0, e2 = u > L ? u - L : 0;
                        float d = sqrtf(d1 * d1 + e1 * e1); float f = sqrtf(d2 * d2 + e2 * e2); if (f < d) d = f;
                        float a = 1 - d; if (a > 0) put(i, j, mark_c, a > 1 ? 1 : a);
                    }
                } else disc(cx, cy, r * 0.46f, mark_c, px * 0.085f);
            } else {
                const char *letter = pad_name(b);
                float lw = text_w(&g_f_uib, letter, px * 0.72f, 0);
                text(&g_f_uib, cx - lw / 2, (int)(cy + px * 0.26f), letter, px * 0.72f, mark_c, 0);
            }
        }
    }
    if (draw) text(&g_f_head, x + gw + px * 0.38f, base, what, px, text_c, 0.5f * px / 18);
    return gw + px * 0.38f + text_w(&g_f_head, what, px, 0.5f * px / 18);
}
static void alloc_panel(int pw, int ph) {
    if (pw * ph != g_pw * g_ph) { free(g_px); g_px = malloc((size_t)pw * ph * 4); }
    g_pw = pw; g_ph = ph;
}
static float scale_of(int W, int H) { float s = (float)W / 1280.0f < (float)H / 720.0f ? (float)W / 1280.0f : (float)H / 720.0f; return s < 0.45f ? 0.45f : s; }
static float panel_edge(int W, float s) { float e = W - 640.0f * s; return e < 40.0f * s ? 40.0f * s : e; }

/* Render the parchment right-hand book page ground (cached per window size in g_pbg) */
static void draw_page_ground(int W, int H, float s, float edge) {
    int ex = (int)floorf(edge);
    for (int y = 0; y < H; y++) {
        /* Left of spine (visible only in CPU fallback): calm storybook cloth cover */
        Rgb cov = mix(C_COVER0, C_COVER1, (float)y / (H > 1 ? H - 1 : 1));
        for (int x = 0; x < ex && x < W; x++) {
            float g = (pb_hash2(x, y, 5) - 0.5f) * 4.0f;
            uint8_t *p = g_px + ((size_t)y * W + x) * 4;
            p[0] = (uint8_t)pb_clamp(cov.b + g, 0, 255); p[1] = (uint8_t)pb_clamp(cov.g + g, 0, 255);
            p[2] = (uint8_t)pb_clamp(cov.r + g, 0, 255); p[3] = 255;
        }
        /* Right of spine: warm parchment paper + subtle tooth + soft watercolor edge wash */
        for (int x = ex < 0 ? 0 : ex; x < W; x++) {
            float grain = (pb_hash2(x, y, 9) - 0.5f) * 7.0f;
            float r = C_PAPER.r + grain, g = C_PAPER.g + grain * 0.95f, b = C_PAPER.b + grain * 0.85f;
            float n = (pb_fbm(x * 0.011f / s, y * 0.011f / s, 11, 3) - 0.5f) * 34.0f * s;
            float dl = pb_clamp(1.0f - ((float)(x - ex) + n * 0.5f) / (44.0f * s), 0.0f, 1.0f);
            float dr = pb_clamp(1.0f - ((float)(W - 1 - x) - n) / (78.0f * s), 0.0f, 1.0f);
            float dt = pb_clamp(1.0f - ((float)y + n * 0.7f) / (56.0f * s), 0.0f, 1.0f);
            float db = pb_clamp(1.0f - ((float)(H - 1 - y) - n * 0.7f) / (64.0f * s), 0.0f, 1.0f);
            float al = dl * dl * (3.0f - 2.0f * dl) * 0.28f;
            float ar = dr * dr * (3.0f - 2.0f * dr) * 0.48f;
            float at = dt * dt * (3.0f - 2.0f * dt) * 0.40f;
            float ab = db * db * (3.0f - 2.0f * db) * 0.44f;
            if (al > 0) { r = r * (1 - al) + C_WASH_L.r * al; g = g * (1 - al) + C_WASH_L.g * al; b = b * (1 - al) + C_WASH_L.b * al; }
            if (ar > 0) { r = r * (1 - ar) + C_SAGE.r * ar;   g = g * (1 - ar) + C_SAGE.g * ar;   b = b * (1 - ar) + C_SAGE.b * ar; }
            if (at > 0) { r = r * (1 - at) + C_FAIRY.r * at;  g = g * (1 - at) + C_FAIRY.g * at;  b = b * (1 - at) + C_FAIRY.b * at; }
            if (ab > 0) { r = r * (1 - ab) + C_SAGE.r * ab;   g = g * (1 - ab) + C_SAGE.g * ab;   b = b * (1 - ab) + C_SAGE.b * ab; }
            uint8_t *p = g_px + ((size_t)y * W + x) * 4;
            p[0] = (uint8_t)pb_clamp(b, 0, 255); p[1] = (uint8_t)pb_clamp(g, 0, 255); p[2] = (uint8_t)pb_clamp(r, 0, 255); p[3] = 255;
        }
    }
    /* Faint pale pine stand + moon silhouette on the lower right of the page */
    float px0 = edge + (W - edge) * 0.62f;
    disc(px0 + 40.0f * s, 170.0f * s, 56.0f * s, C_MOON_BG, 0);
    const float pines[4][3] = {
        {px0 - 50.0f * s, 360.0f * s, 140.0f * s}, {px0 + 60.0f * s, 450.0f * s, 175.0f * s},
        {px0 + 150.0f * s, 330.0f * s, 130.0f * s}, {px0 - 115.0f * s, 260.0f * s, 100.0f * s}
    };
    PbPt poly[128];
    for (int i = 0; i < 4; i++) {
        int np = pb_pine_poly(poly, 128, pines[i][0], (float)H, pines[i][1], pines[i][2], 6);
        pb_fill_poly(poly, np, C_PINE_BG, 0.44f, ex, 0);
    }
    /* Hand-cut botanical leaves around the right, top-right, and bottom-right margins (clear of header text) */
    uint64_t rng = 13;
    for (int i = 0; i < 56; i++) {
        int side = pb_pick(&rng, 4);
        float t = powf(pb_rng(&rng), 1.9f), lx, ly;
        if (side <= 1) { lx = W - pb_range(&rng, -6.0f, 32.0f) * s; ly = pb_rng(&rng) < 0.5f ? t * H * 0.45f : H - t * H * 0.45f; }
        else if (side == 2) { ly = pb_range(&rng, -12.0f, 14.0f) * s; lx = W - t * (W - edge) * 0.58f; }
        else { ly = H - pb_range(&rng, -8.0f, 24.0f) * s; lx = W - t * (W - edge) * 0.65f; }
        pb_draw_leaf(lx, ly, pb_range(&rng, 18.0f, 34.0f) * s, pb_range(&rng, 24.0f, 44.0f) * s,
                     pb_range(&rng, 0.0f, 360.0f), k_pb_tints[pb_pick(&rng, 7)], pb_range(&rng, 0.48f, 0.80f), pb_rng(&rng) < 0.6f, ex);
    }
    pb_draw_fern(W - 14.0f * s, (float)H, -35.0f, 1.15f * s, C_TEAL, 0.72f, ex);
    pb_draw_fern(W - 14.0f * s, 0.0f, -150.0f, 1.05f * s, C_TEAL, 0.72f, ex);
    pb_draw_curl(W - 44.0f * s, H - 34.0f * s, 0.0f, 0.65f * s, C_FOREST, 0.70f, ex);
    pb_draw_curl(W - 46.0f * s, 42.0f * s, 110.0f, 0.60f * s, C_SAGE, 0.75f, ex);
    /* Crisp spine rule + delicate hand-cut vine running down the page's left edge */
    rect(ex, 0, (int)(2 * s) > 1 ? (int)(2 * s) : 1, H, C_INK, 0.22f);
    pb_draw_vine(edge + 18.0f * s, 72.0f * s, H - 72.0f * s, s * 0.90f, &rng, ex);
}

static void draw_panel_words(int W, int H, float s);
static uint8_t *g_pbg; static int g_pbg_w, g_pbg_h; static unsigned g_pbg_ver = ~0u;
static Layer g_hubs, g_words;
static void draw_panel(int W, int H) {
    float s = scale_of(W, H), edge = panel_edge(W, s);
    alloc_panel(W, H);
    if (!g_px) return;
    g_rect[0] = 0; g_rect[1] = 0; g_rect[2] = W; g_rect[3] = H;
    if (g_pbg && (g_pbg_w != W || g_pbg_h != H)) { free(g_pbg); g_pbg = NULL; }
    if (g_pbg && g_pbg_ver == g_ver) {
        memcpy(g_px, g_pbg, (size_t)W * H * 4);
    } else {
        if (!g_pbg) {
            draw_page_ground(W, H, s, edge);
            g_pbg = malloc((size_t)W * H * 4); g_pbg_w = W; g_pbg_h = H;
            if (g_pbg) memcpy(g_pbg, g_px, (size_t)W * H * 4);
        } else memcpy(g_px, g_pbg, (size_t)W * H * 4);
        layer_clear(&g_hubs); layer_clear(&g_words);
        g_to = &g_words;
        draw_panel_words(W, H, s);
        g_to = NULL;
        g_pbg_ver = g_ver;
    }
    if (g_gpu) return;
    layer_over(&g_words);
}

static void draw_panel_words(int W, int H, float s) {
    int list[NROW], total = page_list(list);
    ensure_visible();
    int vis = total <= PCM_MAX_VIS ? total : PCM_MAX_VIS;
    int nshow = vis;
    float edge = panel_edge(W, s);
    int tx = (int)(edge + 46 * s);
    /* Page kicker, title, and subtitle */
    const char *kick = g_page == 1 ? "PC SETTINGS  \xC2\xB7  KEYBOARD & MOUSE"
                     : g_page == 2 ? "PC SETTINGS  \xC2\xB7  CONTROLLER" : "STORYBOOK";
    text(&g_f_uib, (float)tx, (int)(32 * s), kick, 11.5f * s, C_FOREST, 2.2f * s);
    const char *title = g_page == 1 ? "Keyboard & Mouse" : g_page == 2 ? "Controller Buttons" : "PC Settings";
    text(&g_f_head, (float)tx, (int)(64 * s), title, 28 * s, C_INK, 1.2f * s);
    char sub[128] = "";
    if (g_page == 0) {                                     /* Main: its sections as tabs (the launcher's Settings page), the one shown underlined */
        static const char *const tabs[3] = {"DISPLAY", "GRAPHICS", "CONTROLS"};
        float x = (float)tx, px = 12.5f * s, tr = 2.4f * s;
        g_tab_y[0] = (int)(70 * s); g_tab_y[1] = (int)(95 * s);
        for (int t = 0; t < 3; t++) {
            float w = text_w(&g_f_head, tabs[t], px, tr);
            text(&g_f_head, x, (int)(86 * s), tabs[t], px, t == g_sec ? C_INK : C_INK_SOFT, tr);
            if (t == g_sec) rect((int)x, (int)(91 * s), (int)(w - tr), (int)(2 * s) > 1 ? (int)(2 * s) : 1, C_BRUSH, 1);
            g_tab_x[t][0] = (int)(x - 9 * s); g_tab_x[t][1] = (int)(x + w + 9 * s);
            x += w + 18 * s;
        }
    }
    else {
        const char *del = g_page == 1 ? "Del or right-click empties a box" : "Del or right-click unbinds";     /* a key row keeps its other key */
        if (total > vis) snprintf(sub, sizeof sub, "Showing %d-%d of %d  \xC2\xB7  %s", g_scroll + 1, g_scroll + vis, total, del);
        else snprintf(sub, sizeof sub, "%s  \xC2\xB7  Saved to controllers.ini", del);
    }
    text(&g_f_ui, (float)tx, (int)(84 * s), sub, 13.5f * s, C_INK_SOFT, 0.3f * s);

    /* Clean vertical list of settings rows */
    float band_y = H - 98 * s, top = 98 * s;
    float avail = band_y - 28 * s - top;
    float rowh = nshow > 0 ? avail / nshow : 40 * s;
    if (rowh > 42 * s) rowh = 42 * s;
    float left = edge + 40 * s, width = W - left - 32 * s;
    float rpx = rowh * 0.48f, vpx = rowh * 0.43f;
    if (rpx > 18.5f * s) rpx = 18.5f * s;
    if (vpx > 16.0f * s) vpx = 16.0f * s;
    g_row_h = (int)rowh;
    for (int i = 0; i < NROW; i++) g_row_y[i] = -1;
    int y = (int)top;
    for (int k = 0; k < vis; k++) {
        int i = list[g_scroll + k];
        const Row *r = &k_rows[i];
        g_row_y[i] = y;
        float vspan = 196 * s;
        g_val_x0[i] = (int)(left + width - vspan - 20 * s); g_val_x1[i] = (int)(left + width - 20 * s);
        g_row_x0[i] = (int)left; g_row_x1[i] = (int)(left + width);
        int sel = i == g_sel, cap = i == g_cap, base = y + (int)(rowh * 0.67f);
        float cy = y + rowh * 0.50f;
        if (sel) {
            pb_draw_brush(left - 4 * s, (float)y - 1 * s, width + 10 * s, rowh + 2 * s, cap ? C_CRIMSON : C_BRUSH, 1, 71ULL + (uint64_t)i * 13ULL);
            disc(left + 16 * s, cy, 8.0f * s, C_CREAM, 0);
            const char *m = cap ? "!" : "\xE2\x80\xBA";
            float mw = text_w(&g_f_uib, m, 13 * s, 0);
            text(&g_f_uib, left + 16 * s - mw * 0.5f, (int)(cy + 4.5f * s), m, 13 * s, cap ? C_CRIMSON : C_BRUSH, 0);
        } else {
            hgrad_a((int)(left + 8 * s), y + (int)rowh - 1, (int)(width - 16 * s), 1, C_INK, C_INK, 0.14f, 0.04f);
            disc(left + 16 * s, cy, 6.8f * s, C_RING, 1.8f * s);
        }
        Rgb tc = g_lock_why[i] ? C_MUTE : sel ? C_CREAM : C_INK;
        text(&g_f_head, left + 34 * s, base, r->label, rpx, tc, 0.5f * s);
        const char *v = val_name(i);
        float vx1 = left + width - 22 * s, vx0 = vx1 - vspan, vw = text_w(&g_f_uib, v, vpx, 0);
        g_kb_split[i] = (int)((vx0 + vx1) / 2);
        if (r->apply == A_KB_BIND && !cap) {              /* two boxes: the first key and the second, the chosen one marked on the selected row */
            int packed = nnpad_kb_vk(r->slot);
            for (int c = 0; c < 2; c++) {
                char kl[24]; int vk = packed >> (8 * c) & 0xff;
                if (vk) nnpad_vk_label(vk, kl, sizeof kl); else snprintf(kl, sizeof kl, "-");
                float bx0 = c ? (vx0 + vx1) / 2 : vx0, bx1 = c ? vx1 : (vx0 + vx1) / 2, bpx = vpx, bw = text_w(&g_f_uib, kl, bpx, 0);
                if (bw > bx1 - bx0 - 10 * s && bw > 1) { bpx = vpx * (bx1 - bx0 - 10 * s) / bw; bw = text_w(&g_f_uib, kl, bpx, 0); }
                int on = sel && c == g_kb_col;
                Rgb kc = sel ? C_CREAM : vk ? C_FOREST : C_MUTE;
                text_a(&g_f_uib, (bx0 + bx1) / 2 - bw / 2, base, kl, bpx, kc, 0, !sel || on ? 1.0f : 0.55f);
                if (on) rect((int)((bx0 + bx1) / 2 - 18 * s), base + (int)(4 * s), (int)(36 * s), (int)(2 * s) > 1 ? (int)(2 * s) : 1, C_CREAM, 0.9f);
            }
            if (row_restart(i)) disc(vx0 - 12 * s, cy, 4.2f * s, sel ? C_CREAM : C_CRIMSON, 0);
            y += (int)rowh;
            continue;
        }
        float dvpx = vpx;
        if (vw > vspan - 26 * s && vw > 1) { dvpx = vpx * (vspan - 26 * s) / vw; vw = text_w(&g_f_uib, v, dvpx, 0); }
        Rgb vc = g_lock_why[i] ? C_MUTE : sel ? C_CREAM : (!strcmp(v, "Unbound") ? C_MUTE : C_FOREST);
        text(&g_f_uib, (vx0 + vx1) / 2 - vw / 2, base, v, dvpx, vc, 0);
        int arrows = !g_lock_why[i] && !cap && r->apply != A_KB_BIND && r->apply != A_PAGE_KB && r->apply != A_PAGE_PAD &&
                     r->apply != A_QUIT && r->apply != A_KB_RESET && r->apply != A_PAD_RESET;
        if (arrows) {
            text_a(&g_f_ui, vx0, base, "\xE2\x80\xB9", vpx * 1.25f, sel ? C_CREAM : C_TEAL, 0, sel ? 0.95f : 0.85f);
            text_a(&g_f_ui, vx1 - text_w(&g_f_ui, "\xE2\x80\xBA", vpx * 1.25f, 0), base, "\xE2\x80\xBA", vpx * 1.25f, sel ? C_CREAM : C_TEAL, 0, sel ? 0.95f : 0.85f);
        }
        if (row_restart(i)) disc(vx0 - 12 * s, cy, 4.2f * s, sel ? C_CREAM : C_CRIMSON, 0);
        y += (int)rowh;
    }
    /* Subtle vertical scrollbar on scrollable pages */
    memset(g_sb_r, 0, sizeof g_sb_r);
    if (total > vis) {
        int sx = (int)(W - 18 * s), sy0 = (int)top, sh = (int)(vis * rowh), sw = (int)(4 * s) > 2 ? (int)(4 * s) : 2;
        g_sb_r[0] = (int)(left + width + 6 * s); g_sb_r[1] = sy0; g_sb_r[2] = W - g_sb_r[0]; g_sb_r[3] = sh;      /* clicks: the margin right of the rows, wider than the bar */
        int th = sh * vis / total; if (th < (int)(20 * s)) th = (int)(20 * s);
        int ty0 = sy0 + (sh - th) * g_scroll / (total - vis);
        rect(sx, sy0, sw, sh, C_INK, 0.14f);
        rect(sx, ty0, sw, th, C_FOREST, 0.85f);
    }
    /* State line under the rows */
    char st_txt[160] = "";
    Rgb sc = C_FOREST; int dot = 0;
    if (g_cap >= 0) { snprintf(st_txt, sizeof st_txt, "Waiting for input... (Esc cancels)"); sc = C_CRIMSON; }
    else if (g_status[0]) { snprintf(st_txt, sizeof st_txt, "%s", g_status); sc = C_FOREST; }
    else if (g_lock_why[g_sel] == 1) { snprintf(st_txt, sizeof st_txt, "Set by environment variable %s", k_rows[g_sel].env); sc = C_MUTE; }
    else if (g_lock_why[g_sel] == 3) { snprintf(st_txt, sizeof st_txt, "Borderless and fullscreen use the monitor's size"); sc = C_MUTE; }
    else if (g_lock_why[g_sel] == 2) { snprintf(st_txt, sizeof st_txt, "Set by profile = low in graphics.ini"); sc = C_MUTE; }
    else if (row_restart(g_sel)) { snprintf(st_txt, sizeof st_txt, "Saved; applies %s", k_rows[g_sel].apply == A_SCALE ? "when this panel closes" : "at the next start"); sc = C_INK; dot = 1; }
    else if (g_cur[g_sel] != g_start[g_sel]) { snprintf(st_txt, sizeof st_txt, "Applied and saved"); sc = C_FOREST; }
    if (st_txt[0]) {
        float px = 13.5f * s, w = text_w(&g_f_uib, st_txt, px, 0.3f * s), xr = left + width - 14 * s;
        int sb = (int)(band_y - 10 * s);
        if (dot) disc(xr - w - 12 * s, sb - px * 0.3f, 4.2f * s, C_CRIMSON, 0);
        text(&g_f_uib, xr - w, sb, st_txt, px, sc, 0.3f * s);
    }
    /* Calm parchment help band + running foot with slate-ink circular button hints */
    int ex = (int)floorf(edge);
    rect(ex, (int)band_y, W - ex, (int)(50 * s), C_CREAM, 0.72f);
    hgrad_a(ex + (int)(28 * s), (int)band_y, W - ex - (int)(56 * s), 1, C_SAGE, C_SAGE, 0.75f, 0.25f);
    rect(ex, (int)(band_y + 50 * s), W - ex, H - (int)(band_y + 50 * s), C_PAPER, 0.88f);
    hgrad_a(ex + (int)(28 * s), (int)(band_y + 50 * s), W - ex - (int)(56 * s), 1, C_INK, C_INK, 0.14f, 0.04f);

    const char *help = g_cap >= 0
        ? (k_rows[g_cap].apply == A_KB_BIND ? "Press any key or mouse button to bind it. Press Esc to cancel." : "Press any controller button to bind it. Press Esc to cancel.")
        : k_rows[g_sel].help;
    float bx = left + 4 * s, bw = width - 8 * s, hpx = 15.0f * s;
    char ln[3][160];
    int n = wrap(&g_f_ui, ln, 2, help, hpx, 0.3f * s, bw);
    if (n > 1 && text_w(&g_f_ui, help, 13.5f * s, 0.2f * s) > bw * 1.9f) { hpx = 13.5f * s; n = wrap(&g_f_ui, ln, 2, help, hpx, 0.2f * s, bw); }
    for (int l = 0; l < n; l++)
        text(&g_f_ui, bx, (int)(band_y + (n == 1 ? 26 * s : 17 * s + l * 18 * s) + hpx * 0.32f), ln[l], hpx, C_INK_SOFT, 0.3f * s);

    int fb = (int)(H - 18 * s);
    float fpx = 16.5f * s;
    const char *fl = k_rows[g_sel].apply == A_KB_BIND ? "Del / Right-click: Empty box"
                   : k_rows[g_sel].apply == A_PAD_BIND ? "Del / Right-click: Unbind" : "F1  \xC2\xB7  Start + Select";
    char secs[48];
    if (g_page == 0) { snprintf(secs, sizeof secs, "%s / %s: Section", g_fam == 4 ? "Q" : pad_name(6), g_fam == 4 ? "E" : pad_name(7)); fl = secs; }
    text(&g_f_ui, bx, fb, fl, 13.0f * s, C_MUTE, 0.6f * s);
    const char *act = (k_rows[g_sel].apply == A_KB_BIND || k_rows[g_sel].apply == A_PAD_BIND) ? "Bind"
                    : (k_rows[g_sel].apply == A_PAGE_KB || k_rows[g_sel].apply == A_PAGE_PAD) ? "Open" : "Change";
    const char *close = g_page ? "Back" : "Close";
    float wc = hint_btn(0, fb, fpx, 0, act, C_INK, C_PAPER, C_INK, 0);
    float wb = hint_btn(0, fb, fpx, 1, close, C_INK, C_PAPER, C_INK, 0);
    float x = W - 34 * s - wc - 22 * s - wb;
    hint_btn(x, fb, fpx, 0, act, C_INK, C_PAPER, C_INK, 1);
    x += wc + 22 * s;
    g_close_r[0] = (int)(x - 10 * s); g_close_r[1] = fb - (int)(26 * s); g_close_r[2] = (int)(wb + 20 * s); g_close_r[3] = (int)(38 * s);
    hint_btn(x, fb, fpx, 1, close, C_INK, C_PAPER, C_INK, 1);
}

/* ---- First-start shader preparation screen: full two-page picture-book spread ---- */
static struct { int on, pct, eta, reading; long long done, total; char info[96]; } g_prep;
static uint8_t *g_bg; static int g_bg_w, g_bg_h;
static void draw_prep_ground(int W, int H, float s) {
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        float grain = (pb_hash2(x, y, 9) - 0.5f) * 7.0f;
        float r = C_PAPER.r + grain, g = C_PAPER.g + grain * 0.95f, b = C_PAPER.b + grain * 0.85f;
        float n = (pb_fbm(x * 0.011f / s, y * 0.011f / s, 17, 3) - 0.5f) * 40.0f * s;
        float dl = pb_clamp(1.0f - ((float)x + n) / (86.0f * s), 0.0f, 1.0f);
        float dr = pb_clamp(1.0f - ((float)(W - 1 - x) - n) / (86.0f * s), 0.0f, 1.0f);
        float dt = pb_clamp(1.0f - ((float)y + n * 0.8f) / (60.0f * s), 0.0f, 1.0f);
        float db = pb_clamp(1.0f - ((float)(H - 1 - y) - n * 0.8f) / (68.0f * s), 0.0f, 1.0f);
        float al = dl * dl * (3.0f - 2.0f * dl) * 0.48f, ar = dr * dr * (3.0f - 2.0f * dr) * 0.50f;
        float at = dt * dt * (3.0f - 2.0f * dt) * 0.44f, ab = db * db * (3.0f - 2.0f * db) * 0.46f;
        if (al > 0) { r = r * (1 - al) + C_WASH_L.r * al; g = g * (1 - al) + C_WASH_L.g * al; b = b * (1 - al) + C_WASH_L.b * al; }
        if (ar > 0) { r = r * (1 - ar) + C_SAGE.r * ar;   g = g * (1 - ar) + C_SAGE.g * ar;   b = b * (1 - ar) + C_SAGE.b * ar; }
        if (at > 0) { r = r * (1 - at) + C_FAIRY.r * at;  g = g * (1 - at) + C_FAIRY.g * at;  b = b * (1 - at) + C_FAIRY.b * at; }
        if (ab > 0) { r = r * (1 - ab) + C_SAGE.r * ab;   g = g * (1 - ab) + C_SAGE.g * ab;   b = b * (1 - ab) + C_SAGE.b * ab; }
        uint8_t *p = g_px + ((size_t)y * W + x) * 4;
        p[0] = (uint8_t)pb_clamp(b, 0, 255); p[1] = (uint8_t)pb_clamp(g, 0, 255); p[2] = (uint8_t)pb_clamp(r, 0, 255); p[3] = 255;
    }
    uint64_t rng = 6;
    const int sides[7] = {0, 0, 1, 1, 2, 3, 3};
    for (int i = 0; i < 120; i++) {
        int side = sides[pb_pick(&rng, 7)];
        float t = powf(pb_rng(&rng), 1.6f), lx = 0, ly = 0;
        if (side == 0) { lx = pb_range(&rng, -8.0f, 52.0f) * s; ly = pb_rng(&rng) < 0.5f ? t * H * 0.5f : H - t * H * 0.5f; }
        else if (side == 1) { lx = W - pb_range(&rng, -8.0f, 52.0f) * s; ly = pb_rng(&rng) < 0.5f ? t * H * 0.5f : H - t * H * 0.5f; }
        else if (side == 2) { ly = pb_range(&rng, -8.0f, 34.0f) * s; lx = pb_rng(&rng) < 0.5f ? t * W * 0.5f : W - t * W * 0.5f; }
        else { ly = H - pb_range(&rng, -8.0f, 34.0f) * s; lx = pb_rng(&rng) < 0.5f ? t * W * 0.5f : W - t * W * 0.5f; }
        pb_draw_leaf(lx, ly, pb_range(&rng, 20.0f, 42.0f) * s, pb_range(&rng, 26.0f, 54.0f) * s,
                     pb_range(&rng, 0.0f, 360.0f), k_pb_tints[pb_pick(&rng, 7)], pb_range(&rng, 0.52f, 0.88f), pb_rng(&rng) < 0.6f, 0);
    }
    pb_draw_fern(18.0f * s, (float)H, 35.0f, 1.25f * s, C_TEAL, 0.78f, 0);
    pb_draw_fern(W - 18.0f * s, (float)H, -35.0f, 1.30f * s, C_TEAL, 0.78f, 0);
    pb_draw_fern(18.0f * s, 0.0f, 150.0f, 1.15f * s, C_TEAL, 0.78f, 0);
    pb_draw_fern(W - 18.0f * s, 0.0f, -150.0f, 1.25f * s, C_TEAL, 0.78f, 0);
    pb_draw_curl(W - 50.0f * s, H - 36.0f * s, 0.0f, 0.75f * s, C_FOREST, 0.78f, 0);
    pb_draw_curl(56.0f * s, 64.0f * s, 200.0f, 0.75f * s, C_WASH_L, 0.78f, 0);
    pb_draw_curl(W - 54.0f * s, 48.0f * s, 110.0f, 0.65f * s, C_SAGE, 0.80f, 0);
    pb_draw_curl(50.0f * s, H - 42.0f * s, -30.0f, 0.65f * s, C_TEAL, 0.78f, 0);
    /* Soft central parchment mist keeping the page interior clear of edge leaves */
    for (int y = (int)(54 * s); y < H - (int)(54 * s); y++) {
        float dy = ((float)y - H * 0.5f) / (H * 0.40f);
        for (int x = (int)(74 * s); x < W - (int)(74 * s); x++) {
            float dx = ((float)x - W * 0.5f) / (W * 0.43f);
            float d2 = dx * dx + dy * dy;
            if (d2 < 1.0f) { float m = (1.0f - d2) * (1.0f - d2) * 0.50f; put(x, y, C_PAPER, m); }
        }
    }
    pb_draw_vine(W * 0.484f, 128.0f * s, H - 104.0f * s, s, &rng, 0);
    /* Left-page static header and calm footnote */
    float lx = 104.0f * s;
    text(&g_f_uib, lx, (int)(110 * s), "STORYBOOK  \xC2\xB7  FIRST START", 13 * s, C_FOREST, 2.8f * s);
    text(&g_f_head, lx, (int)(164 * s), "Preparing shaders", 42 * s, C_INK, 1.6f * s);
    text(&g_f_head, lx + 2 * s, (int)(196 * s), "Your copy is being drawn, page by page.", 17 * s, C_INK_SOFT, 0.5f * s);
    text(&g_f_ui, lx, (int)(548 * s), "First start only  \xC2\xB7  closing the window keeps what is done.", 15 * s, C_MUTE, 0.5f * s);
    text(&g_f_ui, 128.0f * s, (int)(H - 64 * s), g_prep.info, 14 * s, C_MUTE, 0.8f * s);
}
static void draw_prep(int W, int H) {
    float s = scale_of(W, H);
    alloc_panel(W, H);
    if (!g_px) return;
    g_rect[0] = 0; g_rect[1] = 0; g_rect[2] = W; g_rect[3] = H;
    if (g_bg && (g_bg_w != W || g_bg_h != H)) { free(g_bg); g_bg = NULL; }
    if (!g_bg) {
        draw_prep_ground(W, H, s);
        g_bg = malloc((size_t)W * H * 4); g_bg_w = W; g_bg_h = H;
        if (g_bg) memcpy(g_bg, g_px, (size_t)W * H * 4);
        layer_clear(&g_hubs);
    } else memcpy(g_px, g_bg, (size_t)W * H * 4);
    /* Right page: progressive 7-pine forest + moon drawing and big percentage readout */
    float fsc = s * 0.92f;
    float fx = W * 0.535f, fy = 86.0f * s;
    pb_draw_forest(fx, fy, fsc, g_prep.pct / 100.0f);
    char t[96];
    snprintf(t, sizeof t, "%d%%", g_prep.pct);
    float rx = fx + 14.0f * s;
    int rbase = (int)(fy + 400.0f * fsc + 66.0f * s);
    float endx = text(&g_f_head, rx, rbase, t, 58 * s, C_INK, 1.5f * s);
    text(&g_f_head, endx + 14 * s, rbase - (int)(4 * s), g_prep.reading ? "READING" : "SHADERS", 18 * s, C_FOREST, 2.8f * s);
    /* Left page: stage count, ETA, and ragged-brush progress ribbon */
    float lx = 100.0f * s, barw = W * 0.484f - lx - 56.0f * s;
    if (g_prep.reading) snprintf(t, sizeof t, "Reading the game data");
    else snprintf(t, sizeof t, "%lld of about %lld stages", g_prep.done, g_prep.total);
    text(&g_f_head, lx, (int)(320 * s), t, 22 * s, C_INK, 0.8f * s);
    if (g_prep.eta >= 0) snprintf(t, sizeof t, "About %d:%02d remaining", g_prep.eta / 60, g_prep.eta % 60);
    else snprintf(t, sizeof t, "Estimating time remaining");
    text(&g_f_ui, lx, (int)(352 * s), t, 17 * s, C_INK_SOFT, 0.3f * s);
    rect((int)lx, (int)(392 * s), (int)barw, (int)(12 * s), C_SAGE, 0.35f);
    float f = pb_clamp(g_prep.pct / 100.0f, 0.0f, 1.0f);
    if (f > 0.01f) pb_draw_brush(lx - 2 * s, 386 * s, barw * f + 6 * s, 24 * s, C_BRUSH, 0, 101ULL);
}
void pcmenu_prep_show(int pct, long long done, long long total, int eta, int reading, const char *info) {
    AcquireSRWLockExclusive(&g_lock);
    if (!g_inited && fonts_init()) menu_init();
    if (!g_prep.on || g_prep.pct != pct || g_prep.done != done || g_prep.total != total || g_prep.eta != eta || g_prep.reading != reading) g_ver++;
    g_prep.on = 1; g_prep.pct = pct; g_prep.done = done; g_prep.total = total; g_prep.eta = eta; g_prep.reading = reading;
    snprintf(g_prep.info, sizeof g_prep.info, "%s", info ? info : "");
    ReleaseSRWLockExclusive(&g_lock);
}
void pcmenu_prep_hide(void) {
    AcquireSRWLockExclusive(&g_lock);
    g_prep.on = 0; g_ver++;
    free(g_bg); g_bg = NULL; layer_free(&g_hubs);
    ReleaseSRWLockExclusive(&g_lock);
}

/* The performance overlay (frame_time_overlay = on): display.c's last second at the top right, over the running game
 * (the renderer's kind 2, copied as drawn). Drawn again only when its text changed. */
static char g_perf[32];
void pcmenu_perf(int fps, double ms) {
    char t[sizeof g_perf];
    snprintf(t, sizeof t, "%d fps  %.1f ms", fps, ms);
    AcquireSRWLockExclusive(&g_lock);
    if (strcmp(t, g_perf) && (g_f_head.data || fonts_init())) { if (!g_inited) menu_init(); strcpy(g_perf, t); g_ver++; }
    ReleaseSRWLockExclusive(&g_lock);
}
static int perf_on(void) { return g_perf[0] && gfx_options()->overlay; }
static void draw_perf(int W, int H) {
    float s = scale_of(W, H), px = 17 * s;
    int pad = (int)(8 * s), w = (int)ceilf(text_w(&g_f_head, g_perf, px, 0)) + 2 * pad, h = (int)(26 * s);
    alloc_panel(w, h);
    if (!g_px) return;
    g_rect[0] = W - w - pad; g_rect[1] = pad; g_rect[2] = w; g_rect[3] = h;
    rect(0, 0, w, h, C_PAPER, 1.0f);                        /* opaque: a reused buffer holds old digits */
    text(&g_f_head, (float)pad, (int)(h * 0.72f), g_perf, px, C_INK, 0);
}

/* render thread (nvn_vk_pcmenu.c): the panel (or the performance overlay) for this window size, drawn again when something changed */
int pcmenu_is_open(void) { return g_open != 0; }
int pcmenu_kind(void) { return g_open ? 1 : g_prep.on ? 3 : perf_on() ? 2 : 0; }      /* the menu, the first-start screen, the performance overlay */
int pcmenu_settled(void) { return pcmenu_kind() != 1 || (!g_close_at && GetTickCount64() - g_open_at >= 1000); }
int pcmenu_visible(void) { return pcmenu_kind() != 0; }
int pcmenu_panel_size(int W, int H, int r[4], unsigned *gen) {
    static int drawn_kind = -1;
    AcquireSRWLockExclusive(&g_lock);
    int kind = pcmenu_kind();
    if (!kind) { ReleaseSRWLockExclusive(&g_lock); return 0; }
    if (g_drawn_ver != g_ver || g_for_w != W || g_for_h != H || drawn_kind != kind) {
        if (kind == 1) draw_panel(W, H); else if (kind == 2) draw_perf(W, H); else draw_prep(W, H);
        g_drawn_ver = g_ver; g_for_w = W; g_for_h = H; drawn_kind = kind; g_gen++;
    }
    memcpy(r, g_rect, sizeof g_rect); *gen = g_gen;
    int ok = g_px != NULL ? kind : 0;
    ReleaseSRWLockExclusive(&g_lock);
    return ok;
}
void pcmenu_panel_read(void *dst, int w, int h) {
    AcquireSRWLockExclusive(&g_lock);
    if (g_px && w == g_pw && h == g_ph) memcpy(dst, g_px, (size_t)w * h * 4);
    ReleaseSRWLockExclusive(&g_lock);
}
int pcmenu_take_work(void) { InterlockedExchange(&g_job, 0); return (int)InterlockedExchange(&g_work, 0); }
void pcmenu_gpu(int on) {
    AcquireSRWLockExclusive(&g_lock);
    if (g_gpu != (on != 0)) { g_gpu = on != 0; g_drawn_ver = ~0u; free(g_pbg); g_pbg = NULL; }
    ReleaseSRWLockExclusive(&g_lock);
}
static float ease_out(float t) { if (t <= 0) return 0; if (t >= 1) return 1; float u = 1 - t; return 1 - u * u * u; }
static void emit(int art, float x, float y, float w, float h, float alpha, float clip_top, int clip_right, float clip2_top, int clip2_right, float y0, float y1) {
    if (g_emit_n >= g_emit_max || alpha <= 0) return;
    PcmSprite e = {art, x, y, w, h, 0, alpha, 0, 0, clip_top, clip_right, clip2_top, clip2_right, y0, y1};
    g_emit[g_emit_n++] = e;
}
int pcmenu_gpu_scene(int W, int H, PcmSprite *out, int max, int *over_game) {
    int kind = pcmenu_kind(), can = *over_game;
    *over_game = 0;
    if (kind != 1 && kind != 3) return 0;
    AcquireSRWLockExclusive(&g_lock);
    float s = scale_of(W, H);
    ULONGLONG now = GetTickCount64();
    g_emit = out; g_emit_n = 0; g_emit_max = max;
    if (kind == 1) {
        float edge = panel_edge(W, s), fw = (float)W, fh = (float)H;
        if (!can) {
            emit(-2, 0, 0, fw, fh, 1, NOCLIP, 0, NOCLIP, 0, 0, 0);
        } else {
            *over_game = 1;
            float open = g_close_at ? 1 - ease_out((float)(now - g_close_at) / PCM_CLOSE_MS) : ease_out((float)(now - g_open_at) / PCM_OPEN_MS);
            float dx = (1 - open) * (fw - edge), ex = edge + dx;
            emit(-3, dx, 0, fw, fh, 1, ex, 1, NOCLIP, 0, 0, 0);
            if (open >= 1 && !g_close_at) emit(-2, 0, 0, fw, fh, 1, edge, 1, NOCLIP, 0, 0, 0);
            else {
                float rows_top = fh, rows_bot = 0;
                int k = 0, nshow = 0;
                for (int i = 0; i < NROW; i++) nshow += g_row_y[i] >= 0;
                float stag = nshow > 1 ? (0.18f / (nshow - 1) < 0.035f ? 0.18f / (nshow - 1) : 0.035f) : 0;
                for (int i = 0; i < NROW; i++) {
                    if (g_row_y[i] < 0) continue;
                    float y0 = (float)g_row_y[i], y1 = y0 + g_row_h;
                    if (y0 < rows_top) rows_top = y0; if (y1 > rows_bot) rows_bot = y1;
                    float p = g_close_at ? open : ease_out(((float)(now - g_open_at) / 1000 - 0.05f - k * stag) / 0.22f), sh = (1 - p) * 48 * s;
                    emit(-2, dx + sh, 0, fw, fh, p, ex, 1, NOCLIP, 0, y0, y1);
                    k++;
                }
                if (rows_top > rows_bot) emit(-2, dx, 0, fw, fh, 1, ex, 1, NOCLIP, 0, 0, 0);
                else { emit(-2, dx, 0, fw, fh, 1, ex, 1, NOCLIP, 0, 0, rows_top); emit(-2, dx, 0, fw, fh, 1, ex, 1, NOCLIP, 0, rows_bot, fh); }
            }
        }
    }
    int n = g_emit_n;
    g_emit = NULL; g_emit_n = g_emit_max = 0;
    ReleaseSRWLockExclusive(&g_lock);
    return n;
}
int pcmenu_layer_read(int which, void *dst, int w, int h) {
    const Layer *l = which == 1 ? &g_hubs : which == 2 ? &g_words : NULL;
    int ok = 0;
    AcquireSRWLockExclusive(&g_lock);
    if (l && l->px && w == g_pw && h == g_ph && l->n == w * h && l->x1 > l->x0) { memcpy(dst, l->px, (size_t)w * h * 4); ok = 1; }
    ReleaseSRWLockExclusive(&g_lock);
    return ok;
}

/* ---------------------------------------------------------------- changes */
static void add_work(LONG bit) { LONG o; do o = g_work; while (InterlockedCompareExchange(&g_work, o | bit, o) != o); }
static void set_value(int i, int k) {                    /* value k of row i: written, and applied where it can be */
    const Row *r = &k_rows[i];
    if (g_lock_why[i] || k < 0 || k >= row_count(i) || k == g_cur[i]) return;
    if (r->apply == A_PAGE_KB || r->apply == A_PAGE_PAD || r->apply == A_QUIT || r->apply == A_KB_BIND || r->apply == A_KB_RESET || r->apply == A_PAD_RESET) return;
    if (r->apply == A_PAD_BIND) {
        int phys = k - 1;                                  /* 0 -> -1 (Unbound), 1..16 -> Pro button 0..15 */
        if (nnpad_pad_bind(r->slot, phys, phys >= 0)) {
            controls_sync();
            snprintf(g_status, sizeof g_status, "%s -> %s (saved)", r->label, phys < 0 ? "Unbound" : pad_name(phys));
            printf("pcmenu: controller %s = %s\n", nnpad_pro_name(r->slot), phys < 0 ? "none" : nnpad_pro_name(phys));
        }
        return;
    }
    int ok;
    if (r->apply == A_SIZE) { char w[16], h[16]; sscanf(r->val[k], "%15[0-9]x%15[0-9]", w, h); ok = gfx_option_set("width", w) && gfx_option_set("height", h); }
    else if (r->apply == A_PROMPTS) { ok = nnpad_prompts_set(r->val[k]); g_fam = nnpad_button_prompts(); g_letter = nnpad_prompts_by_letter(); }      /* the hints and the bind names follow */
    else if (r->apply == A_LAYOUT) { ok = nnpad_layout_set(r->val[k]); g_letter = nnpad_prompts_by_letter(); }
    else if (r->apply == A_DEADZONE) ok = nnpad_deadzone_set(r->val[k]);
    else if (r->apply == A_MCAM) ok = nnpad_mouse_cam_set(r->val[k]);
    else if (r->apply == A_MSENS) ok = nnpad_mouse_sens_set(r->val[k]);
    else if (r->apply == A_MINV) ok = nnpad_mouse_inv_set(r->val[k]);
    else ok = gfx_option_set(r->key, r->val[k]);
    if (!ok) return;
    g_cur[i] = k;
    switch (r->apply) {
    case A_CUT: game_cutscene_fps = atoi(r->val[k]) == 60 ? 60 : 30; break;
    case A_VSYNC: display_vsync_apply(); add_work(2); break;
    case A_WINDOW: if (g_lock_why[i + 1] != 1) g_lock_why[i + 1] = k ? 3 : 0;      /* the size row below: borderless and fullscreen take the monitor's */
        /* fallthrough */
    case A_SIZE: if (!display_window_apply()) g_nowin = 1; break;
    case A_SCALE: if (!g_open) add_work(4); break;         /* (the panel: when it closes) */
    default: break;
    }
    printf("pcmenu: %s = %s (%s)\n", r->key, r->val[k], !row_restart(i) ? "applied" : r->apply == A_SCALE ? "applies when the panel closes" : "applies at the next start");
}
/* a value's first two numbers (1.4; 1366x768; 16:10); 0 when it starts with none (auto, game) */
static int numbers2(const char *s, double *a, double *b) {
    char *e; *a = strtod(s, &e); *b = e != s && *e ? strtod(e + 1, NULL) : 0;
    return e != s;
}
static int before2(double a0, double a1, double b0, double b1) { return a0 < b0 || (a0 == b0 && a1 < b1); }
/* from a value not in the list (another version's, or the file edited by hand): the nearest one that way by its numbers
 * (1.4 -> 1.2 or 1.6, 16:10 -> 16:9 on the left); none that way: the ends when round (wrap), else -1 (stays) */
static int nearest(int i, int dir, int wrap) {
    double v0, v1, o0, o1, b0 = 0, b1 = 0;
    int n = row_count(i), best = -1, num = numbers2(g_raw[i], &v0, &v1), any = 0;      /* any: a row of numbers */
    for (int k = 0; k < n && num && k_rows[i].apply != A_PAD_BIND; k++) {
        if (!numbers2(k_rows[i].val[k], &o0, &o1)) continue;
        any = 1;
        if ((dir > 0 ? before2(v0, v1, o0, o1) : before2(o0, o1, v0, v1)) &&
            (best < 0 || (dir > 0 ? before2(o0, o1, b0, b1) : before2(b0, b1, o0, o1)))) { best = k; b0 = o0; b1 = o1; }
    }
    return best >= 0 ? best : wrap || !any ? (dir > 0 ? 0 : n - 1) : -1;
}
static void change(int i, int dir, int wrap) {             /* wrap 0 (left / right): stops at the ends; 1 (A, a click): round */
    int n = row_count(i);
    if (n <= 0) return;
    if (k_rows[i].apply == A_PAD_BIND) wrap = 1;
    set_value(i, g_cur[i] < 0 ? nearest(i, dir, wrap) : wrap ? (g_cur[i] + dir + n) % n : g_cur[i] + dir);
}
static int unbind_row(int i) {                             /* clears a keyboard or controller binding to none */
    const Row *r = &k_rows[i];
    if (r->apply == A_KB_BIND) {                           /* the chosen box only; a second key left alone moves up */
        if (nnpad_kb_bind_col(r->slot, g_kb_col, 0)) {
            char now[40]; nnpad_kb_format(nnpad_kb_vk(r->slot), now, sizeof now, 0);
            snprintf(g_status, sizeof g_status, "%s: %s (saved)", r->label, now);
            printf("pcmenu: keyboard %s box %d emptied\n", nnpad_kb_key_name(r->slot), g_kb_col + 1);
            return 1;
        }
    } else if (r->apply == A_PAD_BIND) {
        if (nnpad_pad_bind(r->slot, -1, 0)) {
            controls_sync();
            snprintf(g_status, sizeof g_status, "%s unbound (saved)", r->label);
            printf("pcmenu: controller %s = none\n", nnpad_pro_name(r->slot));
            return 1;
        }
    }
    return 0;
}
static int activate(int i, int dir) {                      /* A or a click on a row; 1 = it took the press and the row's value is not what changes */
    const Row *r = &k_rows[i];
    if (r->apply == A_QUIT) {
        if (!g_quit_ask) { g_quit_ask = 1; return 1; }
        printf("pcmenu: Quit to desktop chosen\n");
        display_quit();                                    /* the window thread sets g_display_close: this panel closes, and nn::oe decides as for the window */
        return 1;
    }
    if (r->apply == A_PAGE_KB) { page_switch(1, -1); return 1; }
    if (r->apply == A_PAGE_PAD) { page_switch(2, -1); return 1; }
    if (r->apply == A_KB_BIND || r->apply == A_PAD_BIND) {
        g_cap = i; g_cap_t = GetTickCount64(); g_cap_armed = 0; g_status[0] = 0; g_cap_col = g_kb_col;
        return 1;
    }
    if (r->apply == A_KB_RESET) {
        if (!g_reset_ask) { g_reset_ask = 1; return 1; }
        g_reset_ask = 0;
        if (nnpad_kb_reset()) {
            controls_sync();
            snprintf(g_status, sizeof g_status, "Keyboard & mouse defaults restored");
            printf("pcmenu: keyboard defaults restored\n");
        }
        return 1;
    }
    if (r->apply == A_PAD_RESET) {
        if (!g_reset_ask) { g_reset_ask = 1; return 1; }
        g_reset_ask = 0;
        if (nnpad_pad_reset()) {
            controls_sync();
            snprintf(g_status, sizeof g_status, "Controller defaults restored");
            printf("pcmenu: controller defaults restored\n");
        }
        return 1;
    }
    change(i, dir, 1);
    return 0;
}

/* ---------------------------------------------------------------- the menu's thread */
static int g_log = -1;
static void mouse_at(int *x, int *y, int *down, int *rdown) {          /* window pixels; -1 = not over the window */
    *x = *y = -1;
    *down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    if (rdown) *rdown = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
#ifdef _WIN32
    POINT p; HWND h = GetForegroundWindow(); DWORD pid = 0;
    if (h) GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId()) { *down = 0; if (rdown) *rdown = 0; return; }       /* another program in front: its pointer and clicks are not ours (as nnhid.c's keyboard_ours) */
    if (GetCursorPos(&p) && ScreenToClient(h, &p)) { *x = p.x; *y = p.y; }
#else
    { extern int display_mouse_pixels(int *x, int *y); display_mouse_pixels(x, y); }
#endif
}
static DWORD WINAPI menu_thread(LPVOID arg) {
    (void)arg;
    int prev_dir = 0, prev_sec = 1, prev_ok = 1, prev_back = 1, prev_click = 1, prev_rclick = 1, prev_unbind = 1, cap_release = 0, rep_at = 0, mx0 = -2, my0 = -2, prev_hdr = nvn_vk_hdr_on();
    ULONGLONG t_dir = 0;
    float sens; int inv;
    display_mouse_want(0);                                 /* the cursor back for the menu (the mouse camera lets it go) */
    display_mouse_wheel_take();                            /* (what the wheel did in the game is not the menu's) */
    while (g_open && !g_display_close) {
        uint64_t b; int lx, ly, mx, my, md, mrd = 0, wheel = display_mouse_wheel_take();
        nnhid_menu_read(&b, &lx, &ly);
        enum { BA = 1 << 0, BB = 1 << 1, BX = 1 << 2, BL = 1 << 6, BR = 1 << 7, BPLUS = 1 << 10, BMINUS = 1 << 11, BLEFT = 1 << 12, BUP = 1 << 13, BRIGHT = 1 << 14, BDOWN = 1 << 15 };
        int up = (b & BUP) || ly > 16000 || nnhid_menu_key(VK_UP), down = (b & BDOWN) || ly < -16000 || nnhid_menu_key(VK_DOWN);
        int left = (b & BLEFT) || lx < -16000 || nnhid_menu_key(VK_LEFT), right = (b & BRIGHT) || lx > 16000 || nnhid_menu_key(VK_RIGHT);
        int ok = (b & BA) || nnhid_menu_key(VK_RETURN) || nnhid_menu_key(VK_SPACE);
        int back = (b & BB) || nnhid_menu_key(VK_ESCAPE) || nnhid_menu_key(VK_BACK) || nnhid_menu_key(VK_F1) || (b & (BPLUS | BMINUS)) == (BPLUS | BMINUS);
        int unbind = nnhid_menu_key(VK_DELETE) || ((b & BX) && (k_rows[g_sel].apply == A_KB_BIND || k_rows[g_sel].apply == A_PAD_BIND));
        int dir = up ? 1 : down ? 2 : left ? 3 : right ? 4 : 0;
        int sec = (b & BL) || nnhid_menu_key('Q') ? -1 : (b & BR) || nnhid_menu_key('E') ? 1 : 0;      /* Main's sections: the shoulders, Q and E (the launcher's) */
        ULONGLONG now = GetTickCount64();
        mouse_at(&mx, &my, &md, &mrd);
        if (g_cap >= 0) {
            int esc = nnhid_menu_key(VK_ESCAPE) || nnhid_menu_key(VK_F1);
            if (k_rows[g_cap].apply == A_KB_BIND) {
                int vk = nnhid_menu_scan_vk();
                uint32_t pad = nnhid_menu_pad();
                g_cap_armed |= (!vk && !esc && !pad && !md && !mrd);
                if (esc || now - g_cap_t > 8000 || (g_cap_armed && vk)) {
                    AcquireSRWLockExclusive(&g_lock);
                    if (!esc && vk && g_cap_armed) {
                        int slot = k_rows[g_cap].slot;
                        if (nnpad_kb_bind_col(slot, g_cap_col, vk)) {
                            char lbl[24]; nnpad_vk_label(vk, lbl, sizeof lbl);
                            snprintf(g_status, sizeof g_status, "%s -> %s (saved)", k_rows[g_cap].label, lbl);
                            printf("pcmenu: keyboard %s = %s\n", nnpad_kb_key_name(slot), lbl);
                        }
                    } else {
                        snprintf(g_status, sizeof g_status, "Cancelled");
                    }
                    g_cap = -1; cap_release = 1; g_ver++;
                    ReleaseSRWLockExclusive(&g_lock);
                }
            } else {
                uint32_t p = nnhid_menu_pad();
                g_cap_armed |= (!p && !esc && !md);
                if (esc || now - g_cap_t > 8000 || (g_cap_armed && p)) {
                    AcquireSRWLockExclusive(&g_lock);
                    if (!esc && p && g_cap_armed) {
                        int k = 0; while (!(p >> k & 1)) k++;
                        set_value(g_cap, k + 1);
                    } else {
                        snprintf(g_status, sizeof g_status, "Cancelled");
                    }
                    g_cap = -1; cap_release = 1; g_ver++;
                    ReleaseSRWLockExclusive(&g_lock);
                }
            }
            dir = 0; ok = back = unbind = sec = wheel = 0;
            prev_ok = prev_back = prev_click = prev_rclick = prev_unbind = 1;
        } else if (cap_release) {                          /* wait until the key / button just bound is released before resuming menu navigation */
            if (!nnhid_menu_scan_vk() && !nnhid_menu_pad() && !nnhid_menu_key(VK_ESCAPE) && !md && !mrd) cap_release = 0;
            dir = 0; ok = back = unbind = sec = 0;
            prev_ok = prev_back = prev_click = prev_rclick = prev_unbind = 1;
        }
        int step = dir && (dir != prev_dir || (rep_at && now >= t_dir + (ULONGLONG)rep_at));
        if (dir != prev_dir) { t_dir = now; rep_at = 380; } else if (step) { t_dir = now; rep_at = 90; }
        prev_dir = dir;
        AcquireSRWLockExclusive(&g_lock);
        int was_sel = g_sel, was_cur[NROW], was_page = g_page, was_scroll = g_scroll, was_col = g_kb_col;
        memcpy(was_cur, g_cur, sizeof g_cur);
        if (step && (dir == 1 || dir == 2)) {
            int list[NROW], total = page_list(list), pos = 0;
            for (int k = 0; k < total; k++) if (list[k] == g_sel) { pos = k; break; }
            if (total > 0) g_sel = list[(pos + (dir == 1 ? total - 1 : 1)) % total];
            ensure_visible();
        }
        if (wheel) {                                       /* the wheel: a row a notch, stopping at the ends */
            int list[NROW], total = page_list(list), pos = 0;
            for (int k = 0; k < total; k++) if (list[k] == g_sel) { pos = k; break; }
            pos -= wheel;
            if (total > 0) { g_sel = list[pos < 0 ? 0 : pos >= total ? total - 1 : pos]; ensure_visible(); }
        }
        if (step && (dir == 3 || dir == 4) && k_rows[g_sel].apply == A_KB_BIND) g_kb_col = dir == 4;      /* a key row: which of its two boxes */
        else if (step && (dir == 3 || dir == 4)) change(g_sel, dir == 3 ? -1 : 1, 0);
        if (sec && sec != prev_sec && g_page == 0) { sec_go(g_sec + sec); g_ver++; }
        prev_sec = sec;
        if (ok && !prev_ok) { activate(g_sel, 1); g_ver++; }
        if (unbind && !prev_unbind && unbind_row(g_sel)) g_ver++;
        int px = mx - g_rect[0], py = my - g_rect[1], click = md && !prev_click, rclick = mrd && !prev_rclick;
        if (g_cap < 0 && mx >= 0 && (mx != mx0 || my != my0 || click || rclick) && px >= 0 && px < g_pw && py >= 0 && py < g_ph) {      /* the mouse: hover chooses, a click changes */
            for (int i = 0; i < NROW; i++)                 /* a row's own span: the panel covers the window, its rows step down the diagonal */
                if (g_row_y[i] >= 0 && py >= g_row_y[i] && py < g_row_y[i] + g_row_h && px >= g_row_x0[i] && px < g_row_x1[i]) {
                    g_sel = i;
                    if (k_rows[i].apply == A_KB_BIND && px >= g_val_x0[i]) g_kb_col = px >= g_kb_split[i];
                    if (rclick && unbind_row(i)) { g_ver++; break; }
                    if (click && px >= g_val_x0[i] - g_row_h) {
                        const Row *r = &k_rows[i];
                        if (r->apply == A_PAD_BIND && (px < g_val_x0[i] + g_row_h || px > g_val_x1[i] - g_row_h))
                            change(i, px < g_val_x0[i] + g_row_h ? -1 : 1, 1);
                        else
                            activate(i, px < g_val_x0[i] + g_row_h ? -1 : 1);
                        g_ver++; break;
                    }
                }
            for (int t = 0; t < 3 && click && g_page == 0; t++)
                if (py >= g_tab_y[0] && py < g_tab_y[1] && px >= g_tab_x[t][0] && px < g_tab_x[t][1]) { sec_go(t); g_ver++; break; }
            if (md && g_sb_r[2] > 0 && px >= g_sb_r[0] && px < g_sb_r[0] + g_sb_r[2] && py >= g_sb_r[1] && py < g_sb_r[1] + g_sb_r[3]) {
                int list[NROW], total = page_list(list), want = (py - g_sb_r[1]) * total / g_sb_r[3];      /* a click or drag on the scrollbar chooses the row at that height */
                if (total > 0) { g_sel = list[want < total ? want : total - 1]; ensure_visible(); }
            }
            if (click && px >= g_close_r[0] && px < g_close_r[0] + g_close_r[2] && py >= g_close_r[1] && py < g_close_r[1] + g_close_r[3]) back = 1, prev_back = 0;
        }
        mx0 = mx; my0 = my;
        if (g_sel != was_sel) { g_quit_ask = 0; g_reset_ask = 0; g_status[0] = 0; }      /* moved to another row: clear confirm / transient note */
        int cur_hdr = nvn_vk_hdr_on();
        if (cur_hdr != prev_hdr) {
            prev_hdr = cur_hdr;
            while (!row_on(g_sel) && g_sel > 0) g_sel--;
            g_ver++;
        }
        if (g_sel != was_sel || g_page != was_page || g_scroll != was_scroll || g_kb_col != was_col || memcmp(was_cur, g_cur, sizeof g_cur)) g_ver++;
        ReleaseSRWLockExclusive(&g_lock);
        if (g_log && (step || (ok && !prev_ok) || (back && !prev_back) || click)) printf("pcmenu: input: %s%s%s%s -> row %d (%s)\n", step ? (dir == 1 ? "up " : dir == 2 ? "down " : dir == 3 ? "left " : "right ") : "", ok && !prev_ok ? "A " : "", back && !prev_back ? "B " : "", click ? "click " : "", g_sel, k_rows[g_sel].key);
        prev_ok = ok; prev_click = md; prev_rclick = mrd; prev_unbind = unbind;
        if (back && !prev_back && !g_close_at) {
            if (g_page != 0) {
                AcquireSRWLockExclusive(&g_lock);
                page_switch(0, g_page0_sel); g_ver++;
                ReleaseSRWLockExclusive(&g_lock);
            } else {
                g_close_at = now; g_ver++;                /* the closing plays (PCM_CLOSE_MS); the game goes on after it */
            }
        }
        prev_back = back;
        if (g_close_at && (now - g_close_at >= PCM_CLOSE_MS || !g_gpu)) break;
        if (!InterlockedExchange(&g_job, 1) && !nvn_front_post_pcmenu()) InterlockedExchange(&g_job, 0);
        Sleep(16);
    }
    InterlockedExchange(&g_release, 0xff);                 /* each player reads an idle pad until it has let go of everything */
    AcquireSRWLockExclusive(&g_lock);
    for (int i = 0; i < NROW; i++) if (k_rows[i].apply == A_SCALE) g_start[i] = g_cur[i];
    InterlockedExchange(&g_open, 0);
    ReleaseSRWLockExclusive(&g_lock);
    if (!g_display_close) { add_work(4); nvn_front_post_pcmenu(); }      /* before the game goes on: its next commands come after the job */
    InterlockedExchange(&g_guest_frozen, 0);
    if (nnpad_mouse_cfg(&sens, &inv)) display_mouse_want(1);
    printf("pcmenu: closed; the game goes on\n");
    fflush(stdout);
    return 0;
}
static void menu_open(const char *why) {
    if (InterlockedExchange(&g_open, 1)) return;
    if (g_log < 0) g_log = getenv("SB_PCMENU_LOG") && atoi(getenv("SB_PCMENU_LOG"));
    AcquireSRWLockExclusive(&g_lock);
    if (!g_f_ui.data && !fonts_init()) { ReleaseSRWLockExclusive(&g_lock); InterlockedExchange(&g_open, 0); printf("pcmenu: the font cannot be read\n"); return; }
    if (!g_inited) menu_init();
    g_fam = nnpad_button_prompts();
    g_letter = nnpad_prompts_by_letter();
    g_open_at = GetTickCount64(); g_close_at = 0;
    page_go();
    g_ver++;
    ReleaseSRWLockExclusive(&g_lock);
    InterlockedExchange(&g_guest_frozen, 1);               /* the game stops at its next SDK call (hostrt.c) */
    printf("pcmenu: opened (%s); the game is held\n", why);
    fflush(stdout);
    HANDLE th = CreateThread(NULL, 0, menu_thread, NULL, 0, NULL);
    if (th) CloseHandle(th); else { InterlockedExchange(&g_guest_frozen, 0); InterlockedExchange(&g_open, 0); }
}
/* nnhid.c, at every pad state the game reads: opens the menu, and says when the game gets an idle pad */
int pcmenu_gate(uint32_t id, uint64_t buttons) {
    static int prev = 1, test = -1;
    static ULONGLONG t0;
    LONG bit = id < 8 ? 1L << id : 0, o;
    if (g_open) return 1;
    if (id == 0) {
        int f1 = nnhid_menu_key(VK_F1), combo = (buttons & 0xc00) == 0xc00;      /* Start + Select (the game uses L3 and R3) */
        if (test < 0) { const char *e = getenv("SB_PCMENU_OPEN"); test = e ? atoi(e) : 0; t0 = GetTickCount64(); }
        if (test > 0 && GetTickCount64() - t0 >= (ULONGLONG)test * 1000) { test = 0; menu_open("SB_PCMENU_OPEN"); return 1; }
        if ((f1 || combo) && !prev && !(g_release & 1)) { prev = 1; menu_open(f1 ? "F1" : "Start + Select"); return 1; }
        prev = f1 || combo;
        if (prev && (g_release & 1)) return 1;             /* the F1 that closed it is still down */
    }
    if (!(g_release & bit)) return 0;
    if (buttons) return 1;
    do o = g_release; while (InterlockedCompareExchange(&g_release, o & ~bit, o) != o);
    if (g_log > 0) printf("pcmenu: player %u's input reaches the game again\n", id + 1);
    return 0;
}
