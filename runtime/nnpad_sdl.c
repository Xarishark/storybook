/* nnpad_sdl.c: every pad the game can see, through SDL3 (public release 3.4.18, reference\upstream).
 * SDL is started with the gamepad / joystick / events subsystems only: no video, no window, nothing that touches this
 * process's window messages. Devices are enumerated with SDL_GetJoysticks on each poll (hot-plug by diffing the list);
 * SDL's own event queue is flushed unread. A device SDL has a mapping for is opened as a GAMEPAD (Xbox, PlayStation,
 * Switch Pro / Joy-Con, GameCube adapter, 8BitDo, generic mapped HID / DirectInput pads); one without a mapping is
 * opened as a plain JOYSTICK and gets a guessed default (buttons in order, hat 0 = d-pad, axes 0..3 = sticks) that
 * controllers.ini or `--pad-map` corrects.
 * What the file does and how it is written: see the comment block written to controllers.ini (default_ini below)
 * and plan\phases\C1_controllers.md. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <windows.h>
#include <SDL3/SDL.h>
#include "nnpad.h"

#define MAXDEV 16
#define MAXCFG 64
enum { SK_NONE = 0, SK_BTN, SK_AXP, SK_AXN, SK_HAT, SK_AXF };
typedef struct { unsigned char kind, raw; short idx; } Src;     /* raw: joystick numbering (button3, axis2, hat0up); else SDL gamepad names */
typedef struct {
    char guid[40], name[80];
    int layout;                 /* -1 unset, 0 positional, 1 labels, 2 auto */
    float dz, outer, trig, rstr;/* < 0 = unset */
    int rumble;                 /* -1 unset */
    int inv[4];
    Src axis[4]; char has_axis[4];
    Src map[16][4]; int nmap[16];       /* -1 = unset: the default for this device */
} DevCfg;
typedef struct {
    char path[MAX_PATH]; ULONGLONG mtime;
    DevCfg def; DevCfg dev[MAXCFG]; int ndev;
    char pguid[8][40]; int pnone[8];    /* [players]: a GUID reserves the slot for that device, none = nobody */
    char ignore[16][40]; int nignore;   /* [general] ignore = <GUID>: devices that are never used */
    int kb_player;                      /* -2 auto, -1 none, 0..7 */
    int kb_vk[KB_N];                    /* [Recomps#1] up to two keys per binding: vk | vk2 << 8 */
    uint16_t pad_map[16];               /* [storybook] [controller] logical button remap: bitmask of physical Pro buttons 0..15 driving game button b; 0 = unbound */
    int mouse_cam, mouse_inv;           /* [Recomps#1] [keyboard] mouse_camera (default off for Storybook), mouse_invert_y */
    float mouse_sens;                   /* [Recomps#1] [keyboard] mouse_sensitivity (default 1.0) */
    int prompts;                        /* [Recomps#1] [general] button_prompts: 0 auto, 1 switch, 2 playstation, 3 xbox */
    int input;                          /* [Recomps#1] [general] input: 0 both, 1 keyboard (pads unused), 2 controller (keyboard and mouse unused) */
} Cfg;
typedef struct {
    int used, ignored;
    SDL_JoystickID id; SDL_Gamepad *gp; SDL_Joystick *js;
    int slot, wireless, dropped, nbtn, naxes, nhats, gtype, has_accel, has_gyro, virt;
    char guid[40], name[80];
    Uint16 rl, rh, rwant_l, rwant_h; int rpend; ULONGLONG rsent;
    int armed;                          /* [storybook] stick axes (bit i = LX LY RX RY) of an unmapped joystick seen near the centre */
    uint64_t handover_btn;              /* button state snapshot while player 1 has no pad (rising-edge handover) */
} Dev;

static const char *const g_pro[16] = {"A", "B", "X", "Y", "STICK_L", "STICK_R", "L", "R", "ZL", "ZR", "PLUS", "MINUS", "LEFT", "UP", "RIGHT", "DOWN"};
static const char *const g_gpbtn[] = {"south", "east", "west", "north", "back", "guide", "start", "leftstick", "rightstick", "leftshoulder", "rightshoulder",
    "dpup", "dpdown", "dpleft", "dpright", "misc1", "rightpaddle1", "leftpaddle1", "rightpaddle2", "leftpaddle2", "touchpad", "misc2", "misc3", "misc4", "misc5", "misc6"};
static const char *const g_gpax[6] = {"leftx", "lefty", "rightx", "righty", "lefttrigger", "righttrigger"};
static const char *const g_stk[4] = {"LX", "LY", "RX", "RY"};
static const char *const g_kbn[KB_N] = {"A", "B", "X", "Y", "STICK_L", "STICK_R", "L", "R", "ZL", "ZR", "PLUS", "MINUS", "LEFT", "UP", "RIGHT", "DOWN",
    "LSTICK_LEFT", "LSTICK_UP", "LSTICK_RIGHT", "LSTICK_DOWN", "RSTICK_LEFT", "RSTICK_UP", "RSTICK_RIGHT", "RSTICK_DOWN", "WALK"};
/* Storybook (Bayonetta Origins: Cereza and the Lost Demon) default keyboard + mouse layout:
 * Both Cereza (left stick + L/ZL) and Cheshire (right stick + R/ZR) are playable simultaneously on keyboard alone
 * (WASD + IJKL) or with keyboard + mouse (WASD + mouse buttons, plus optional mouse right stick).
 *   Cereza:   LSTICK = W/A/S/D (walk: LCTRL), L (Hug / Interact) = Q, ZL (Witch Pulse / Thorn Bind) = LSHIFT or E, L3 = C
 *   Cheshire: RSTICK = I/J/K/L, ZR (Attack) = MOUSE1 or O, R (Elemental Skill) = MOUSE2 or U, R3 = MOUSE3 or H
 *   Face:     A (Confirm) = SPACE or ENTER, B (Cancel / Back) = BACKSPACE or V, X = R or MOUSE4, Y = F or MOUSE5
 *   D-pad:    Arrows or 1 / 2 / 3 / 4 (Elemental Cores / items / menus)
 *   System:   PLUS (Pause) = ESC, MINUS (Storybook / Map) = TAB */
#define KB2(a, b) ((a) | (b) << 8)
static const int g_kb_default[KB_N] = {
    KB2(VK_SPACE, VK_RETURN), KB2(VK_BACK, 'V'), KB2('R', VK_XBUTTON1), KB2('F', VK_XBUTTON2),
    'C', KB2(VK_MBUTTON, 'H'), 'Q', KB2(VK_RBUTTON, 'U'), KB2(VK_LSHIFT, 'E'), KB2(VK_LBUTTON, 'O'),
    VK_ESCAPE, VK_TAB, KB2(VK_LEFT, '1'), KB2(VK_UP, '2'), KB2(VK_RIGHT, '3'), KB2(VK_DOWN, '4'),
    'A', 'W', 'D', 'S', 'J', 'I', 'L', 'K', VK_LCONTROL
};

static CRITICAL_SECTION g_cs;
static volatile LONG g_cs_ready;
static volatile unsigned g_bind_gen = 1;     /* incremented whenever keyboard or controller bindings change */
static int g_sdl_ok, g_inited, g_only_virtual, g_quiet;
static Cfg g_cfg;
static Dev g_dev[MAXDEV];
static struct { char guid[40]; int slot; } g_mem[32];
static int g_mem_n;
static int g_kb_slot = -3;                  /* resolved lazily */
static int g_kb_shared;                     /* [Recomps#1] pads may take the keyboard's slot too (merged; finding 106) */
static ULONGLONG g_init_ms;
static LARGE_INTEGER g_qpf, g_last_poll;
static ULONGLONG g_last_cfg_check, g_last_scan_ms;
static int g_p1_empty;                      /* slot 0 had no pad on the previous poll (handover baseline armed) */

static void lock(void) { if (!g_cs_ready) { if (InterlockedCompareExchange(&g_cs_ready, 2, 0) == 0) { InitializeCriticalSection(&g_cs); g_cs_ready = 1; } while (g_cs_ready != 1) Sleep(0); } EnterCriticalSection(&g_cs); }
static void unlock(void) { LeaveCriticalSection(&g_cs); }
#define say(...) do { if (!g_quiet) printf(__VA_ARGS__); } while (0)

/* ================================================================ sources
 * gamepad devices: south east west north back guide start leftstick rightstick leftshoulder rightshoulder dpup dpdown dpleft dpright
 *                  misc1 rightpaddle1 leftpaddle1 rightpaddle2 leftpaddle2 touchpad misc2..misc6, and the axes leftx lefty rightx righty
 *                  lefttrigger righttrigger with an optional + or - (half of the axis).
 * any device:      button<N>, axis<N>[+|-], hat<N>up|right|down|left (the device's own numbering, 0-based) */
static void src_name(Src s, char *o, size_t n) {
    static const char *const dir[4] = {"up", "right", "down", "left"};
    o[0] = 0;
    if (s.kind == SK_NONE) snprintf(o, n, "none");
    else if (!s.raw && s.kind == SK_BTN) snprintf(o, n, "%s", s.idx >= 0 && s.idx < (int)(sizeof g_gpbtn / sizeof g_gpbtn[0]) ? g_gpbtn[s.idx] : "?");
    else if (!s.raw) snprintf(o, n, "%s%s", s.idx >= 0 && s.idx < 6 ? g_gpax[s.idx] : "?", s.kind == SK_AXP ? (s.idx >= 4 ? "" : "+") : s.kind == SK_AXN ? "-" : "");
    else if (s.kind == SK_BTN) snprintf(o, n, "button%d", s.idx);
    else if (s.kind == SK_HAT) { int d = 0; while (d < 3 && !((s.idx & 15) >> d & 1)) d++; snprintf(o, n, "hat%d%s", s.idx >> 4, dir[d]); }
    else snprintf(o, n, "axis%d%s", s.idx, s.kind == SK_AXP ? "+" : s.kind == SK_AXN ? "-" : "");
}
static int src_parse(const char *t, Src *s) {
    char b[48];
    size_t n;
    memset(s, 0, sizeof *s);
    while (*t == ' ' || *t == '\t') t++;
    snprintf(b, sizeof b, "%s", t);
    n = strlen(b);
    while (n && (b[n - 1] == ' ' || b[n - 1] == '\t' || b[n - 1] == '\r' || b[n - 1] == '\n')) b[--n] = 0;
    if (!_stricmp(b, "none") || !b[0]) return 1;
    for (int i = 0; i < (int)(sizeof g_gpbtn / sizeof g_gpbtn[0]); i++) if (!_stricmp(b, g_gpbtn[i])) { s->kind = SK_BTN; s->idx = (short)i; return 1; }
    for (int i = 0; i < 6; i++) {
        size_t l = strlen(g_gpax[i]);
        if (_strnicmp(b, g_gpax[i], l)) continue;
        if (!b[l]) { s->kind = i >= 4 ? SK_AXP : SK_AXF; s->idx = (short)i; return 1; }
        if (!b[l + 1] && (b[l] == '+' || b[l] == '-')) { s->kind = b[l] == '+' ? SK_AXP : SK_AXN; s->idx = (short)i; return 1; }
    }
    s->raw = 1;
    if (!_strnicmp(b, "button", 6) && b[6] >= '0' && b[6] <= '9') { s->kind = SK_BTN; s->idx = (short)atoi(b + 6); return 1; }
    if (!_strnicmp(b, "axis", 4) && b[4] >= '0' && b[4] <= '9') {
        char *e; int i = (int)strtol(b + 4, &e, 10);
        s->idx = (short)i; s->kind = *e == '+' ? SK_AXP : *e == '-' ? SK_AXN : SK_AXF;
        return !*e || ((*e == '+' || *e == '-') && !e[1]);
    }
    if (!_strnicmp(b, "hat", 3) && b[3] >= '0' && b[3] <= '9') {
        char *e; int h = (int)strtol(b + 3, &e, 10);
        static const char *const dir[4] = {"up", "right", "down", "left"};
        for (int d = 0; d < 4; d++) if (!_stricmp(e, dir[d])) { s->kind = SK_HAT; s->idx = (short)(h << 4 | 1 << d); return 1; }
    }
    memset(s, 0, sizeof *s);
    return 0;
}

/* ================================================================ configuration */
static const char *const g_default_ini =
"; controllers.ini: pads and keyboard for the native build (read by nnpad_sdl.c; reloaded within a second of being saved).\r\n"
"; Lines starting with ; or # are comments. Names are not case sensitive. Delete this file to get it written again.\r\n"
";\r\n"
"; Find out what SDL sees:       storybook-game --pad-test       (devices, GUIDs, live button names)\r\n"
"; Map a pad by pressing keys:   storybook-game --pad-map 1      (player 1; writes a [device <GUID>] section below)\r\n"
";\r\n"
"; Pro Controller buttons: A B X Y STICK_L STICK_R L R ZL ZR PLUS MINUS LEFT UP RIGHT DOWN\r\n"
"; Sources on a pad SDL has a mapping for: south east west north back guide start leftstick rightstick leftshoulder\r\n"
";   rightshoulder dpup dpdown dpleft dpright misc1 rightpaddle1 leftpaddle1 rightpaddle2 leftpaddle2 touchpad misc2..misc6\r\n"
";   and the axes leftx lefty rightx righty lefttrigger righttrigger (leftx+ / leftx- = the positive / negative half).\r\n"
"; Sources on any device (the device's own numbers, from 0): button<N>  axis<N>[+|-]  hat<N>up|right|down|left\r\n"
"\r\n"
"[general]\r\n"
"; Face buttons. positional = the button in Nintendo's A position (right) acts as A: right = A, bottom = B, top = X, left = Y.\r\n"
";   labels = the printed letter decides (an Xbox pad's A is Pro A; on a PlayStation pad Cross is A, Circle B, Square X,\r\n"
";   Triangle Y), and the PlayStation / Xbox button pictures follow it. auto = labels for GameCube controllers, positional otherwise.\r\n"
";   A confirms in the menus and B goes back, so this also picks the confirm button.\r\n"
"layout = auto\r\n"
"; Radial dead zone and outer zone of the sticks (fractions of full travel): inside the dead zone nothing, beyond the outer\r\n"
"; zone full deflection; the stick is rescaled in between and its length is limited to 1 (circular gate).\r\n"
"deadzone = 0.10\r\n"
"outer_zone = 0.98\r\n"
"; Trigger travel (0..1) from which ZL / ZR (or any axis mapped to a button) counts as pressed.\r\n"
"trigger_threshold = 0.33\r\n"
"; Vibration: on / off and a strength factor (0..2)\r\n"
"rumble = on\r\n"
"rumble_strength = 1.0\r\n"
"; Button prompts the game shows: auto (follows what you use, at once: a PlayStation pad -> playstation, an Xbox pad -> xbox,\r\n"
";   other pads -> switch, keyboard or mouse -> keyboard, and no pad -> keyboard), switch, playstation, xbox, keyboard (the keys\r\n"
";   bound in [keyboard] below). All built in, no mod needed.\r\n"
"button_prompts = auto\r\n"
"; Which input the game takes: both (pads and the keyboard + mouse, merged), keyboard (pads are ignored), controller (the\r\n"
";   keyboard and mouse are ignored). The keyboard part takes effect when the game starts, the pads part at once.\r\n"
"input = both\r\n"
"; Devices that must never be used (GUIDs from --pad-test; e.g. a keyboard receiver that presents itself as a joystick). One line per device:\r\n"
"; ignore = 03000000efbe00006d04000000000000\r\n"
"\r\n"
"[players]\r\n"
"; Which device is player 1..8: auto (first free slot when it connects; a pad that comes back gets its old slot if free),\r\n"
"; a device GUID (from --pad-test; that slot is kept for that device) or none (nobody uses the slot).\r\n"
"player1 = auto\r\nplayer2 = auto\r\nplayer3 = auto\r\nplayer4 = auto\r\nplayer5 = auto\r\nplayer6 = auto\r\nplayer7 = auto\r\nplayer8 = auto\r\n"
"\r\n"
"[keyboard]\r\n"
"; auto = player 1, together with player 1's pad (a one-player game reads only player 1); 1..8 = that\r\n"
"; player (merged with the pad of that player); none = no keyboard.\r\n"
"; The environment variable SB_KEYBOARD_PLAYER (0 = none, 1..8) overrides this line. The keyboard counts only while the game window has the focus.\r\n"
"player = auto\r\n"
"; Keys: a letter or digit, LEFT UP RIGHT DOWN ENTER BACKSPACE SPACE TAB ESC SHIFT CTRL ALT LSHIFT RSHIFT LCTRL RCTRL LALT RALT F1..F12,\r\n"
"; PGUP PGDN HOME END INS DEL CAPSLOCK, NUM0..NUM9 NUMPLUS NUMMINUS NUMMUL NUMDIV NUMDOT, MOUSE1..MOUSE5 (left, right, middle,\r\n"
"; back, forward), punctuation (e.g. + - . / ; [ ] ', PLUS MINUS COMMA), or 0x<virtual key code>; none = unbound (a key name it\r\n"
"; does not know keeps the button's key).\r\n"
"; Two keys for one button: separated by a comma (A = SPACE, ENTER). Pad and keyboard work at the same time (no switch needed).\r\n"
"; Bayonetta Origins (Storybook) defaults: Cereza on left hand (WASD + Q/LShift/E), Cheshire on right hand (IJKL + O/U/H or Mouse).\r\n"
"; Left stick (move Cereza; menus too). WALK held = 0.4 of the travel (slow walk).\r\n"
"LSTICK_LEFT = A\r\nLSTICK_UP = W\r\nLSTICK_RIGHT = D\r\nLSTICK_DOWN = S\r\nWALK = LCTRL\r\n"
"; Cereza: Hug Mode / Interact (L), Witch Pulse / Thorn Bind (ZL), L3 (STICK_L)\r\n"
"L = Q\r\n"
"ZL = LSHIFT, E\r\n"
"STICK_L = C\r\n"
"; Right stick (move Cheshire) from keys; enable mouse_camera below to also steer with the mouse\r\n"
"RSTICK_LEFT = J\r\nRSTICK_UP = I\r\nRSTICK_RIGHT = L\r\nRSTICK_DOWN = K\r\n"
"; Cheshire: Attack (ZR), Elemental Skill (R), R3 (STICK_R)\r\n"
"ZR = MOUSE1, O\r\n"
"R = MOUSE2, U\r\n"
"STICK_R = MOUSE3, H\r\n"
"; Face buttons: A confirm/action, B cancel/back, X action/map, Y action/recall\r\n"
"A = SPACE, ENTER\r\n"
"B = BACKSPACE, V\r\n"
"X = R, MOUSE4\r\n"
"Y = F, MOUSE5\r\n"
"; System: Pause (PLUS) and Storybook / Map (MINUS)\r\n"
"PLUS = ESC\r\n"
"MINUS = TAB\r\n"
"; D-pad: Elemental Cores, items and menus\r\n"
"LEFT = LEFT, 1\r\nUP = UP, 2\r\nRIGHT = RIGHT, 3\r\nDOWN = DOWN, 4\r\n"
"; Optional mouse right stick: when on, clicking into the game captures the cursor and mouse movement drives the right stick.\r\n"
"; mouse_sensitivity: 1.0 = full stick at 1200 counts a second; mouse_invert_y = on: mouse up = right stick down.\r\n"
"mouse_camera = off\r\nmouse_sensitivity = 1.0\r\nmouse_invert_y = off\r\n"
"\r\n"
"[controller]\r\n"
"; Logical Switch Pro Controller button remapping (applies to any controller, after layout and [device] mapping).\r\n"
"; Each line names which physical Pro button(s) trigger that game button, or none to unbind.\r\n"
"; Names: A B X Y STICK_L STICK_R L R ZL ZR PLUS MINUS LEFT UP RIGHT DOWN (or none). Multiple: comma-separated.\r\n"
"; Example: swap L and ZL ->  L = ZL  and  ZL = L\r\n"
"A = A\r\nB = B\r\nX = X\r\nY = Y\r\n"
"L = L\r\nR = R\r\nZL = ZL\r\nZR = ZR\r\n"
"STICK_L = STICK_L\r\nSTICK_R = STICK_R\r\n"
"PLUS = PLUS\r\nMINUS = MINUS\r\n"
"LEFT = LEFT\r\nUP = UP\r\nRIGHT = RIGHT\r\nDOWN = DOWN\r\n"
"\r\n"
"; Per device (GUID from --pad-test). Every key is optional; what is missing falls back to [general] and the built-in default:\r\n"
"; [device 03000000de280000ff11000000007801]\r\n"
"; name = Example pad\r\n"
"; layout = labels            ; positional | labels | auto\r\n"
"; deadzone = 0.15\r\n"
"; outer_zone = 0.95\r\n"
"; trigger_threshold = 0.5\r\n"
"; rumble = off\r\n"
"; rumble_strength = 0.6\r\n"
"; map.A = south, button7      ; any source(s) for a Pro button; the button is pressed when any of them is\r\n"
"; map.ZL = leftshoulder\r\n"
"; axis.LX = leftx             ; which axis feeds a Pro stick axis (LX LY RX RY)\r\n"
"; invert.LY = on              ; flip it (up is already handled: SDL's y axis is down-positive)\r\n";

static const char *const g_prompts_name[5] = {"auto", "switch", "playstation", "xbox", "keyboard"};
static int prompts_value(const char *val) { for (int i = 1; i < 5; i++) if (!_stricmp(val, g_prompts_name[i])) return i; return 0; }
static void cfg_init_dev(DevCfg *d) {
    memset(d, 0, sizeof *d);
    d->layout = -1; d->dz = d->outer = d->trig = d->rstr = -1.0f; d->rumble = -1;
    for (int i = 0; i < 16; i++) d->nmap[i] = -1;
}
static void cfg_defaults(Cfg *c) {
    memset(c, 0, sizeof *c);
    cfg_init_dev(&c->def);
    c->def.layout = 2; c->def.dz = 0.10f; c->def.outer = 0.98f; c->def.trig = 0.33f; c->def.rstr = 1.0f; c->def.rumble = 1;
    c->kb_player = -2;
    memcpy(c->kb_vk, g_kb_default, sizeof c->kb_vk);
    for (int i = 0; i < 16; i++) c->pad_map[i] = (uint16_t)(1u << i);
    c->mouse_cam = 0; c->mouse_sens = 1.0f;
}
static int parse_vk1(const char *t) {
    char b[24];
    snprintf(b, sizeof b, "%s", t);
    while (b[0] == ' ' || b[0] == '\t') memmove(b, b + 1, strlen(b));
    for (char *p = b + strlen(b); p > b && (p[-1] == ' ' || p[-1] == '\t' || p[-1] == '\r' || p[-1] == '\n'); ) *--p = 0;
    if (!b[0] || !_stricmp(b, "none")) return 0;
    if (b[1] == 0) {
        char ch = b[0];
        if (ch >= 'a' && ch <= 'z') ch -= 32;
        if ((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')) return (unsigned char)ch;
        switch (ch) {
        case ';': return VK_OEM_1;     case '=': case '+': return VK_OEM_PLUS; case ',': return VK_OEM_COMMA;
        case '-': return VK_OEM_MINUS; case '.': return VK_OEM_PERIOD; case '/': return VK_OEM_2;
        case '`': return VK_OEM_3;     case '[': return VK_OEM_4;      case '\\': return VK_OEM_5;
        case ']': return VK_OEM_6;     case '\'': return VK_OEM_7;
        default: return 0;                                  /* (not the raw character: '*' would be VK_EXECUTE, a key no keyboard sends) */
        }
    }
    if (!_stricmp(b, "LEFT")) return VK_LEFT; if (!_stricmp(b, "UP")) return VK_UP;
    if (!_stricmp(b, "RIGHT")) return VK_RIGHT; if (!_stricmp(b, "DOWN")) return VK_DOWN;
    if (!_stricmp(b, "ENTER") || !_stricmp(b, "RETURN")) return VK_RETURN; if (!_stricmp(b, "BACKSPACE")) return VK_BACK;      /* [storybook] RETURN, ESCAPE: SDL's names */
    if (!_stricmp(b, "SPACE")) return VK_SPACE; if (!_stricmp(b, "TAB")) return VK_TAB; if (!_stricmp(b, "ESC") || !_stricmp(b, "ESCAPE")) return VK_ESCAPE;
    if (!_stricmp(b, "SHIFT")) return VK_SHIFT; if (!_stricmp(b, "CTRL") || !_stricmp(b, "CONTROL")) return VK_CONTROL; if (!_stricmp(b, "ALT")) return VK_MENU;
    /* [Recomps#1] the mouse buttons and the left / right modifier keys */
    if (!_strnicmp(b, "MOUSE", 5) && b[5] >= '1' && b[5] <= '5' && !b[6]) { static const int mb[5] = {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2}; return mb[b[5] - '1']; }
    if (!_stricmp(b, "LMB")) return VK_LBUTTON; if (!_stricmp(b, "RMB")) return VK_RBUTTON; if (!_stricmp(b, "MMB")) return VK_MBUTTON;
    if (!_stricmp(b, "LSHIFT") || !_stricmp(b, "L_SHIFT") || !_stricmp(b, "LEFT_SHIFT")) return VK_LSHIFT;
    if (!_stricmp(b, "RSHIFT") || !_stricmp(b, "R_SHIFT") || !_stricmp(b, "RIGHT_SHIFT")) return VK_RSHIFT;
    if (!_stricmp(b, "LCTRL") || !_stricmp(b, "L_CTRL") || !_stricmp(b, "LEFT_CTRL") || !_stricmp(b, "LCONTROL")) return VK_LCONTROL;
    if (!_stricmp(b, "RCTRL") || !_stricmp(b, "R_CTRL") || !_stricmp(b, "RIGHT_CTRL") || !_stricmp(b, "RCONTROL")) return VK_RCONTROL;
    if (!_stricmp(b, "LALT") || !_stricmp(b, "L_ALT") || !_stricmp(b, "LEFT_ALT")) return VK_LMENU;
    if (!_stricmp(b, "RALT") || !_stricmp(b, "R_ALT") || !_stricmp(b, "RIGHT_ALT")) return VK_RMENU;
    if (!_stricmp(b, "CAPS") || !_stricmp(b, "CAPSLOCK")) return 0x14;
    if (!_stricmp(b, "PGUP") || !_stricmp(b, "PAGEUP")) return VK_PRIOR;
    if (!_stricmp(b, "PGDN") || !_stricmp(b, "PAGEDOWN")) return VK_NEXT;
    if (!_stricmp(b, "HOME")) return VK_HOME; if (!_stricmp(b, "END")) return VK_END;
    if (!_stricmp(b, "INS") || !_stricmp(b, "INSERT")) return VK_INSERT;
    if (!_stricmp(b, "DEL") || !_stricmp(b, "DELETE")) return VK_DELETE;
    if (!_stricmp(b, "SEMICOLON")) return VK_OEM_1;
    if (!_stricmp(b, "EQUALS") || !_stricmp(b, "EQUAL") || !_stricmp(b, "PLUS")) return VK_OEM_PLUS;      /* the =/+ key of a US layout */
    if (!_stricmp(b, "COMMA")) return VK_OEM_COMMA; if (!_stricmp(b, "MINUS") || !_stricmp(b, "HYPHEN")) return VK_OEM_MINUS;
    if (!_stricmp(b, "PERIOD")) return VK_OEM_PERIOD; if (!_stricmp(b, "SLASH")) return VK_OEM_2;
    if (!_stricmp(b, "GRAVE")) return VK_OEM_3; if (!_stricmp(b, "LBRACKET")) return VK_OEM_4;
    if (!_stricmp(b, "BACKSLASH")) return VK_OEM_5; if (!_stricmp(b, "RBRACKET")) return VK_OEM_6;
    if (!_stricmp(b, "APOSTROPHE")) return VK_OEM_7;
    if ((b[0] == 'F' || b[0] == 'f') && b[1] >= '1' && b[1] <= '9') { int fn = atoi(b + 1); if (fn >= 1 && fn <= 12) return VK_F1 + fn - 1; }
    if (!_strnicmp(b, "NUMPAD", 6) || !_strnicmp(b, "NUM", 3) || !_strnicmp(b, "KP_", 3)) {      /* NUM4, NUMPAD4, KP_4; NUMPLUS, NUM+, KP_MINUS ... */
        const char *s = !_strnicmp(b, "NUMPAD", 6) ? b + 6 : b + 3;
        if (*s == '_') s++;
        if (s[0] >= '0' && s[0] <= '9' && !s[1]) return VK_NUMPAD0 + s[0] - '0';
        if (!_stricmp(s, "PLUS") || !_stricmp(s, "ADD") || !strcmp(s, "+")) return VK_ADD;
        if (!_stricmp(s, "MINUS") || !_stricmp(s, "SUB") || !_stricmp(s, "SUBTRACT") || !strcmp(s, "-")) return VK_SUBTRACT;
        if (!_stricmp(s, "MUL") || !_stricmp(s, "MULTIPLY") || !strcmp(s, "*")) return VK_MULTIPLY;
        if (!_stricmp(s, "DIV") || !_stricmp(s, "DIVIDE") || !strcmp(s, "/")) return VK_DIVIDE;
        if (!_stricmp(s, "DOT") || !_stricmp(s, "PERIOD") || !_stricmp(s, "DECIMAL") || !strcmp(s, ".")) return VK_DECIMAL;
    }
    if (b[0] == '0' && (b[1] == 'x' || b[1] == 'X')) return (int)strtol(b, NULL, 16);
    return 0;
}
static int parse_vk_tok(const char *t, const char *bind, int *is_none) {
    char b[24];
    snprintf(b, sizeof b, "%s", t);
    while (b[0] == ' ' || b[0] == '\t') memmove(b, b + 1, strlen(b));
    for (char *p = b + strlen(b); p > b && (p[-1] == ' ' || p[-1] == '\t' || p[-1] == '\r' || p[-1] == '\n'); ) *--p = 0;
    if (!_stricmp(b, "none")) { *is_none = 1; return 0; }
    int vk = parse_vk1(b);
    if (bind && !vk && b[0]) say("nn::pad: [keyboard] %s: unknown key \"%s\" (ignored)\n", bind, b);
    return vk;
}
/* [Recomps#1] one key, or two separated by a comma ("E, MOUSE3"): vk | vk2 << 8. A line of only unknown names keeps fallback
 * (the default, or an earlier line's) instead of unbinding the button; "none" still unbinds */
static int parse_vk(const char *t, const char *bind, int fallback) {
    char b[48];
    snprintf(b, sizeof b, "%s", t);
    int is_none = 0, v1, v2 = 0;
    char *c = strchr(b, ',');
    if (c) *c = 0;
    v1 = parse_vk_tok(b, bind, &is_none);
    if (c) v2 = parse_vk_tok(c + 1, bind, &is_none);
    if (!v1) { v1 = v2; v2 = 0; }
    return v1 || is_none ? v1 | v2 << 8 : fallback;
}
static int parse_pro_btn(const char *t) {
    char b[24];
    snprintf(b, sizeof b, "%s", t);
    while (b[0] == ' ' || b[0] == '\t') memmove(b, b + 1, strlen(b));
    for (char *p = b + strlen(b); p > b && (p[-1] == ' ' || p[-1] == '\t' || p[-1] == '\r' || p[-1] == '\n'); ) *--p = 0;
    if (!b[0] || !_stricmp(b, "none")) return -1;
    for (int i = 0; i < 16; i++) if (!_stricmp(b, g_pro[i])) return i;
    if (!_stricmp(b, "L3")) return 4;
    if (!_stricmp(b, "R3")) return 5;
    if (!_stricmp(b, "START")) return 10;
    if (!_stricmp(b, "SELECT") || !_stricmp(b, "BACK")) return 11;
    return -2;
}
static uint16_t parse_pad_mask(const char *val, int *valid) {
    char b[128];
    snprintf(b, sizeof b, "%s", val);
    uint16_t mask = 0;
    int any = 0;
    for (char *tok = b; tok; ) {
        char *comma = strchr(tok, ',');
        if (comma) *comma = 0;
        int btn = parse_pro_btn(tok);
        if (btn == -1) any = 1;                /* explicit none */
        else if (btn >= 0 && btn < 16) { mask |= (uint16_t)(1u << btn); any = 1; }
        tok = comma ? comma + 1 : NULL;
    }
    if (valid) *valid = any;
    return mask;
}
void nnpad_vk_name(int vk, char *out, size_t n) {
    if (!out || !n) return;
    vk &= 0xff;
    if (!vk) { snprintf(out, n, "none"); return; }
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) { snprintf(out, n, "%c", vk); return; }
    if (vk >= VK_F1 && vk <= VK_F1 + 11) { snprintf(out, n, "F%d", vk - VK_F1 + 1); return; }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD0 + 9) { snprintf(out, n, "NUM%d", vk - VK_NUMPAD0); return; }
    switch (vk) {
    case VK_LBUTTON: snprintf(out, n, "MOUSE1"); return;   case VK_RBUTTON: snprintf(out, n, "MOUSE2"); return;
    case VK_MBUTTON: snprintf(out, n, "MOUSE3"); return;   case VK_XBUTTON1: snprintf(out, n, "MOUSE4"); return;
    case VK_XBUTTON2: snprintf(out, n, "MOUSE5"); return;  case VK_LEFT: snprintf(out, n, "LEFT"); return;
    case VK_UP: snprintf(out, n, "UP"); return;            case VK_RIGHT: snprintf(out, n, "RIGHT"); return;
    case VK_DOWN: snprintf(out, n, "DOWN"); return;        case VK_RETURN: snprintf(out, n, "ENTER"); return;
    case VK_BACK: snprintf(out, n, "BACKSPACE"); return;   case VK_SPACE: snprintf(out, n, "SPACE"); return;
    case VK_TAB: snprintf(out, n, "TAB"); return;          case VK_ESCAPE: snprintf(out, n, "ESC"); return;
    case VK_SHIFT: snprintf(out, n, "SHIFT"); return;      case VK_CONTROL: snprintf(out, n, "CTRL"); return;
    case VK_MENU: snprintf(out, n, "ALT"); return;         case VK_LSHIFT: snprintf(out, n, "LSHIFT"); return;
    case VK_RSHIFT: snprintf(out, n, "RSHIFT"); return;    case VK_LCONTROL: snprintf(out, n, "LCTRL"); return;
    case VK_RCONTROL: snprintf(out, n, "RCTRL"); return;   case VK_LMENU: snprintf(out, n, "LALT"); return;
    case VK_RMENU: snprintf(out, n, "RALT"); return;       case VK_PRIOR: snprintf(out, n, "PGUP"); return;
    case VK_NEXT: snprintf(out, n, "PGDN"); return;        case VK_HOME: snprintf(out, n, "HOME"); return;
    case VK_END: snprintf(out, n, "END"); return;          case VK_INSERT: snprintf(out, n, "INS"); return;
    case VK_DELETE: snprintf(out, n, "DEL"); return;       case VK_MULTIPLY: snprintf(out, n, "NUM*"); return;
    case VK_ADD: snprintf(out, n, "NUM+"); return;         case VK_SUBTRACT: snprintf(out, n, "NUM-"); return;
    case VK_DECIMAL: snprintf(out, n, "NUM."); return;     case VK_DIVIDE: snprintf(out, n, "NUM/"); return;
    case VK_OEM_1: snprintf(out, n, "SEMICOLON"); return;  case VK_OEM_PLUS: snprintf(out, n, "EQUALS"); return;
    case VK_OEM_COMMA: snprintf(out, n, "COMMA"); return;  case VK_OEM_MINUS: snprintf(out, n, "MINUS"); return;
    case VK_OEM_PERIOD: snprintf(out, n, "PERIOD"); return; case VK_OEM_2: snprintf(out, n, "SLASH"); return;
    case VK_OEM_3: snprintf(out, n, "GRAVE"); return;      case VK_OEM_4: snprintf(out, n, "LBRACKET"); return;
    case VK_OEM_5: snprintf(out, n, "BACKSLASH"); return;  case VK_OEM_6: snprintf(out, n, "RBRACKET"); return;
    case VK_OEM_7: snprintf(out, n, "APOSTROPHE"); return;
    default: snprintf(out, n, "0x%02X", vk); return;
    }
}
void nnpad_vk_label(int vk, char *out, size_t n) {
    if (!out || !n) return;
    vk &= 0xff;
    if (!vk) { snprintf(out, n, "Unbound"); return; }
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) { snprintf(out, n, "%c", vk); return; }
    if (vk >= VK_F1 && vk <= VK_F1 + 11) { snprintf(out, n, "F%d", vk - VK_F1 + 1); return; }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD0 + 9) { snprintf(out, n, "Num %d", vk - VK_NUMPAD0); return; }
    switch (vk) {
    case VK_LBUTTON: snprintf(out, n, "LMB"); return;      case VK_RBUTTON: snprintf(out, n, "RMB"); return;
    case VK_MBUTTON: snprintf(out, n, "MMB"); return;      case VK_XBUTTON1: snprintf(out, n, "Mouse 4"); return;
    case VK_XBUTTON2: snprintf(out, n, "Mouse 5"); return; case VK_LEFT: snprintf(out, n, "Left"); return;
    case VK_UP: snprintf(out, n, "Up"); return;            case VK_RIGHT: snprintf(out, n, "Right"); return;
    case VK_DOWN: snprintf(out, n, "Down"); return;        case VK_RETURN: snprintf(out, n, "Enter"); return;
    case VK_BACK: snprintf(out, n, "Bksp"); return;        case VK_SPACE: snprintf(out, n, "Space"); return;
    case VK_TAB: snprintf(out, n, "Tab"); return;          case VK_ESCAPE: snprintf(out, n, "Esc"); return;
    case VK_SHIFT: snprintf(out, n, "Shift"); return;      case VK_CONTROL: snprintf(out, n, "Ctrl"); return;
    case VK_MENU: snprintf(out, n, "Alt"); return;         case VK_LSHIFT: snprintf(out, n, "L-Shift"); return;
    case VK_RSHIFT: snprintf(out, n, "R-Shift"); return;   case VK_LCONTROL: snprintf(out, n, "L-Ctrl"); return;
    case VK_RCONTROL: snprintf(out, n, "R-Ctrl"); return;  case VK_LMENU: snprintf(out, n, "L-Alt"); return;
    case VK_RMENU: snprintf(out, n, "R-Alt"); return;      case VK_PRIOR: snprintf(out, n, "PgUp"); return;
    case VK_NEXT: snprintf(out, n, "PgDn"); return;        case VK_HOME: snprintf(out, n, "Home"); return;
    case VK_END: snprintf(out, n, "End"); return;          case VK_INSERT: snprintf(out, n, "Ins"); return;
    case VK_DELETE: snprintf(out, n, "Del"); return;       case VK_MULTIPLY: snprintf(out, n, "Num *"); return;
    case VK_ADD: snprintf(out, n, "Num +"); return;        case VK_SUBTRACT: snprintf(out, n, "Num -"); return;
    case VK_DECIMAL: snprintf(out, n, "Num ."); return;    case VK_DIVIDE: snprintf(out, n, "Num /"); return;
    case VK_OEM_1: snprintf(out, n, ";"); return;          case VK_OEM_PLUS: snprintf(out, n, "="); return;
    case VK_OEM_COMMA: snprintf(out, n, ","); return;      case VK_OEM_MINUS: snprintf(out, n, "-"); return;
    case VK_OEM_PERIOD: snprintf(out, n, "."); return;     case VK_OEM_2: snprintf(out, n, "/"); return;
    case VK_OEM_3: snprintf(out, n, "`"); return;          case VK_OEM_4: snprintf(out, n, "["); return;
    case VK_OEM_5: snprintf(out, n, "\\"); return;         case VK_OEM_6: snprintf(out, n, "]"); return;
    case VK_OEM_7: snprintf(out, n, "'"); return;
    default: snprintf(out, n, "0x%02X", vk); return;
    }
}
void nnpad_kb_format(int packed_vk, char *out, size_t n, int for_ini) {
    if (!out || !n) return;
    int k1 = packed_vk & 0xff, k2 = (packed_vk >> 8) & 0xff;
    if (!k1 && k2) { k1 = k2; k2 = 0; }
    if (!k1) { snprintf(out, n, "%s", for_ini ? "none" : "Unbound"); return; }
    char a[24], b[24];
    if (for_ini) { nnpad_vk_name(k1, a, sizeof a); if (k2 && k2 != k1) { nnpad_vk_name(k2, b, sizeof b); snprintf(out, n, "%s, %s", a, b); } else snprintf(out, n, "%s", a); }
    else { nnpad_vk_label(k1, a, sizeof a); if (k2 && k2 != k1) { nnpad_vk_label(k2, b, sizeof b); snprintf(out, n, "%s / %s", a, b); } else snprintf(out, n, "%s", a); }
}
const char *nnpad_kb_key_name(int idx) { return idx >= 0 && idx < KB_N ? g_kbn[idx] : ""; }
const char *nnpad_pro_name(int btn) { return btn >= 0 && btn < 16 ? g_pro[btn] : ""; }
static int parse_bool(const char *v) { return !(_stricmp(v, "off") && _stricmp(v, "0") && _stricmp(v, "no") && _stricmp(v, "false")) ? 0 : 1; }

static DevCfg *cfg_find(Cfg *c, const char *guid, int create) {
    for (int i = 0; i < c->ndev; i++) if (!_stricmp(c->dev[i].guid, guid)) return &c->dev[i];
    if (!create || c->ndev >= MAXCFG) return NULL;
    cfg_init_dev(&c->dev[c->ndev]);
    snprintf(c->dev[c->ndev].guid, sizeof c->dev[0].guid, "%s", guid);
    return &c->dev[c->ndev++];
}
static void cfg_set(Cfg *c, DevCfg *d, int in_dev, const char *key, char *val) {
    if (!_stricmp(key, "layout")) d->layout = !_stricmp(val, "labels") || !_stricmp(val, "label") ? 1 : !_stricmp(val, "auto") ? 2 : 0;
    else if (!_stricmp(key, "deadzone")) { char *e = NULL; float v = strtof(val, &e); if (e != val && isfinite(v)) d->dz = v < 0.0f ? 0.0f : v > 0.90f ? 0.90f : v; }      /* a hand-written -1 or 5 no longer takes the stick away */
    else if (!_stricmp(key, "outer_zone")) d->outer = (float)atof(val);
    else if (!_stricmp(key, "trigger_threshold")) d->trig = (float)atof(val);
    else if (!_stricmp(key, "rumble")) d->rumble = parse_bool(val);
    else if (!_stricmp(key, "rumble_strength")) d->rstr = (float)atof(val);
    else if (in_dev && !_stricmp(key, "name")) snprintf(d->name, sizeof d->name, "%s", val);
    else if (in_dev && !_strnicmp(key, "invert.", 7)) { for (int i = 0; i < 4; i++) if (!_stricmp(key + 7, g_stk[i])) d->inv[i] = parse_bool(val); }
    else if (in_dev && !_strnicmp(key, "axis.", 5)) { for (int i = 0; i < 4; i++) if (!_stricmp(key + 5, g_stk[i]) && src_parse(val, &d->axis[i])) d->has_axis[i] = d->axis[i].kind != SK_NONE; }
    else if (in_dev && !_strnicmp(key, "map.", 4)) {
        for (int b = 0; b < 16; b++) {
            if (_stricmp(key + 4, g_pro[b])) continue;
            d->nmap[b] = 0;
            for (char *tok = val; tok && d->nmap[b] < 4; ) {            /* not strtok: cfg_parse is using it */
                char *comma = strchr(tok, ',');
                Src s;
                if (comma) *comma = 0;
                if (src_parse(tok, &s) && s.kind) d->map[b][d->nmap[b]++] = s;
                tok = comma ? comma + 1 : NULL;
            }
        }
    }
    (void)c;
}
static void cfg_parse(Cfg *c, char *text) {
    DevCfg *cur = NULL;
    int sect = 0;                                     /* 1 general, 2 players, 3 keyboard, 4 device, 5 controller */
    if ((unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) text += 3;      /* UTF-8 BOM (Windows Notepad) */
    for (char *line = strtok(text, "\n"); line; line = strtok(NULL, "\n")) {
        while (*line == ' ' || *line == '\t') line++;
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\r' || line[n - 1] == ' ' || line[n - 1] == '\t')) line[--n] = 0;
        if (!n || *line == ';' || *line == '#') continue;
        if (*line == '[') {
            char *e = strchr(line, ']');
            if (e) *e = 0;
            if (!_stricmp(line + 1, "general")) sect = 1; else if (!_stricmp(line + 1, "players")) sect = 2;
            else if (!_stricmp(line + 1, "keyboard")) sect = 3;
            else if (!_stricmp(line + 1, "controller")) sect = 5;
            else if (!_strnicmp(line + 1, "device ", 7)) { char *g = line + 8; while (*g == ' ') g++; cur = cfg_find(c, g, 1); sect = cur ? 4 : 0; }
            else sect = 0;
            continue;
        }
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char *key = line, *val = eq + 1;
        for (char *p = key + strlen(key); p > key && (p[-1] == ' ' || p[-1] == '\t'); ) *--p = 0;
        while (*val == ' ' || *val == '\t') val++;
        if (_stricmp(key, "name")) for (char *p = val; *p; p++) if ((*p == ';' || *p == '#') && p > val && (p[-1] == ' ' || p[-1] == '\t')) { *p = 0; break; }
        for (char *p = val + strlen(val); p > val && (p[-1] == ' ' || p[-1] == '\t'); ) *--p = 0;
        if (sect == 1 && !_stricmp(key, "input"))                                              /* [Recomps#1] */
            c->input = !_stricmp(val, "keyboard") ? 1 : !_stricmp(val, "controller") ? 2 : 0;
        else if (sect == 1 && !_stricmp(key, "button_prompts"))                                /* [Recomps#1] */
            c->prompts = prompts_value(val);
        else if (sect == 1 && !_stricmp(key, "ignore")) { if (c->nignore < 16) snprintf(c->ignore[c->nignore++], sizeof c->ignore[0], "%s", val); }
        else if (sect == 1) {
            for (int i = 0; i < KB_N; i++) if (!_stricmp(key, g_kbn[i])) say("nn::pad: [general] \"%s = %s\" belongs under [keyboard], ignored\n", key, val);
            cfg_set(c, &c->def, 0, key, val);
        }
        else if (sect == 4 && cur) cfg_set(c, cur, 1, key, val);
        else if (sect == 2 && !_strnicmp(key, "player", 6) && key[6] >= '1' && key[6] <= '8' && !key[7]) {
            int p = key[6] - '1';
            c->pguid[p][0] = 0; c->pnone[p] = 0;
            if (!_stricmp(val, "none")) c->pnone[p] = 1; else if (_stricmp(val, "auto")) snprintf(c->pguid[p], sizeof c->pguid[0], "%s", val);
        } else if (sect == 3) {
            if (!_stricmp(key, "player")) c->kb_player = !_stricmp(val, "auto") ? -2 : !_stricmp(val, "none") ? -1 : atoi(val) >= 1 && atoi(val) <= 8 ? atoi(val) - 1 : -2;
            else if (!_stricmp(key, "mouse_camera")) c->mouse_cam = parse_bool(val);            /* [Recomps#1] */
            else if (!_stricmp(key, "mouse_sensitivity")) { float v = (float)atof(val); if (v > 0.01f && v <= 20.0f) c->mouse_sens = v; }
            else if (!_stricmp(key, "mouse_invert_y")) c->mouse_inv = parse_bool(val);
            else for (int i = 0; i < KB_N; i++) if (!_stricmp(key, g_kbn[i])) c->kb_vk[i] = parse_vk(val, g_kbn[i], c->kb_vk[i]);
        } else if (sect == 5) {
            int b = parse_pro_btn(key), ok = 0;
            if (b >= 0 && b < 16) {
                uint16_t m = parse_pad_mask(val, &ok);
                if (ok) c->pad_map[b] = m;
            }
        }
    }
}
static char *read_file(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)n + 2);
    size_t got = b ? fread(b, 1, (size_t)n, f) : 0;
    fclose(f);
    if (!b) return NULL;
    b[got] = 0; if (len) *len = got;
    return b;
}
static ULONGLONG file_mtime(const char *path) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &a)) return 0;
    return ((ULONGLONG)a.ftLastWriteTime.dwHighDateTime << 32) | a.ftLastWriteTime.dwLowDateTime;
}
static void cfg_path(char *out) {
    const char *e = getenv("SB_CONFIG");
    if (e && e[0]) { snprintf(out, MAX_PATH, "%s", e); return; }
    const char *d = getenv("SB_DATA");      /* [storybook] the launcher's data folder, as graphics.ini (gfx_options.c opt_path) */
    if (d && d[0]) { snprintf(out, MAX_PATH, "%s\\config\\controllers.ini", d); return; }
    char exe[MAX_PATH], tmp[MAX_PATH];
    GetModuleFileNameA(NULL, exe, MAX_PATH);
    char *s = strrchr(exe, '\\'), *s2 = strrchr(exe, '/');      /* [storybook] '/' on Linux too, as gfx_options.c opt_path */
    if (s2 > s) s = s2;
    if (s) *s = 0;
    snprintf(tmp, sizeof tmp, "%s\\..\\config\\controllers.ini", exe);
    if (!_fullpath(out, tmp, MAX_PATH)) snprintf(out, MAX_PATH, "%s", tmp);
}
static void make_dirs(const char *file) {
    char b[MAX_PATH];
    snprintf(b, sizeof b, "%s", file);
    for (char *p = b + 3; *p; p++) if (*p == '\\' || *p == '/') { *p = 0; CreateDirectoryA(b, NULL); *p = '\\'; }
}
static int has_section(const char *text, const char *name) {
    size_t nl = strlen(name);
    if ((unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) text += 3;
    for (const char *p = text; *p; ) {
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '[' && !_strnicmp(p + 1, name, nl) && p[1 + nl] == ']') return 1;
        while (*p && *p != '\n') p++;
        if (*p == '\n') p++;
    }
    return 0;
}
static void cfg_ensure_keyboard_section(const char *path) {      /* a partial file written by the launcher / RecompLauncher before first run lacks [keyboard] */
    size_t len = 0;
    char *text = read_file(path, &len);
    if (!text) return;
    if (!has_section(text, "keyboard")) {
        FILE *f = fopen(path, "ab");
        if (f) {
            if (len && text[len - 1] != '\n') fwrite("\r\n", 1, 2, f);
            for (int k = has_section(text, "players"); k < 2; k++) {     /* only the missing sections: a second [players] or [controller], read last, would undo the user's */
                const char *sec = strstr(g_default_ini, k ? "\r\n[keyboard]\r\n" : "\r\n[players]\r\n") + 2, *end = strstr(sec, "\r\n[");
                fwrite("\r\n", 1, 2, f);
                fwrite(sec, 1, end ? (size_t)(end - sec) : strlen(sec), f);
            }
            fclose(f);
            say("nn::pad: added missing [keyboard] defaults to %s\n", path);
        }
    }
    free(text);
}
static void cfg_load(int first) {                 /* lock held */
    static Cfg n;
    char *text;
    if (first) cfg_path(g_cfg.path);
    if (!g_cfg.path[0]) cfg_path(g_cfg.path);
    if (first && !file_mtime(g_cfg.path)) {
        make_dirs(g_cfg.path);
        FILE *f = fopen(g_cfg.path, "wb");
        if (f) { fwrite(g_default_ini, 1, strlen(g_default_ini), f); fclose(f); say("nn::pad: wrote the default %s\n", g_cfg.path); }
    } else if (first && !getenv("SB_CONFIG")) {
        cfg_ensure_keyboard_section(g_cfg.path);
    }
    cfg_defaults(&n);
    text = read_file(g_cfg.path, NULL);
    ULONGLONG mt = file_mtime(g_cfg.path);
    if (text) { cfg_parse(&n, text); free(text); }
    strcpy(n.path, g_cfg.path);
    n.mtime = mt;
    for (int i = 0; i < KB_N; i++) for (int j = i + 1; j < KB_N; j++) for (int k = 0; k < 4; k++) {     /* [storybook] a key that does two things */
        int x = n.kb_vk[i] >> (k & 1) * 8 & 0xff;
        if (x && x == (n.kb_vk[j] >> (k >> 1) * 8 & 0xff)) say("nn::pad: [keyboard] key 0x%02x is bound to both %s and %s\n", x, g_kbn[i], g_kbn[j]);
    }
    {   const char *l = getenv("SB_PAD_LAYOUT");
        if (l && l[0]) n.def.layout = !_stricmp(l, "label") || !_stricmp(l, "labels") ? 1 : 0; }
    if (first || memcmp(g_cfg.kb_vk, n.kb_vk, sizeof n.kb_vk) || memcmp(g_cfg.pad_map, n.pad_map, sizeof n.pad_map) ||
        g_cfg.mouse_cam != n.mouse_cam || g_cfg.def.layout != n.def.layout || g_cfg.prompts != n.prompts)
        g_bind_gen++;
    g_cfg = n;
}

/* ================================================================ devices */
static const DevCfg *dev_cfg(const Dev *d) { for (int i = 0; i < g_cfg.ndev; i++) if (!_stricmp(g_cfg.dev[i].guid, d->guid)) return &g_cfg.dev[i]; return NULL; }
static float eff_f(const Dev *d, size_t off, float def) {
    const DevCfg *c = dev_cfg(d);
    float v = c ? *(const float *)((const char *)c + off) : -1.0f;
    (void)def;
    return v >= 0 ? v : *(const float *)((const char *)&g_cfg.def + off);
}
#define EFF(d, field) eff_f(d, offsetof(DevCfg, field), 0)
static int eff_layout(const Dev *d) {
    const DevCfg *c = dev_cfg(d);
    int l = c && c->layout >= 0 ? c->layout : g_cfg.def.layout;
    if (l == 2) l = d->gtype == SDL_GAMEPAD_TYPE_GAMECUBE;
    return l;
}
static int eff_rumble(const Dev *d) { const DevCfg *c = dev_cfg(d); return c && c->rumble >= 0 ? c->rumble : g_cfg.def.rumble; }

static int slot_usable(int p, const char *guid) {            /* configured reservations */
    if (g_cfg.pnone[p]) return 0;
    if (g_cfg.pguid[p][0] && _stricmp(g_cfg.pguid[p], guid)) return 0;
    return 1;
}
static int slot_taken(int p) { for (int i = 0; i < MAXDEV; i++) if (g_dev[i].used && !g_dev[i].ignored && g_dev[i].slot == p) return 1; return 0; }
static int assign_slot(const Dev *d) {
    for (int p = 0; p < 8; p++) if (g_cfg.pguid[p][0] && !_stricmp(g_cfg.pguid[p], d->guid) && !slot_taken(p)) return p;
    for (int i = 0; i < g_mem_n; i++) {
        int p = g_mem[i].slot;
        if (!_stricmp(g_mem[i].guid, d->guid) && !slot_taken(p) && slot_usable(p, d->guid) && (p != g_kb_slot || g_kb_shared)) return p;
    }
    for (int p = 0; p < 8; p++) if (!slot_taken(p) && slot_usable(p, d->guid) && !g_cfg.pguid[p][0] && (p != g_kb_slot || g_kb_shared)) return p;
    return -1;
}
static void remember(const char *guid, int slot) {
    int i;
    for (i = 0; i < g_mem_n; i++) if (!_stricmp(g_mem[i].guid, guid)) break;
    if (i == g_mem_n) { if (g_mem_n == 32) return; g_mem_n++; snprintf(g_mem[i].guid, sizeof g_mem[0].guid, "%s", guid); }
    g_mem[i].slot = slot;
}
static void apply_player_index(Dev *d) {
    static const Uint8 col[8][3] = {{0, 80, 255}, {255, 30, 30}, {30, 200, 30}, {255, 200, 0}, {200, 0, 255}, {0, 220, 220}, {255, 120, 0}, {255, 255, 255}};
    if (!d->gp || d->slot < 0) return;
    SDL_SetGamepadPlayerIndex(d->gp, d->slot);
    SDL_SetGamepadLED(d->gp, col[d->slot][0], col[d->slot][1], col[d->slot][2]);
}
static const char *type_name(int t) {
    static const char *const n[] = {"unknown", "standard", "Xbox 360", "Xbox One", "PS3", "PS4", "PS5", "Switch Pro", "Joy-Con left", "Joy-Con right", "Joy-Con pair", "GameCube"};
    return t >= 0 && t < (int)(sizeof n / sizeof n[0]) ? n[t] : "other";
}
static int dev_vid(const Dev *d) { return d->gp ? SDL_GetGamepadVendor(d->gp) : d->js ? SDL_GetJoystickVendor(d->js) : 0; }
static int dev_pid(const Dev *d) { return d->gp ? SDL_GetGamepadProduct(d->gp) : d->js ? SDL_GetJoystickProduct(d->js) : 0; }
static int is_steam_virtual_pad(const Dev *d) { return dev_vid(d) == 0x28de && dev_pid(d) == 0x11ff; }
static int is_steam_deck_pad(const Dev *d) { return d->gp && dev_vid(d) == 0x28de && dev_pid(d) == 0x1205; }
static int guid_pinned(const char *guid) {
    for (int p = 0; p < 8; p++) if (g_cfg.pguid[p][0] && !_stricmp(g_cfg.pguid[p], guid)) return 1;
    return 0;
}
static void dev_add(SDL_JoystickID id) {
    Dev *d = NULL;
    for (int i = 0; i < MAXDEV && !d; i++) if (!g_dev[i].used) d = &g_dev[i];
    if (!d) return;
    memset(d, 0, sizeof *d);
    d->used = 1; d->id = id; d->slot = -1;
    d->virt = SDL_IsJoystickVirtual(id);
    SDL_GUIDToString(SDL_GetJoystickGUIDForID(id), d->guid, sizeof d->guid);
    snprintf(d->name, sizeof d->name, "%s", SDL_GetJoystickNameForID(id) ? SDL_GetJoystickNameForID(id) : "?");
    if (g_only_virtual && !d->virt) { d->ignored = 1; return; }
    if (SDL_IsGamepad(id)) { d->gp = SDL_OpenGamepad(id); if (d->gp) d->js = SDL_GetGamepadJoystick(d->gp); }
    else d->js = SDL_OpenJoystick(id);
    if (!d->js) { d->ignored = 1; return; }
    d->nbtn = SDL_GetNumJoystickButtons(d->js); d->naxes = SDL_GetNumJoystickAxes(d->js); d->nhats = SDL_GetNumJoystickHats(d->js);
    for (int i = 0; i < g_cfg.nignore; i++) if (!_stricmp(g_cfg.ignore[i], d->guid)) { d->ignored = 1; say("nn::pad: ignored \"%s\" %s (ignore = in controllers.ini)\n", d->name, d->guid); SDL_CloseJoystick(d->js); if (d->gp) SDL_CloseGamepad(d->gp); d->js = NULL; d->gp = NULL; return; }
    if (!d->gp && (!strncmp(d->name, "0x", 2) || d->naxes < 2 || d->nbtn < 4)) {       /* "0xVID/0xPID" is SDL's name for a HID device without a product string: not a pad */ d->ignored = 1; say("nn::pad: ignored \"%s\" %s: no mapping and only %d axes / %d buttons\n", d->name, d->guid, d->naxes, d->nbtn); SDL_CloseJoystick(d->js); d->js = NULL; return; }
    if (d->gp) {
        d->gtype = SDL_GetGamepadType(d->gp);
        d->has_accel = SDL_GamepadHasSensor(d->gp, SDL_SENSOR_ACCEL); d->has_gyro = SDL_GamepadHasSensor(d->gp, SDL_SENSOR_GYRO);
        if (d->has_accel) SDL_SetGamepadSensorEnabled(d->gp, SDL_SENSOR_ACCEL, true);
        if (d->has_gyro) SDL_SetGamepadSensorEnabled(d->gp, SDL_SENSOR_GYRO, true);
    }
    /* When both Steam Virtual Gamepad (0x28de:0x11ff, no IMU) and the physical Steam Deck (0x28de:0x1205, with IMU)
     * are visible to SDL3, keep only the physical Steam Deck so it owns player 1 with native gyro and no phantom 2P. */
    if (is_steam_virtual_pad(d) && !guid_pinned(d->guid)) {
        for (int i = 0; i < MAXDEV; i++) if (&g_dev[i] != d && g_dev[i].used && !g_dev[i].ignored && is_steam_deck_pad(&g_dev[i])) {
            d->ignored = 1;
            say("nn::pad: ignored \"%s\" %s (physical Steam Deck already connected)\n", d->name, d->guid);
            if (d->gp) SDL_CloseGamepad(d->gp); else SDL_CloseJoystick(d->js);
            d->gp = NULL; d->js = NULL;
            return;
        }
    } else if (is_steam_deck_pad(d)) {
        for (int i = 0; i < MAXDEV; i++) if (&g_dev[i] != d && g_dev[i].used && !g_dev[i].ignored && is_steam_virtual_pad(&g_dev[i]) && !guid_pinned(g_dev[i].guid)) {
            say("nn::pad: replacing \"%s\" (slot %d) with physical Steam Deck \"%s\"\n", g_dev[i].name, g_dev[i].slot + 1, d->name);
            if (g_dev[i].gp) SDL_CloseGamepad(g_dev[i].gp); else if (g_dev[i].js) SDL_CloseJoystick(g_dev[i].js);
            g_dev[i].gp = NULL; g_dev[i].js = NULL; g_dev[i].slot = -1; g_dev[i].ignored = 1;
        }
    }
    d->wireless = SDL_GetJoystickConnectionState(d->js) == SDL_JOYSTICK_CONNECTION_WIRELESS;
    d->slot = assign_slot(d);
    if (d->slot >= 0) { remember(d->guid, d->slot); apply_player_index(d); }
    say("nn::pad: connected \"%s\" (%s, %s%s) GUID %s -> %s", d->name, d->gp ? "gamepad" : "joystick WITHOUT mapping (guessed layout)", d->gp ? type_name(d->gtype) : "raw",
        d->has_gyro ? ", gyro" : "", d->guid, d->slot >= 0 ? "player " : "no free slot\n");
    if (d->slot >= 0) say("%d\n", d->slot + 1);
}
static void dev_remove(Dev *d) {
    if (d->used && !d->ignored) {
        if (d->gp) { SDL_RumbleGamepad(d->gp, 0, 0, 0); SDL_CloseGamepad(d->gp); } else if (d->js) SDL_CloseJoystick(d->js);
        say("nn::pad: disconnected \"%s\" (player %d)\n", d->name, d->slot + 1);
    }
    memset(d, 0, sizeof *d);
}
static void reassign_all(void) {                  /* [players] changed in the file */
    for (int i = 0; i < MAXDEV; i++) if (g_dev[i].used && !g_dev[i].ignored) g_dev[i].slot = -1;
    for (int i = 0; i < MAXDEV; i++) if (g_dev[i].used && !g_dev[i].ignored) {
        g_dev[i].slot = assign_slot(&g_dev[i]);
        if (g_dev[i].slot >= 0) { remember(g_dev[i].guid, g_dev[i].slot); apply_player_index(&g_dev[i]); }
        say("nn::pad: \"%s\" -> player %d\n", g_dev[i].name, g_dev[i].slot + 1);
    }
}
#define RUMBLE_MIN_MS   40                        /* <= 25 Hz: avoids flooding synchronous HIDAPI Steam Deck USB EP0 rumble reports */
#define RUMBLE_SURGE_MS   12                      /* a big upward jump goes out sooner: a hit whose small ramp-in started the motors would else lose its peak in the 40 ms window */
#define RUMBLE_SURGE_STEP 8192                    /* ~12.5% of 65535 up on either motor */
#define RUMBLE_DEADBAND 512                       /* ~0.8% of 65535: skip tiny waveform jitter while motors are already running */
static int rumble_diff(Uint16 a, Uint16 b) { return a > b ? (int)(a - b) : (int)(b - a); }
static int rumble_surge(Uint16 rl, Uint16 rh, Uint16 prev_l, Uint16 prev_h) {
    return (int)rl - (int)prev_l >= RUMBLE_SURGE_STEP || (int)rh - (int)prev_h >= RUMBLE_SURGE_STEP;
}
static void dev_rumble_send(Dev *d, Uint16 rl, Uint16 rh, ULONGLONG now) {     /* lock held */
    d->rl = rl; d->rh = rh; d->rpend = 0; d->rsent = now;
    if (d->gp) SDL_RumbleGamepad(d->gp, rl, rh, rl || rh ? 30000 : 0);
    else if (d->js) SDL_RumbleJoystick(d->js, rl, rh, rl || rh ? 30000 : 0);
}
static void dev_rumble_flush(Dev *d, ULONGLONG now) {                          /* lock held */
    if (!d->rpend || (!d->gp && !d->js) || g_cfg.input == 1) return;
    Uint16 rl = d->rwant_l, rh = d->rwant_h;
    ULONGLONG dt = now >= d->rsent ? now - d->rsent : 0;
    if (dt < (rumble_surge(rl, rh, d->rl, d->rh) ? RUMBLE_SURGE_MS : RUMBLE_MIN_MS)) return;
    int active = rl || rh, was = d->rl || d->rh;
    if (!active && !was) { d->rpend = 0; return; }
    if (active && was && rumble_diff(rl, d->rl) < RUMBLE_DEADBAND && rumble_diff(rh, d->rh) < RUMBLE_DEADBAND) {
        if (dt > 20000) dev_rumble_send(d, rl, rh, now);
        else d->rpend = 0;
        return;
    }
    dev_rumble_send(d, rl, rh, now);
}
static uint64_t dev_buttons(const Dev *d);
static void poll_devices(int scan_hotplug) {      /* lock held */
    ULONGLONG now = GetTickCount64();
    SDL_UpdateJoysticks();
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    int any_dev = 0;
    for (int i = 0; i < MAXDEV; i++) if (g_dev[i].used && !g_dev[i].ignored) { any_dev = 1; break; }
    if (scan_hotplug || !any_dev || now - g_last_scan_ms >= 250) {
        int n = 0;
        g_last_scan_ms = now;
        SDL_JoystickID *ids = SDL_GetJoysticks(&n);
        for (int i = 0; i < MAXDEV; i++) {
            int alive = 0;
            if (!g_dev[i].used) continue;
            for (int k = 0; k < n && ids; k++) if (ids[k] == g_dev[i].id) alive = 1;
            if (!alive) dev_remove(&g_dev[i]);
        }
        for (int k = 0; k < n && ids; k++) {
            int have = 0;
            for (int i = 0; i < MAXDEV; i++) if (g_dev[i].used && g_dev[i].id == ids[k]) have = 1;
            if (!have) dev_add(ids[k]);
        }
        SDL_free(ids);
        for (int i = 0; i < MAXDEV; i++) if (g_dev[i].used && !g_dev[i].ignored && g_dev[i].slot < 0) {      /* a slot may have been freed */
            g_dev[i].slot = assign_slot(&g_dev[i]);
            if (g_dev[i].slot >= 0) { remember(g_dev[i].guid, g_dev[i].slot); apply_player_index(&g_dev[i]); say("nn::pad: \"%s\" -> player %d\n", g_dev[i].name, g_dev[i].slot + 1); }
        }
    }
    if (!slot_taken(0) && !g_cfg.pnone[0] && !g_cfg.pguid[0][0] && (g_kb_slot != 0 || g_kb_shared)) {
        if (!g_p1_empty) {
            g_p1_empty = 1;
            for (int i = 0; i < MAXDEV; i++) {
                Dev *d = &g_dev[i];
                if (d->used && !d->ignored && d->slot > 0 && !d->dropped) d->handover_btn = dev_buttons(d);
            }
        } else {
            for (int i = 0; i < MAXDEV; i++) {
                Dev *d = &g_dev[i];
                if (!d->used || d->ignored || d->slot <= 0 || d->dropped) continue;
                if (g_cfg.pguid[d->slot][0] && !_stricmp(g_cfg.pguid[d->slot], d->guid)) continue;      /* pinned to its slot */
                uint64_t btn = dev_buttons(d);
                uint64_t newly = btn & ~d->handover_btn;
                d->handover_btn = btn;
                if (!newly) continue;
                say("nn::pad: player 1 has no pad; \"%s\" pressed a button: player %d -> player 1\n", d->name, d->slot + 1);
                if (d->rl || d->rh) dev_rumble_send(d, 0, 0, now);
                d->rpend = 0;
                d->slot = 0; remember(d->guid, 0); apply_player_index(d);
                g_p1_empty = 0;
                break;
            }
        }
    } else {
        g_p1_empty = 0;
    }
    for (int i = 0; i < MAXDEV; i++) if (g_dev[i].used && !g_dev[i].ignored) dev_rumble_flush(&g_dev[i], now);
}
static void check_config(int force) {             /* lock held */
    ULONGLONG now = GetTickCount64();
    if (!force && now - g_last_cfg_check < 1000) return;
    g_last_cfg_check = now;
    ULONGLONG mt = file_mtime(g_cfg.path);
    if (!mt || mt == g_cfg.mtime) return;
    char before[8][40]; int bn[8];
    memcpy(before, g_cfg.pguid, sizeof before); memcpy(bn, g_cfg.pnone, sizeof bn);
    cfg_load(0);
    say("nn::pad: %s changed, reloaded\n", g_cfg.path);
    if (memcmp(before, g_cfg.pguid, sizeof before) || memcmp(bn, g_cfg.pnone, sizeof bn)) reassign_all();
}

int nnpad_init(void) {
    lock();
    if (g_inited) { unlock(); return g_sdl_ok; }
    g_inited = 1;
    g_init_ms = GetTickCount64();
    QueryPerformanceFrequency(&g_qpf);
    cfg_load(1);
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");     /* the game's own focus rule decides (nnhid.c devices_live) */
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    if (!SDL_Init(SDL_INIT_GAMEPAD | SDL_INIT_JOYSTICK | SDL_INIT_EVENTS)) { printf("nn::pad: SDL_Init failed: %s\n", SDL_GetError()); unlock(); return 0; }
    SDL_SetJoystickEventsEnabled(false); SDL_SetGamepadEventsEnabled(false);       /* state is read directly; events would only fill a queue */
    g_sdl_ok = 1;
    poll_devices(1);
    say("nn::pad: SDL %d.%d.%d ready (no video); %s\n", SDL_GetVersion() / 1000000, SDL_GetVersion() / 1000 % 1000, SDL_GetVersion() % 1000, g_cfg.path);
    unlock();
    return 1;
}
void nnpad_poll(int force) {
    LARGE_INTEGER t;
    if (!g_sdl_ok) return;
    QueryPerformanceCounter(&t);
    if (!force && (t.QuadPart - g_last_poll.QuadPart) * 250 < g_qpf.QuadPart) return;      /* 4 ms (250 Hz): matches Steam Deck HID cadence and cuts SDL_UpdateJoysticks contention */
    lock();
    g_last_poll = t;
    if (g_cfg.input != 1) poll_devices(force);
    check_config(force);
    unlock();
}

/* ================================================================ state */
static float src_val(const Dev *d, Src s) {
    int rawdev = s.raw || !d->gp;
    switch (s.kind) {
    case SK_BTN: return rawdev ? SDL_GetJoystickButton(d->js, s.idx) : SDL_GetGamepadButton(d->gp, (SDL_GamepadButton)s.idx);
    case SK_HAT: return (SDL_GetJoystickHat(d->js, s.idx >> 4) & (s.idx & 15)) != 0;
    case SK_AXP: case SK_AXN: case SK_AXF: {
        Sint16 r = rawdev ? SDL_GetJoystickAxis(d->js, s.idx) : SDL_GetGamepadAxis(d->gp, (SDL_GamepadAxis)s.idx);
        float v = r >= 0 ? r / 32767.0f : r / 32768.0f;
        return s.kind == SK_AXP ? (v > 0 ? v : 0) : s.kind == SK_AXN ? (v < 0 ? -v : 0) : v;
    }
    }
    return 0;
}
static Src mk(int kind, int idx, int raw) { Src s; s.kind = (unsigned char)kind; s.raw = (unsigned char)raw; s.idx = (short)idx; return s; }
static int def_map(const Dev *d, int labels, int b, Src *o) {          /* the built-in default sources of a Pro button */
    int n = 0;
    if (d->gp) {
        static const int face[4] = {SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH};
        static const int pos[4] = {1, 0, 3, 2};                         /* south -> B, east -> A, west -> Y, north -> X */
        for (int i = 0; i < 4; i++) {
            int target = pos[i];
            if (labels) {      /* [Recomps#1] finding 148: a PlayStation pad's symbols count as the letters in their place on an Xbox pad (Cross = A) */
                SDL_GamepadButtonLabel l = SDL_GetGamepadButtonLabel(d->gp, (SDL_GamepadButton)face[i]);
                target = l == SDL_GAMEPAD_BUTTON_LABEL_A || l == SDL_GAMEPAD_BUTTON_LABEL_CROSS ? 0 : l == SDL_GAMEPAD_BUTTON_LABEL_B || l == SDL_GAMEPAD_BUTTON_LABEL_CIRCLE ? 1
                       : l == SDL_GAMEPAD_BUTTON_LABEL_X || l == SDL_GAMEPAD_BUTTON_LABEL_SQUARE ? 2 : l == SDL_GAMEPAD_BUTTON_LABEL_Y || l == SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE ? 3 : pos[i];
            }
            if (target == b) o[n++] = mk(SK_BTN, face[i], 0);
        }
        switch (b) {
        case 4: o[n++] = mk(SK_BTN, SDL_GAMEPAD_BUTTON_LEFT_STICK, 0); break;
        case 5: o[n++] = mk(SK_BTN, SDL_GAMEPAD_BUTTON_RIGHT_STICK, 0); break;
        case 6: o[n++] = mk(SK_BTN, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, 0); break;
        case 7: o[n++] = mk(SK_BTN, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, 0); break;
        case 8: o[n++] = mk(SK_AXP, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 0); break;
        case 9: o[n++] = mk(SK_AXP, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 0); break;
        case 10: o[n++] = mk(SK_BTN, SDL_GAMEPAD_BUTTON_START, 0); break;
        case 11: o[n++] = mk(SK_BTN, SDL_GAMEPAD_BUTTON_BACK, 0); break;
        case 12: o[n++] = mk(SK_BTN, SDL_GAMEPAD_BUTTON_DPAD_LEFT, 0); break;
        case 13: o[n++] = mk(SK_BTN, SDL_GAMEPAD_BUTTON_DPAD_UP, 0); break;
        case 14: o[n++] = mk(SK_BTN, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, 0); break;
        case 15: o[n++] = mk(SK_BTN, SDL_GAMEPAD_BUTTON_DPAD_DOWN, 0); break;
        }
        return n;
    }
    {   /* an unmapped joystick: buttons in the usual DirectInput order, hat 0 = d-pad (a guess; --pad-map fixes it) */
        static const signed char btn[12] = {1, 0, 3, 2, 6, 7, 8, 9, 11, 10, 4, 5};      /* raw button k acts as Pro button btn[k]... inverted below */
        for (int k = 0; k < 12; k++) if (btn[k] == b) o[n++] = mk(SK_BTN, k, 1);
        if (b >= 12) o[n++] = mk(SK_HAT, b == 12 ? 8 : b == 13 ? 1 : b == 14 ? 2 : 4, 1);
        return n;
    }
}
static int stick_src(const Dev *d, int i, Src *s) {
    const DevCfg *c = dev_cfg(d);
    if (c && c->has_axis[i]) { *s = c->axis[i]; return 1; }
    *s = d->gp ? mk(SK_AXF, i, 0) : mk(SK_AXF, i, 1);
    if (!d->gp && i >= 2 && d->naxes >= 6) *s = mk(SK_AXF, i == 2 ? 2 : 3, 1);
    return d->gp || d->naxes > i;
}
static void sensors(const Dev *d, NnPadState *o) {
    float a[3], g[3];
    o->accel[2] = -1.0f;
    if (!d->gp || !d->has_accel || !d->has_gyro) return;
    if (!SDL_GetGamepadSensorData(d->gp, SDL_SENSOR_ACCEL, a, 3) || !SDL_GetGamepadSensorData(d->gp, SDL_SENSOR_GYRO, g, 3)) return;
    /* SDL: x right, y up, z towards the viewer, gravity reads +z when the pad lies face up. The record at rest of nnhid.c is (0, 0, -1)
     * for a pad lying face up, so the Nintendo frame is taken as SDL's turned 180 degrees about y: (x, y, z) -> (-x, y, -z). */
    o->has_motion = 1;
    o->accel[0] = -a[0] / SDL_STANDARD_GRAVITY; o->accel[1] = a[1] / SDL_STANDARD_GRAVITY; o->accel[2] = -a[2] / SDL_STANDARD_GRAVITY;
    o->gyro[0] = -g[0] / 6.2831853f; o->gyro[1] = g[1] / 6.2831853f; o->gyro[2] = -g[2] / 6.2831853f;
}
static uint64_t dev_buttons(const Dev *d) {               /* lock held */
    float trig = EFF(d, trig);
    const DevCfg *dc = dev_cfg(d);
    int labels = eff_layout(d);
    uint64_t buttons = 0;
    for (int b = 0; b < 16; b++) {
        Src s[4]; int n;
        if (dc && dc->nmap[b] >= 0) { n = dc->nmap[b]; memcpy(s, dc->map[b], sizeof s); } else n = def_map(d, labels, b, s);
        for (int k = 0; k < n; k++) {
            float x = src_val(d, s[k]);
            int axis = s[k].kind == SK_AXP || s[k].kind == SK_AXN || s[k].kind == SK_AXF;
            float thr = axis && (b == 8 || b == 9 || (!s[k].raw && s[k].idx >= 4)) ? trig : 0.5f;
            if (x > 0 && x >= thr) buttons |= 1ull << b;
        }
    }
    return buttons;
}
static void dev_state_raw(Dev *d, NnPadState *o) {        /* lock held: hardware + layout + [device] mapping, before [controller] remap */
    float dz = EFF(d, dz), outer = EFF(d, outer);
    const DevCfg *dc = dev_cfg(d);
    float v[4];
    memset(o, 0, sizeof *o);
    o->wired = !d->wireless;
    o->buttons = dev_buttons(d);
    for (int i = 0; i < 4; i++) {
        Src s;
        v[i] = stick_src(d, i, &s) ? src_val(d, s) : 0;
        /* [storybook] an unmapped joystick's axis drives a stick only once it has been near the centre: a mouse receiver that
         * presents itself as a joystick (a Swiftpoint Z3: five axes resting at -32768) otherwise held both sticks pushed */
        if (!d->gp) { if (fabsf(v[i]) < 0.25f) d->armed |= 1 << i; if (!(d->armed >> i & 1)) v[i] = 0; }
        if (i & 1) v[i] = -v[i];                             /* SDL: down is positive; the Npad: up is positive */
        if (dc && dc->inv[i]) v[i] = -v[i];
        if (v[i] > 1) v[i] = 1; if (v[i] < -1) v[i] = -1;
    }
    for (int st = 0; st < 2; st++) {
        float x = v[st * 2], y = v[st * 2 + 1], m = sqrtf(x * x + y * y), k = 0;
        int *px = st ? &o->rx : &o->lx, *py = st ? &o->ry : &o->ly;
        if (m > dz && m > 0) {
            float mm = (m - dz) / (outer > dz + 0.01f ? outer - dz : 0.01f);
            k = (mm > 1 ? 1 : mm) / m;
        }
        *px = (int)(x * k * 32767.0f + (x * k >= 0 ? 0.5f : -0.5f)); *py = (int)(y * k * 32767.0f + (y * k >= 0 ? 0.5f : -0.5f));
    }
    sensors(d, o);
}
static uint64_t remap_buttons_locked(uint64_t raw) {      /* lock held */
    uint64_t out = 0;
    uint16_t lo = (uint16_t)(raw & 0xffffu);
    for (int b = 0; b < 16; b++) if (lo & g_cfg.pad_map[b]) out |= 1ull << b;
    return out;
}
static void dev_state(Dev *d, NnPadState *o) {            /* lock held: remapped state seen by the game */
    dev_state_raw(d, o);
    o->buttons = remap_buttons_locked(o->buttons);
}
static Dev *dev_of(int player) { for (int i = 0; i < MAXDEV; i++) if (g_dev[i].used && !g_dev[i].ignored && g_dev[i].slot == player) return &g_dev[i]; return NULL; }

uint64_t nnpad_remap_buttons(uint64_t raw) {
    lock(); if (!g_cfg.path[0]) cfg_load(1);
    uint64_t out = remap_buttons_locked(raw);
    unlock();
    return out;
}
int nnpad_present(int player) {
    int r = 0;
    if (!g_sdl_ok || player < 0 || player > 7) return 0;
    nnpad_poll(0);
    lock();
    if (g_cfg.input != 1) {          /* [Recomps#1] input = keyboard: no pads (config reload still runs above) */
        Dev *d = dev_of(player);
        if (d && d->dropped) { NnPadState s; dev_state_raw(d, &s); if (s.buttons) d->dropped = 0; }
        r = d && !d->dropped;
    }
    unlock();
    return r;
}
int nnpad_get(int player, NnPadState *out) {
    int r = 0;
    if (!g_sdl_ok || player < 0 || player > 7) return 0;
    nnpad_poll(0);
    lock();
    if (g_cfg.input != 1) {          /* [Recomps#1] input = keyboard (config reload still runs above) */
        Dev *d = dev_of(player);
        if (d && !d->dropped) { dev_state(d, out); r = 1; }
    }
    unlock();
    return r;
}
int nnpad_get_raw(int player, NnPadState *out) {
    int r = 0;
    if (!g_sdl_ok || player < 0 || player > 7 || g_cfg.input == 1) return 0;
    nnpad_poll(0);
    lock();
    Dev *d = dev_of(player);
    if (d && !d->dropped) { dev_state_raw(d, out); r = 1; }
    unlock();
    return r;
}
void nnpad_disconnect(int player) {
    Dev *d;
    lock();
    if ((d = dev_of(player)) != NULL) { d->dropped = 1; if (d->gp) SDL_RumbleGamepad(d->gp, 0, 0, 0); d->rl = d->rh = 0; d->rpend = 0; }
    unlock();
}
void nnpad_rumble(int player, float low, float high) {
    Dev *d;
    if (!g_sdl_ok || player < 0 || player > 7) return;
    lock();
    if ((d = dev_of(player)) != NULL && (d->gp || d->js) && g_cfg.input != 1) {        /* [Recomps#1] input = keyboard: pads stay still */
        float s = eff_rumble(d) ? EFF(d, rstr) : 0.0f;
        float l = low * s, h = high * s;
        Uint16 rl = (Uint16)(l >= 1 ? 65535 : l <= 0 ? 0 : (int)(l * 65535.0f)), rh = (Uint16)(h >= 1 ? 65535 : h <= 0 ? 0 : (int)(h * 65535.0f));
        ULONGLONG now = GetTickCount64(), dt = now >= d->rsent ? now - d->rsent : 0;
        int active = rl || rh, was = d->rl || d->rh;
        if (!active) {
            d->rpend = 0;
            if (was) dev_rumble_send(d, 0, 0, now);                                    /* stop immediately */
        } else if (!was || dt > 20000) {
            dev_rumble_send(d, rl, rh, now);                                           /* start from rest or keep-alive immediately */
        } else if (dt >= RUMBLE_MIN_MS || (dt >= RUMBLE_SURGE_MS && rumble_surge(rl, rh, d->rl, d->rh))) {
            if (rumble_diff(rl, d->rl) >= RUMBLE_DEADBAND || rumble_diff(rh, d->rh) >= RUMBLE_DEADBAND)
                dev_rumble_send(d, rl, rh, now);
            else d->rpend = 0;
        } else {
            d->rwant_l = rl; d->rwant_h = rh; d->rpend = 1;                            /* coalesce rapid HD-rumble updates until the window elapses */
        }
    }
    unlock();
}

/* ================================================================ keyboard */
static int env_kb(void) { const char *k = getenv("SB_KEYBOARD_PLAYER"); return k && k[0] ? atoi(k) : -1; }   /* -1 unset; 0 none; 1..8 */
int nnpad_keyboard_player(void) {
    int r;
    lock();
    if (g_kb_slot == -3) {
        int e = env_kb();
        if (!g_cfg.path[0]) cfg_load(1);
        if (e >= 0) g_kb_slot = e == 0 ? -1 : e <= 8 ? e - 1 : -1;
        else if (g_cfg.input == 2) g_kb_slot = -1;                /* [Recomps#1] input = controller: no keyboard, no mouse camera */
        else if (g_cfg.kb_player == -1) g_kb_slot = -1;
        else if (g_cfg.kb_player >= 0) { g_kb_slot = g_cfg.kb_player; g_kb_shared = 1; }
        else { g_kb_slot = 0; g_kb_shared = 1; }
        /* [Recomps#1] auto = player 1, merged with player 1's pad (and a 1..8 player merges with that player's pad, as the
         * file says). Upstream gave auto the first slot no pad had at start: with a pad connected that was player 2, which
         * Bayonetta 2, a one-player game, never reads (keys did nothing). Pads keep taking the keyboard's slot (g_kb_shared),
         * so the 1.5 s wait for late pads before choosing the keyboard's slot is gone too. */
        if (g_kb_slot >= 0) say("nn::pad: keyboard = player %d\n", g_kb_slot + 1); else say("nn::pad: keyboard = nobody\n");
    }
    r = g_kb_slot;
    unlock();
    return r;
}
int nnpad_mouse_cfg(float *sens, int *invert) {      /* [Recomps#1] mouse_camera on? (+ its sensitivity, invert-y) */
    if (!g_inited) { lock(); if (!g_cfg.path[0]) { cfg_load(1); } unlock(); }
    if (sens) *sens = g_cfg.mouse_sens > 0 ? g_cfg.mouse_sens : 1.0f;
    if (invert) *invert = g_cfg.mouse_inv;
    return g_cfg.mouse_cam;
}
/* [Recomps#1] button_prompts of [general] -> 1 switch, 2 playstation, 3 xbox, 4 keyboard. auto: the keyboard when it was used
 * last, else the SDL gamepad type of player 1's pad (else of the first pad) at the moment of the call, the keyboard without
 * one. prompts.c asks all the time; nnfs.c once, when it sets up the RomFS mods at the first file access. Scripted runs (SB_SEQ) and the XInput backend never read pads, so auto means switch there. */
/* [storybook] the PC settings panel (pcmenu.c): [general] button_prompts, as written in the file; a set keeps every other line
 * and counts at once. 0 = not written. */
const char *nnpad_prompts_setting(void) {
    lock(); if (!g_cfg.path[0]) cfg_load(1); const char *s = g_prompts_name[g_cfg.prompts]; unlock();
    return s;
}
static int line_is_section(const char *s, size_t len, const char *want) {
    size_t i = 0, wlen = strlen(want);
    while (i < len && (s[i] == ' ' || s[i] == '\t')) i++;
    if (i >= len || s[i] != '[') return 0;
    i++;
    while (i < len && (s[i] == ' ' || s[i] == '\t')) i++;
    size_t j = i;
    while (j < len && s[j] != ']' && s[j] != '\r' && s[j] != '\n') j++;
    if (j >= len || s[j] != ']') return 0;
    while (j > i && (s[j - 1] == ' ' || s[j - 1] == '\t')) j--;
    return (j - i) == wlen && !_strnicmp(s + i, want, wlen);
}
static int line_starts_section(const char *s, size_t len) {
    size_t i = 0;
    while (i < len && (s[i] == ' ' || s[i] == '\t')) i++;
    return i < len && s[i] == '[';
}
static int line_is_blank(const char *s, size_t len) {
    for (size_t i = 0; i < len; i++) if (s[i] != ' ' && s[i] != '\t' && s[i] != '\r' && s[i] != '\n') return 0;
    return 1;
}
static int cfg_section_key_set(const char *section, const char *key, const char *val) {      /* lock held */
    if (!g_cfg.path[0]) cfg_load(1);
    size_t len = 0, kn = strlen(key), insert_at = 0;
    char *b = read_file(g_cfg.path, &len), tmp[MAX_PATH + 8];
    const char *eol = (!b || !len || memchr(b, '\r', len)) ? "\r\n" : "\n";
    int has_sec = 0, has_key = 0, in_sec = 0;
    /* Pass 1: find [section], existing key(s) in it, and insertion point after its last non-blank line */
    for (size_t s = 0; b && s < len; ) {
        size_t e = s, k = s;
        while (e < len && b[e] != '\n') e++;
        if (e < len) e++;
        if (line_starts_section(b + s, e - s)) {
            in_sec = line_is_section(b + s, e - s, section);
            if (in_sec) { has_sec = 1; insert_at = e; }
        } else if (in_sec) {
            if (!line_is_blank(b + s, e - s)) insert_at = e;
            while (k < e && (b[k] == ' ' || b[k] == '\t')) k++;
            if (e - k > kn && !_strnicmp(b + k, key, kn) && (b[k + kn] == ' ' || b[k + kn] == '\t' || b[k + kn] == '='))
                has_key = 1;
        }
        s = e;
    }
    snprintf(tmp, sizeof tmp, "%s.tmp", g_cfg.path);
    FILE *f = fopen(tmp, "wb");
    int ok = f != NULL, inserted = 0;
    in_sec = 0;
    for (size_t s = 0; f && b && s < len; ) {
        size_t e = s, k = s;
        while (e < len && b[e] != '\n') e++;
        if (e < len) e++;
        if (line_starts_section(b + s, e - s)) in_sec = line_is_section(b + s, e - s, section);
        while (k < e && (b[k] == ' ' || b[k] == '\t')) k++;
        if (in_sec && e - k > kn && !_strnicmp(b + k, key, kn) && (b[k + kn] == ' ' || b[k + kn] == '\t' || b[k + kn] == '=')) {
            const char *le = b[e - 1] != '\n' ? "" : (e - s > 1 && b[e - 2] == '\r') ? "\r\n" : "\n";
            fprintf(f, "%s = %s%s", key, val, le);
        } else {
            fwrite(b + s, 1, e - s, f);
        }
        if (has_sec && !has_key && !inserted && e == insert_at) {
            if (e > 0 && b[e - 1] != '\n') fputs(eol, f);
            fprintf(f, "%s = %s%s", key, val, eol);
            inserted = 1;
        }
        s = e;
    }
    if (f) {
        if (!has_sec) {
            if (len > 0 && b && b[len - 1] != '\n') fputs(eol, f);
            if (len > 0) fputs(eol, f);
            fprintf(f, "[%s]%s%s = %s%s", section, eol, key, val, eol);
        }
        ok = !fclose(f);
    }
    free(b);
    if (ok) ok = MoveFileExA(tmp, g_cfg.path, MOVEFILE_REPLACE_EXISTING) != 0;
    if (ok) g_cfg.mtime = file_mtime(g_cfg.path);
    if (!ok) DeleteFileA(tmp);
    return ok;
}
static int cfg_key_set(const char *key, const char *val) { return cfg_section_key_set("general", key, val); }
int nnpad_prompts_set(const char *val) {
    lock();
    int ok = cfg_key_set("button_prompts", val);
    if (ok) { g_cfg.prompts = prompts_value(val); g_bind_gen++; }
    unlock();
    return ok;
}
/* [storybook] layout (face buttons) */
const char *nnpad_layout_setting(void) {
    lock(); if (!g_cfg.path[0]) cfg_load(1); int l = g_cfg.def.layout; unlock();
    return l == 1 ? "labels" : l == 2 ? "auto" : "positional";
}
int nnpad_layout_set(const char *val) {
    lock();
    int ok = cfg_key_set("layout", val);
    if (ok) { g_cfg.def.layout = !_stricmp(val, "labels") ? 1 : !_stricmp(val, "auto") ? 2 : 0; g_bind_gen++; }
    unlock();
    return ok;
}
/* [storybook] deadzone ([general] stick dead zone), the same way; a [device] deadzone still wins for its pad */
const char *nnpad_deadzone_setting(void) {
    static char buf[16];
    lock();
    if (!g_cfg.path[0]) cfg_load(1);
    float dz = g_cfg.def.dz;
    if (fabsf(dz * 100.0f - roundf(dz * 100.0f)) < 1e-3f) snprintf(buf, sizeof buf, "%.2f", dz);
    else snprintf(buf, sizeof buf, "%.4g", (double)dz);
    unlock();
    return buf;
}
int nnpad_deadzone_set(const char *val) {
    if (!val || !val[0]) return 0;
    char *e = NULL;
    float dz = strtof(val, &e);
    if (e == val || *e || !isfinite(dz) || dz < 0.0f || dz > 0.90f) return 0;
    lock();
    int ok = cfg_key_set("deadzone", val);
    if (ok) g_cfg.def.dz = dz;
    unlock();
    return ok;
}
const char *nnpad_mouse_cam_setting(void) {
    lock(); if (!g_cfg.path[0]) cfg_load(1); const char *s = g_cfg.mouse_cam ? "on" : "off"; unlock();
    return s;
}
int nnpad_mouse_cam_set(const char *val) {
    lock();
    int on = parse_bool(val);
    int ok = cfg_section_key_set("keyboard", "mouse_camera", on ? "on" : "off");
    if (ok) { g_cfg.mouse_cam = on; g_bind_gen++; }
    unlock();
    return ok;
}
const char *nnpad_mouse_inv_setting(void) {
    lock(); if (!g_cfg.path[0]) cfg_load(1); const char *s = g_cfg.mouse_inv ? "on" : "off"; unlock();
    return s;
}
int nnpad_mouse_inv_set(const char *val) {
    lock();
    int on = parse_bool(val);
    int ok = cfg_section_key_set("keyboard", "mouse_invert_y", on ? "on" : "off");
    if (ok) g_cfg.mouse_inv = on;
    unlock();
    return ok;
}
void nnpad_mouse_sens_setting(char *out, size_t n) {
    lock(); if (!g_cfg.path[0]) cfg_load(1); float v = g_cfg.mouse_sens > 0 ? g_cfg.mouse_sens : 1.0f; unlock();
    if (out && n) snprintf(out, n, "%.2g", v);
}
int nnpad_mouse_sens_set(const char *val) {
    float v = (float)atof(val);
    if (v <= 0.01f || v > 20.0f) return 0;
    lock();
    int ok = cfg_section_key_set("keyboard", "mouse_sensitivity", val);
    if (ok) g_cfg.mouse_sens = v;
    unlock();
    return ok;
}
static volatile int g_prompts_kb;                    /* the last device player 1 used was the keyboard */
void nnpad_prompts_used(int keyboard) { g_prompts_kb = keyboard; }
int nnpad_button_prompts(void) {
    lock(); if (!g_cfg.path[0]) cfg_load(1); int p = g_cfg.prompts, kb_only = g_cfg.input == 1; unlock();
    if (p) return p;
    if (kb_only || g_prompts_kb) return 4;
    const char *seq = getenv("SB_SEQ"), *backend = getenv("SB_PAD_BACKEND");
    if ((seq && seq[0]) || (backend && !_stricmp(backend, "xinput")) || !nnpad_init()) return 1;
    lock();
    const Dev *best = NULL;
    for (int i = 0; i < MAXDEV; i++) {
        const Dev *d = &g_dev[i];
        if (!d->used || d->ignored || !d->gp) continue;
        if (d->slot == 0) { best = d; break; }
        if (!best) best = d;
    }
    int t = best ? best->gtype : SDL_GAMEPAD_TYPE_UNKNOWN;
    SDL_GamepadButtonLabel south = best ? SDL_GetGamepadButtonLabel(best->gp, SDL_GAMEPAD_BUTTON_SOUTH) : SDL_GAMEPAD_BUTTON_LABEL_UNKNOWN;
    unlock();
    switch (t) {
    case SDL_GAMEPAD_TYPE_PS3: case SDL_GAMEPAD_TYPE_PS4: case SDL_GAMEPAD_TYPE_PS5: return 2;
    case SDL_GAMEPAD_TYPE_XBOX360: case SDL_GAMEPAD_TYPE_XBOXONE: return 3;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
    case SDL_GAMEPAD_TYPE_GAMECUBE: return 1;
    default:
        if (!best) {      /* [storybook] no pad seen yet (one can connect late): RecompLauncher's word for the one plugged in */
            const char *rl = getenv("RECOMPLAUNCHER_PAD");
            if (rl && !_stricmp(rl, "playstation")) return 2;
            if (rl && !_stricmp(rl, "xbox")) return 3;
            return nnpad_keyboard_player() < 0 ? 1 : 4;      /* no pad: the keyboard is what there is, if it is on */
        }
        if (south == SDL_GAMEPAD_BUTTON_LABEL_CROSS) return 2;
        if (south == SDL_GAMEPAD_BUTTON_LABEL_A) return 3;         /* Steam Deck, Steam Virtual Gamepad and generic A-south pads */
        return 1;
    }
}
/* [Recomps#1] finding 148: do player 1's face buttons go by printed letter, A being the bottom button (Xbox A, PlayStation
 * Cross)? Then the PlayStation / Xbox prompt mod's pictures of A and B, and of X and Y, change places (nnfs.c). Asked of
 * what really drives Pro A on player 1's pad (else the first pad): its [device] map.A, else the default of its layout
 * (def_map): the bottom button = by letter, the right one = by position. Without a pad (scripted runs, XInput) [general]
 * layout. At the moment of the call (nnfs.c, the first file access). */
int nnpad_prompts_by_letter(void) {
    lock(); if (!g_cfg.path[0]) cfg_load(1); int def = g_cfg.def.layout == 1; unlock();
    const char *seq = getenv("SB_SEQ"), *backend = getenv("SB_PAD_BACKEND");
    if ((seq && seq[0]) || (backend && !_stricmp(backend, "xinput")) || !nnpad_init()) return def;
    lock();
    const Dev *best = NULL;
    for (int i = 0; i < MAXDEV; i++) {
        const Dev *d = &g_dev[i];
        if (!d->used || d->ignored || !d->gp) continue;
        if (d->slot == 0) { best = d; break; }
        if (!best) best = d;
    }
    int r = def;
    if (best) {
        const DevCfg *dc = dev_cfg(best);
        Src s[4];
        int n, south = 0, east = 0;
        if (dc && dc->nmap[0] >= 0) { n = dc->nmap[0]; memcpy(s, dc->map[0], sizeof s); } else n = def_map(best, eff_layout(best), 0, s);
        for (int k = 0; k < n; k++) if (s[k].kind == SK_BTN && !s[k].raw) { south |= s[k].idx == SDL_GAMEPAD_BUTTON_SOUTH; east |= s[k].idx == SDL_GAMEPAD_BUTTON_EAST; }
        r = south && !east;
    }
    unlock();
    return r;
}
int nnpad_kb_vk(int idx) {
    if (!g_inited) { lock(); if (!g_cfg.path[0]) { cfg_load(1); } unlock(); }
    return idx >= 0 && idx < KB_N ? g_cfg.kb_vk[idx] : 0;
}
int nnpad_kb_primary_vk(int idx) {
    int v = nnpad_kb_vk(idx);
    return (v & 0xff) ? (v & 0xff) : ((v >> 8) & 0xff);
}
int nnpad_kb_default_vk(int idx) { return idx >= 0 && idx < KB_N ? g_kb_default[idx] : 0; }
static int kb_set_locked(int idx, int vk_packed) {       /* lock held */
    if (idx < 0 || idx >= KB_N) return 0;
    int k1 = vk_packed & 0xff, k2 = (vk_packed >> 8) & 0xff;
    if (!k1 && k2) { k1 = k2; k2 = 0; }
    if (k2 == k1) k2 = 0;
    int norm = k1 | (k2 << 8);
    char val[64];
    nnpad_kb_format(norm, val, sizeof val, 1);
    int ok = cfg_section_key_set("keyboard", g_kbn[idx], val);
    if (ok) { g_cfg.kb_vk[idx] = norm; g_bind_gen++; }
    return ok;
}
int nnpad_kb_set(int idx, int vk_packed) {
    lock(); if (!g_cfg.path[0]) cfg_load(1);
    int ok = kb_set_locked(idx, vk_packed);
    unlock();
    return ok;
}
int nnpad_kb_bind_key(int idx, int vk, int clear_conflicts) {
    if (idx < 0 || idx >= KB_N) return 0;
    vk &= 0xff;
    lock(); if (!g_cfg.path[0]) cfg_load(1);
    int ok = 1;
    if (vk && clear_conflicts) {
        for (int j = 0; j < KB_N; j++) {
            if (j == idx) continue;
            int v = g_cfg.kb_vk[j], k1 = v & 0xff, k2 = (v >> 8) & 0xff;
            if (k1 == vk || k2 == vk) {
                if (k1 == vk) k1 = 0;
                if (k2 == vk) k2 = 0;
                if (!k1 && k2) { k1 = k2; k2 = 0; }
                ok &= kb_set_locked(j, k1 | (k2 << 8));
            }
        }
    }
    ok &= kb_set_locked(idx, vk);
    unlock();
    return ok;
}
/* [storybook] the PC panel's two boxes a row: vk into box col (0 first, 1 second) of binding idx, the other box kept. A key
 * already in the row's other box swaps places; one that another binding has is taken from it (as nnpad_kb_bind_key); vk 0
 * empties the box, and a second key left alone moves up. */
int nnpad_kb_bind_col(int idx, int col, int vk) {
    if (idx < 0 || idx >= KB_N || (col != 0 && col != 1)) return 0;
    vk &= 0xff;
    lock(); if (!g_cfg.path[0]) cfg_load(1);
    int cur = g_cfg.kb_vk[idx], p = cur & 0xff, s = (cur >> 8) & 0xff, ok = 1, next;
    if (!vk) next = col ? p : s;
    else if ((col ? s : p) == vk) next = cur;
    else if ((col ? p : s) == vk) next = col ? (s ? s | vk << 8 : vk) : vk | p << 8;
    else {
        for (int j = 0; j < KB_N; j++) {
            if (j == idx) continue;
            int v = g_cfg.kb_vk[j], k1 = v & 0xff, k2 = (v >> 8) & 0xff;
            if (k1 != vk && k2 != vk) continue;
            if (k1 == vk) k1 = 0;
            if (k2 == vk) k2 = 0;
            ok &= kb_set_locked(j, k1 | k2 << 8);
        }
        next = col ? (p ? p | vk << 8 : vk) : vk | s << 8;
    }
    if (next != cur) ok &= kb_set_locked(idx, next);
    unlock();
    return ok;
}
int nnpad_kb_reset(void) {
    lock(); if (!g_cfg.path[0]) cfg_load(1);
    int ok = 1;
    for (int i = 0; i < KB_N; i++) ok &= kb_set_locked(i, g_kb_default[i]);
    ok &= cfg_section_key_set("keyboard", "mouse_camera", "off");
    ok &= cfg_section_key_set("keyboard", "mouse_sensitivity", "1.0");
    ok &= cfg_section_key_set("keyboard", "mouse_invert_y", "off");
    if (ok) { g_cfg.mouse_cam = 0; g_cfg.mouse_sens = 1.0f; g_cfg.mouse_inv = 0; g_bind_gen++; }
    unlock();
    return ok;
}
int nnpad_key_vk(const char *name) { return parse_vk1(name); }

static void format_pad_mask(uint16_t mask, char *out, size_t n) {
    if (!mask) { snprintf(out, n, "none"); return; }
    size_t o = 0;
    out[0] = 0;
    for (int b = 0; b < 16; b++) {
        if (!(mask & (1u << b))) continue;
        o += (size_t)snprintf(out + o, n - o, "%s%s", o ? ", " : "", g_pro[b]);
    }
}
static int pad_set_mask_locked(int game_btn, uint16_t mask) {      /* lock held */
    if (game_btn < 0 || game_btn >= 16) return 0;
    char val[128];
    format_pad_mask(mask, val, sizeof val);
    int ok = cfg_section_key_set("controller", g_pro[game_btn], val);
    if (ok) { g_cfg.pad_map[game_btn] = mask; g_bind_gen++; }
    return ok;
}
uint16_t nnpad_pad_bind_mask(int game_btn) {
    if (game_btn < 0 || game_btn >= 16) return 0;
    lock(); if (!g_cfg.path[0]) cfg_load(1);
    uint16_t m = g_cfg.pad_map[game_btn];
    unlock();
    return m;
}
int nnpad_pad_prompt_button(int game_btn) {
    uint16_t m = nnpad_pad_bind_mask(game_btn);
    if (!m) return -1;
    if (m & (1u << game_btn)) return game_btn;
    for (int b = 0; b < 16; b++) if (m & (1u << b)) return b;
    return -1;
}
int nnpad_pad_set_mask(int game_btn, uint16_t mask) {
    lock(); if (!g_cfg.path[0]) cfg_load(1);
    int ok = pad_set_mask_locked(game_btn, mask);
    unlock();
    return ok;
}
int nnpad_pad_bind(int game_btn, int phys_btn, int swap_conflict) {
    if (game_btn < 0 || game_btn >= 16 || phys_btn < -1 || phys_btn >= 16) return 0;
    lock(); if (!g_cfg.path[0]) cfg_load(1);
    uint16_t old_mask = g_cfg.pad_map[game_btn];
    uint16_t new_mask = phys_btn < 0 ? 0 : (uint16_t)(1u << phys_btn);
    int ok = 1;
    if (phys_btn >= 0 && swap_conflict) {
        for (int j = 0; j < 16; j++) {
            if (j == game_btn) continue;
            if (g_cfg.pad_map[j] == new_mask) ok &= pad_set_mask_locked(j, old_mask);
        }
    }
    ok &= pad_set_mask_locked(game_btn, new_mask);
    unlock();
    return ok;
}
int nnpad_pad_reset(void) {
    lock(); if (!g_cfg.path[0]) cfg_load(1);
    int ok = 1;
    for (int b = 0; b < 16; b++) ok &= pad_set_mask_locked(b, (uint16_t)(1u << b));
    unlock();
    return ok;
}
unsigned nnpad_bindings_gen(void) { return g_bind_gen; }

/* ================================================================ tools: --pad-test, --pad-map */
static int active_sources(const Dev *d, char out[][24], int max) {
    int n = 0;
    Src s;
    if (d->gp) {
        for (int i = 0; i < SDL_GAMEPAD_BUTTON_COUNT && i < 26 && n < max; i++) if (SDL_GetGamepadButton(d->gp, (SDL_GamepadButton)i)) { s = mk(SK_BTN, i, 0); src_name(s, out[n++], 24); }
        for (int i = 0; i < 6 && n < max; i++) for (int sg = 0; sg < 2; sg++) {
            s = mk(i >= 4 ? SK_AXP : sg ? SK_AXN : SK_AXP, i, 0);
            if (i >= 4 && sg) continue;
            if (src_val(d, s) >= 0.5f && n < max) src_name(s, out[n++], 24);
        }
    } else {
        for (int i = 0; i < d->nbtn && n < max; i++) if (SDL_GetJoystickButton(d->js, i)) { s = mk(SK_BTN, i, 1); src_name(s, out[n++], 24); }
        for (int h = 0; h < d->nhats; h++) for (int k = 0; k < 4 && n < max; k++) { s = mk(SK_HAT, h << 4 | 1 << k, 1); if (src_val(d, s) > 0) src_name(s, out[n++], 24); }
        for (int i = 0; i < d->naxes; i++) for (int sg = 0; sg < 2 && n < max; sg++) { s = mk(sg ? SK_AXN : SK_AXP, i, 1); if (src_val(d, s) >= 0.6f) src_name(s, out[n++], 24); }
    }
    return n;
}
static void print_devices(void) {
    for (int i = 0; i < MAXDEV; i++) {
        const Dev *d = &g_dev[i];
        if (!d->used) continue;
        if (d->ignored) { printf("  (ignored) \"%s\" GUID %s\n", d->name, d->guid); continue; }
        printf("  player %d: \"%s\"\n    GUID %s   type %s   SDL mapping: %s   buttons %d axes %d hats %d   %s%s%s\n", d->slot + 1, d->name, d->guid,
               d->gp ? type_name(d->gtype) : "raw joystick", d->gp ? "yes" : "NO (guessed layout; use --pad-map)", d->nbtn, d->naxes, d->nhats,
               d->wireless ? "wireless" : "wired/unknown", d->has_gyro ? "   gyro+accel" : "", d->gp && SDL_GetBooleanProperty(SDL_GetGamepadProperties(d->gp), SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, false) ? "   rumble" : "");
    }
}
static int tool_init(void) {
    if (!nnpad_init()) return 0;
    Sleep(800); nnpad_poll(1);                             /* pads that appear a moment after SDL starts */
    return 1;
}
static int pad_test(int seconds) {
    char prev[MAXDEV][8][24] = {{{0}}};
    int pn[MAXDEV] = {0};
    int lastq[MAXDEV][4] = {{0}}, known = 0;
    if (!tool_init()) return 1;
    printf("pad-test: devices SDL sees (config %s):\n", g_cfg.path);
    print_devices();
    printf("pad-test: press buttons / move sticks; plug and unplug pads. %s\n", seconds ? "Stops by itself." : "Ctrl+C to stop.");
    ULONGLONG t0 = GetTickCount64();
    while (!seconds || GetTickCount64() - t0 < (ULONGLONG)seconds * 1000) {
        nnpad_poll(1);
        lock();
        int cnt = 0;
        for (int i = 0; i < MAXDEV; i++) cnt += g_dev[i].used;
        if (cnt != known) { known = cnt; printf("pad-test: %d device(s)\n", cnt); print_devices(); }
        for (int i = 0; i < MAXDEV; i++) {
            Dev *d = &g_dev[i];
            char cur[8][24];
            int n, q[4];
            NnPadState s;
            if (!d->used || d->ignored) continue;
            n = active_sources(d, cur, 8);
            dev_state(d, &s);
            q[0] = s.lx / 4096; q[1] = s.ly / 4096; q[2] = s.rx / 4096; q[3] = s.ry / 4096;
            if (n != pn[i] || memcmp(cur, prev[i], (size_t)n * 24) || memcmp(q, lastq[i], sizeof q)) {
                printf("  player %d  sources:", d->slot + 1);
                for (int k = 0; k < n; k++) printf(" %s", cur[k]);
                printf("   ->  Pro buttons:");
                for (int b = 0; b < 16; b++) if (s.buttons >> b & 1) printf(" %s", g_pro[b]);
                printf("   L(%d,%d) R(%d,%d)\n", s.lx, s.ly, s.rx, s.ry);
                pn[i] = n; memcpy(prev[i], cur, sizeof cur); memcpy(lastq[i], q, sizeof q);
            }
        }
        unlock();
        Sleep(8);
    }
    return 0;
}

static void ini_replace_section(const char *path, const char *header, const char *body) {
    size_t len = 0;
    char *old = read_file(path, &len), *out = malloc(len + strlen(body) + strlen(header) + 64);
    size_t o = 0;
    int skipping = 0;
    if (!out) { free(old); return; }
    if (old) for (char *p = old; *p; ) {
        char *e = strchr(p, '\n');
        size_t l = e ? (size_t)(e - p) + 1 : strlen(p);
        if (*p == '[') skipping = !_strnicmp(p, header, strlen(header));
        if (!skipping) { memcpy(out + o, p, l); o += l; }
        p += l;
    }
    if (o && out[o - 1] != '\n') { out[o++] = '\r'; out[o++] = '\n'; }
    o += (size_t)sprintf(out + o, "%s\r\n%s", header, body);
    FILE *f = fopen(path, "wb");
    if (f) { fwrite(out, 1, o, f); fclose(f); }
    free(old); free(out);
}
static void write_device(const Dev *d, const DevCfg *c) {  /* [device GUID] with the mapping in c (map / axis / invert only; the rest is kept) */
    char head[80], body[4096], tmp[64];
    size_t o = 0;
    snprintf(head, sizeof head, "[device %s]", d->guid);
    o += (size_t)snprintf(body + o, sizeof body - o, "name = %s\r\n", d->name);
    for (int b = 0; b < 16; b++) if (c->nmap[b] >= 0) {
        o += (size_t)snprintf(body + o, sizeof body - o, "map.%s = ", g_pro[b]);
        if (!c->nmap[b]) o += (size_t)snprintf(body + o, sizeof body - o, "none");
        for (int k = 0; k < c->nmap[b]; k++) { src_name(c->map[b][k], tmp, sizeof tmp); o += (size_t)snprintf(body + o, sizeof body - o, "%s%s", k ? ", " : "", tmp); }
        o += (size_t)snprintf(body + o, sizeof body - o, "\r\n");
    }
    for (int i = 0; i < 4; i++) {
        if (c->has_axis[i]) { src_name(c->axis[i], tmp, sizeof tmp); o += (size_t)snprintf(body + o, sizeof body - o, "axis.%s = %s\r\n", g_stk[i], tmp); }
        if (c->inv[i]) o += (size_t)snprintf(body + o, sizeof body - o, "invert.%s = on\r\n", g_stk[i]);
    }
    ini_replace_section(g_cfg.path, head, body);
}
static int wait_press(Dev *d, int seconds, Src *out) {     /* waits for release of everything, then for a new source; 1 = got one */
    char cur[8][24];
    ULONGLONG t0 = GetTickCount64();
    while (GetTickCount64() - t0 < (ULONGLONG)seconds * 1000) { nnpad_poll(1); lock(); int n = active_sources(d, cur, 8); unlock(); if (!n) break; Sleep(20); }
    while (GetTickCount64() - t0 < (ULONGLONG)seconds * 1000) {
        nnpad_poll(1);
        lock();
        int n = active_sources(d, cur, 8);
        unlock();
        if (n) { Src s; if (src_parse(cur[0], &s)) { *out = s; return 1; } }
        Sleep(10);
    }
    return 0;
}
static int pad_map(int player) {
    static const int order[16] = {0, 1, 2, 3, 6, 7, 8, 9, 10, 11, 4, 5, 13, 15, 12, 14};
    static const char *const sname[4] = {"LEFT stick pushed RIGHT", "LEFT stick pushed DOWN", "RIGHT stick pushed RIGHT", "RIGHT stick pushed DOWN"};
    DevCfg c;
    Dev *d = NULL;
    cfg_init_dev(&c);
    if (!tool_init()) return 1;
    if (player < 1 || player > 8) { printf("pad-map: player must be 1..8\n"); return 2; }
    for (int w = 0; w < 100 && !d; w++) { nnpad_poll(1); lock(); d = dev_of(player - 1); unlock(); if (!d) { if (w == 0) printf("pad-map: waiting for a pad on player %d (10 s)...\n", player); Sleep(100); } }
    if (!d) { printf("pad-map: no device on player %d. Devices:\n", player); print_devices(); return 1; }
    printf("pad-map: \"%s\" GUID %s (%s). Press the button named; it is skipped (default kept) after 8 s.\n", d->name, d->guid, d->gp ? "SDL gamepad: names like south/east" : "raw joystick");
    for (int k = 0; k < 16; k++) {
        int b = order[k];
        Src s;
        printf("  press %-8s ... ", g_pro[b]); fflush(stdout);
        if (wait_press(d, 8, &s)) {
            char nm[32];
            src_name(s, nm, sizeof nm);
            /* a stick pushed far enough counts as an axis half; a trigger as the axis */
            c.map[b][0] = s; c.nmap[b] = 1;
            printf("%s\n", nm);
        } else printf("skipped\n");
    }
    for (int i = 0; i < 4; i++) {
        Src s;
        printf("  move the %s ... ", sname[i]); fflush(stdout);
        if (wait_press(d, 8, &s) && (s.kind == SK_AXP || s.kind == SK_AXN)) {
            char nm[32];
            c.axis[i] = mk(SK_AXF, s.idx, s.raw); c.has_axis[i] = 1;
            /* right-pushed is + for x; pushed down must come out negative on the Npad, the flip for y is automatic (SDL down = positive) */
            c.inv[i] = (i & 1) ? (s.kind == SK_AXN) : (s.kind == SK_AXN);
            src_name(c.axis[i], nm, sizeof nm);
            printf("%s%s\n", nm, c.inv[i] ? " (inverted)" : "");
        } else printf("skipped\n");
    }
    write_device(d, &c);
    printf("pad-map: written to %s ([device %s]); a running game picks it up within a second.\n", g_cfg.path, d->guid);
    return 0;
}
int nnpad_tool(int argc, char **argv) {
    int secs = 0;
    for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "--seconds") && i + 1 < argc) secs = atoi(argv[i + 1]);
    for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "--pad-map")) return pad_map(i + 1 < argc ? atoi(argv[i + 1]) : 1);
    if ((argc > 1 && !strcmp(argv[1], "--pad-test")) || getenv("SB_PAD_TEST")) return pad_test(secs);
    return -1;
}

/* ================================================================ self-test (SB_PAD_SELFTEST=1): SDL virtual joysticks, no physical pad */
static struct { Uint16 lo, hi; int calls, led_r, led_g, led_b, pidx; } g_vj[16];
static bool SDLCALL vj_rumble(void *u, Uint16 lo, Uint16 hi) { int i = (int)(intptr_t)u; g_vj[i].lo = lo; g_vj[i].hi = hi; g_vj[i].calls++; return true; }
static bool SDLCALL vj_led(void *u, Uint8 r, Uint8 g, Uint8 b) { int i = (int)(intptr_t)u; g_vj[i].led_r = r; g_vj[i].led_g = g; g_vj[i].led_b = b; return true; }
static void SDLCALL vj_pidx(void *u, int p) { g_vj[(int)(intptr_t)u].pidx = p; }
static int g_t_pass, g_t_fail;
static void check(int ok, const char *what) { printf("%s  %s\n", ok ? "PASS" : "FAIL", what); if (ok) g_t_pass++; else g_t_fail++; }
static SDL_JoystickID vj_make(int idx, int pid, int gamepad, int sensors_on) {
    static const SDL_VirtualJoystickSensorDesc sd[2] = {{SDL_SENSOR_ACCEL, 100.0f}, {SDL_SENSOR_GYRO, 100.0f}};
    SDL_VirtualJoystickDesc d;
    static char names[16][40];
    SDL_INIT_INTERFACE(&d);
    snprintf(names[idx], sizeof names[0], "Selftest %s %d", gamepad ? "pad" : "raw stick", idx);
    d.type = gamepad ? SDL_JOYSTICK_TYPE_GAMEPAD : SDL_JOYSTICK_TYPE_UNKNOWN;
    d.vendor_id = 0x1209; d.product_id = (Uint16)pid;
    d.naxes = gamepad ? SDL_GAMEPAD_AXIS_COUNT : 6; d.nbuttons = gamepad ? SDL_GAMEPAD_BUTTON_COUNT : 12; d.nhats = gamepad ? 0 : 1;
    d.name = names[idx]; d.userdata = (void *)(intptr_t)idx;
    d.Rumble = vj_rumble; d.SetLED = vj_led; d.SetPlayerIndex = vj_pidx;
    if (sensors_on) { d.nsensors = 2; d.sensors = sd; }
    return SDL_AttachVirtualJoystick(&d);
}
static void settle(void) { Sleep(3); nnpad_poll(1); }
static void vj_clear(SDL_Joystick *j, int n_btn, int n_ax) { for (int i = 0; i < n_btn; i++) SDL_SetJoystickVirtualButton(j, i, false); for (int i = 0; i < n_ax; i++) SDL_SetJoystickVirtualAxis(j, i, n_ax == 6 && (i == 4 || i == 5) ? -32768 : 0); }   /* a virtual trigger rests at the bottom of its raw range */
static void write_text(const char *path, const char *text) { FILE *f = fopen(path, "wb"); if (f) { fputs(text, f); fclose(f); } }
static int near_(int a, int b, int tol) { return abs(a - b) <= tol; }

int nnpad_selftest(const NnHidHooks *h) {
    char path[MAX_PATH], guid0[40];
    SDL_JoystickID id[10];
    SDL_Joystick *js[10];
    uint64_t btn; int32_t st[4]; uint32_t attr;
    GetTempPathA(MAX_PATH, path); strcat(path, "sb_pad_selftest\\controllers.ini");
    make_dirs(path);
    DeleteFileA(path);
    _putenv_s("SB_CONFIG", path);
    _putenv_s("SB_KEYBOARD_PLAYER", "0");
    _putenv_s("SB_PAD_LAYOUT", "");
    g_only_virtual = 1;
    h->test_mode(1);
    printf("pad self-test (SDL virtual joysticks, no physical pad):\n");
    check(nnpad_init() != 0, "SDL started with gamepad/joystick/events only (no video)");
    check(!SDL_WasInit(SDL_INIT_VIDEO), "SDL video subsystem NOT initialised: no window, no window messages");
    check(file_mtime(path) != 0, "controllers.ini written with defaults on first run");
    { size_t n = 0; char *t = read_file(path, &n); check(t && strstr(t, "[keyboard]") && strstr(t, "layout = auto") && strstr(t, "--pad-map"), "default file is documented (sections, layout, tool hints)"); free(t); }
    check(h->style(0) == 0, "no device: style set 0");

    /* ---- detection and slot of one pad */
    id[0] = vj_make(0, 0x100, 1, 1);
    check(id[0] != 0, "virtual gamepad attached");
    settle();
    js[0] = SDL_OpenJoystick(id[0]);
    check(SDL_IsGamepad(id[0]), "SDL has a mapping for the virtual gamepad (opened as GAMEPAD)");
    check(h->style(0) == 1 && nnpad_present(0), "pad appears as player 1 (style FullKey) after attach");
    h->state(0, &btn, st, &attr);
    check(attr == 3 && btn == 0 && st[0] == 0 && st[1] == 0, "connected state: attribute 3 (connected, wired), all zero");
    check(g_vj[0].pidx == 0 && g_vj[0].led_b == 255, "player index and LED colour set on the pad (player 1)");
    check(h->led(0) == 1, "player LED pattern for player 1 reported");
    SDL_GUIDToString(SDL_GetJoystickGUIDForID(id[0]), guid0, sizeof guid0);

    /* ---- hot-plug out and in */
    SDL_CloseJoystick(js[0]);
    SDL_DetachVirtualJoystick(id[0]);
    settle();
    h->state(0, &btn, st, &attr);
    check(h->style(0) == 0 && attr == 0 && !nnpad_present(0), "unplug: style 0, state all zero, player 1 gone");
    id[0] = vj_make(0, 0x100, 1, 1);
    settle();
    js[0] = SDL_OpenJoystick(id[0]);
    check(h->style(0) == 1, "replug: back in its old slot (player 1)");

    /* ---- buttons, positional layout */
    {
        static const struct { int sdl, pro; const char *n; } m[] = {
            {SDL_GAMEPAD_BUTTON_EAST, 0, "east -> A"}, {SDL_GAMEPAD_BUTTON_SOUTH, 1, "south -> B"}, {SDL_GAMEPAD_BUTTON_NORTH, 2, "north -> X"}, {SDL_GAMEPAD_BUTTON_WEST, 3, "west -> Y"},
            {SDL_GAMEPAD_BUTTON_LEFT_STICK, 4, "left stick click"}, {SDL_GAMEPAD_BUTTON_RIGHT_STICK, 5, "right stick click"},
            {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, 6, "L"}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, 7, "R"}, {SDL_GAMEPAD_BUTTON_START, 10, "start -> Plus"},
            {SDL_GAMEPAD_BUTTON_BACK, 11, "back -> Minus"}, {SDL_GAMEPAD_BUTTON_DPAD_LEFT, 12, "d-pad left"}, {SDL_GAMEPAD_BUTTON_DPAD_UP, 13, "d-pad up"},
            {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, 14, "d-pad right"}, {SDL_GAMEPAD_BUTTON_DPAD_DOWN, 15, "d-pad down"},
        };
        int ok = 1;
        for (size_t i = 0; i < sizeof m / sizeof m[0]; i++) {
            vj_clear(js[0], SDL_GAMEPAD_BUTTON_COUNT, 6);
            SDL_SetJoystickVirtualButton(js[0], m[i].sdl, true);
            settle();
            h->state(0, &btn, st, &attr);
            if (btn != 1ull << m[i].pro) { ok = 0; printf("    %s: got %llx expected bit %d\n", m[i].n, (unsigned long long)btn, m[i].pro); }
        }
        check(ok, "14 buttons one by one, positional layout: each reaches exactly its Pro Controller bit");
        vj_clear(js[0], SDL_GAMEPAD_BUTTON_COUNT, 6);
        SDL_SetJoystickVirtualButton(js[0], SDL_GAMEPAD_BUTTON_GUIDE, true); settle(); h->state(0, &btn, st, &attr);
        check(btn == 0, "guide/home is not mapped (no Pro bit)");
        vj_clear(js[0], SDL_GAMEPAD_BUTTON_COUNT, 6);
    }

    /* ---- axes */
    {
        int ok;
        SDL_SetJoystickVirtualAxis(js[0], SDL_GAMEPAD_AXIS_LEFTX, 32767); settle(); h->state(0, &btn, st, &attr);
        check(st[0] == 32767 && st[1] == 0, "left stick full right: lx = +32767");
        check((btn >> 18 & 1) == 1 && (btn >> 16 & 1) == 0, "stick-as-button bit for left-stick right (bit 18) set");
        SDL_SetJoystickVirtualAxis(js[0], SDL_GAMEPAD_AXIS_LEFTX, 0);
        SDL_SetJoystickVirtualAxis(js[0], SDL_GAMEPAD_AXIS_LEFTY, -32768); settle(); h->state(0, &btn, st, &attr);
        check(st[1] == 32767 && st[0] == 0, "left stick full UP (SDL y = -32768): ly = +32767 (up positive)");
        SDL_SetJoystickVirtualAxis(js[0], SDL_GAMEPAD_AXIS_LEFTY, 32767); settle(); h->state(0, &btn, st, &attr);
        if (st[1] != -32767) printf("    ly=%d lx=%d\n", st[1], st[0]);
        check(st[1] == -32767, "left stick full down: ly = -32767");
        SDL_SetJoystickVirtualAxis(js[0], SDL_GAMEPAD_AXIS_LEFTY, 0);
        SDL_SetJoystickVirtualAxis(js[0], SDL_GAMEPAD_AXIS_RIGHTX, -32768); SDL_SetJoystickVirtualAxis(js[0], SDL_GAMEPAD_AXIS_RIGHTY, -32768); settle(); h->state(0, &btn, st, &attr);
        ok = st[2] < 0 && st[3] > 0 && st[2] >= -32767 && st[3] <= 32767 && (int)sqrt((double)st[2] * st[2] + (double)st[3] * st[3]) <= 32768;
        check(ok, "right stick into the square corner: x<0, y>0 and the length is limited to the unit circle (circular gate)");
        SDL_SetJoystickVirtualAxis(js[0], SDL_GAMEPAD_AXIS_RIGHTX, 0); SDL_SetJoystickVirtualAxis(js[0], SDL_GAMEPAD_AXIS_RIGHTY, 0);
        SDL_SetJoystickVirtualAxis(js[0], SDL_GAMEPAD_AXIS_LEFTX, 2500); settle(); h->state(0, &btn, st, &attr);     /* 0.076 < dead zone 0.10 */
        check(st[0] == 0, "stick inside the dead zone (0.076 of travel) reads 0");
        SDL_SetJoystickVirtualAxis(js[0], SDL_GAMEPAD_AXIS_LEFTX, 16384); settle(); h->state(0, &btn, st, &attr);
        check(st[0] > 12000 && st[0] < 20000, "half deflection rescaled past the dead zone: 0.5 -> ~0.45..0.6 of range");
        {   /* deadzone: the panel's setter checks the range, writes [general] and applies live */
            int dz_ok = !strcmp(nnpad_deadzone_setting(), "0.10") && !nnpad_deadzone_set("-0.05") && !nnpad_deadzone_set("0.95") && !nnpad_deadzone_set("abc");
            SDL_SetJoystickVirtualAxis(js[0], SDL_GAMEPAD_AXIS_LEFTX, 6553); settle(); h->state(0, &btn, st, &attr);      /* ~0.20 > 0.10 */
            dz_ok = dz_ok && st[0] > 0;
            dz_ok = dz_ok && nnpad_deadzone_set("0.25") && !strcmp(nnpad_deadzone_setting(), "0.25");
            settle(); h->state(0, &btn, st, &attr);
            dz_ok = dz_ok && st[0] == 0;                                                                                 /* 0.20 < 0.25 */
            { size_t n = 0; char *t = read_file(g_cfg.path, &n); dz_ok = dz_ok && t && strstr(t, "deadzone = 0.25\r\n"); free(t); }
            dz_ok = dz_ok && nnpad_deadzone_set("0.10") && !strcmp(nnpad_deadzone_setting(), "0.10");
            check(dz_ok, "deadzone setting checks the range, writes [general] deadzone and takes effect live");
        }
        SDL_SetJoystickVirtualAxis(js[0], SDL_GAMEPAD_AXIS_LEFTX, 0);
        SDL_SetJoystickVirtualAxis(js[0], SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 10000 * 2 - 32768); settle(); h->state(0, &btn, st, &attr);
        check((btn >> 8 & 1) == 0, "left trigger at 0.305 (below the 0.33 threshold): no ZL");
        SDL_SetJoystickVirtualAxis(js[0], SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 11000 * 2 - 32768); settle(); h->state(0, &btn, st, &attr);
        check((btn >> 8 & 1) == 1 && (btn >> 9 & 1) == 0, "left trigger at 0.336: ZL (analog trigger -> digital)");
        SDL_SetJoystickVirtualAxis(js[0], SDL_GAMEPAD_AXIS_LEFT_TRIGGER, -32768);
        SDL_SetJoystickVirtualAxis(js[0], SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767); settle(); h->state(0, &btn, st, &attr);
        check(btn == 1ull << 9, "right trigger full: exactly ZR");
        SDL_SetJoystickVirtualAxis(js[0], SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, -32768); settle();
        (void)ok;
    }

    /* ---- rumble, six-axis */
    {
        h->vibrate(0, 0.5f, 0.25f);
        check(g_vj[0].calls > 0 && near_(g_vj[0].lo, 32767, 2) && near_(g_vj[0].hi, 16383, 2), "rumble: the game's low band 0.5 / high band 0.25 reach the pad as 32767 / 16383");
        h->vibrate(0, 0, 0);
        check(g_vj[0].lo == 0 && g_vj[0].hi == 0, "rumble stop reaches the pad");
        {   /* a small ramp-in starts the motors, the big jump right after is held, then goes out at RUMBLE_SURGE_MS, not 40 ms */
            int c0 = g_vj[0].calls;
            h->vibrate(0, 0.02f, 0.0f);
            int started = g_vj[0].calls == c0 + 1;
            h->vibrate(0, 0.85f, 0.60f);
            int held = g_vj[0].calls == c0 + 1;
            Sleep(RUMBLE_SURGE_MS + 6);
            nnpad_poll(1);
            int surged = g_vj[0].calls == c0 + 2 && near_(g_vj[0].lo, (int)(0.85f * 65535.0f), 4) && near_(g_vj[0].hi, (int)(0.60f * 65535.0f), 4);
            h->vibrate(0, 0, 0);
            check(started && held && surged && g_vj[0].lo == 0, "rumble surge: a big upward jump after a small ramp-in reaches the pad after RUMBLE_SURGE_MS");
        }
        float a[3] = {9, 9, 9}, g[3] = {9, 9, 9}; int rest = 0;
        float acc[3] = {0, 0, SDL_STANDARD_GRAVITY}, gy[3] = {0, 0, 0};
        SDL_SendJoystickVirtualSensorData(js[0], SDL_SENSOR_ACCEL, SDL_GetTicksNS(), acc, 3);
        SDL_SendJoystickVirtualSensorData(js[0], SDL_SENSOR_GYRO, SDL_GetTicksNS(), gy, 3);
        settle();
        h->six(0, a, g, &rest);
        check(fabsf(a[0]) < 0.01f && fabsf(a[1]) < 0.01f && fabsf(a[2] + 1.0f) < 0.01f && fabsf(g[0]) + fabsf(g[1]) + fabsf(g[2]) < 0.01f && rest, "six-axis from a pad with sensors, lying still: accel (0,0,-1) G, gyro 0, at rest");
        gy[2] = 6.2831853f;
        SDL_SendJoystickVirtualSensorData(js[0], SDL_SENSOR_GYRO, SDL_GetTicksNS(), gy, 3);
        settle();
        h->six(0, a, g, &rest);
        check(fabsf(fabsf(g[2]) - 1.0f) < 0.01f && !rest, "six-axis: a turn of 2*pi rad/s arrives as 1 revolution/s, not at rest");
    }
    h->vibrate(0, 0, 0);

    /* ---- [storybook] keyboard + mouse on player 1, merged with its pad; bindings from the default file, then rebound */
    {
        int ok = 1;
        vj_clear(js[0], SDL_GAMEPAD_BUTTON_COUNT, 6); settle();
        h->kb(1);
        for (int b = 0; b < 16; b++) for (int k = 0; k < 2; k++) {        /* every bound key of every Pro button, one at a time */
            int vk = nnpad_kb_vk(b) >> (8 * k) & 0xff;
            if (!vk) continue;
            h->key(vk, 1); h->state(0, &btn, st, &attr); h->key(vk, 0);
            if ((btn & 0xffff) != 1ull << b) { ok = 0; printf("    %s key %d: got %llx\n", g_kbn[b], k + 1, (unsigned long long)btn); }
        }
        check(ok && (nnpad_kb_vk(9) & 0xff) == VK_LBUTTON && (nnpad_kb_vk(7) & 0xff) == VK_RBUTTON && (nnpad_kb_vk(0) & 0xff) == VK_SPACE && nnpad_kb_vk(6) == 'Q',
              "default keys (Storybook controllers.ini): each bound key / mouse button gives exactly its Pro bit; ZR = LMB/O, R = RMB/U, L = Q, A = Space/Enter");
        /* vk <-> name round-trip */
        {
            static const int vks[] = {'W', '1', VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2, VK_LSHIFT, VK_LCONTROL, VK_SPACE, VK_RETURN, VK_BACK, VK_TAB, VK_ESCAPE, VK_DELETE, VK_F1 + 4, VK_OEM_1, VK_OEM_PLUS, VK_OEM_MINUS,
                                     VK_NUMPAD0 + 4, VK_ADD, VK_SUBTRACT, VK_MULTIPLY, VK_DIVIDE, VK_DECIMAL, 0x14, 0};
            int rt = 1;
            for (size_t i = 0; i < sizeof vks / sizeof vks[0]; i++) {
                char nm[24]; nnpad_vk_name(vks[i], nm, sizeof nm);
                if (nnpad_key_vk(nm) != vks[i]) { rt = 0; printf("    vk round-trip %d -> %s -> %d\n", vks[i], nm, nnpad_key_vk(nm)); }
            }
            check(rt, "nnpad_vk_name <-> nnpad_key_vk round-trip for letters, mouse, modifiers, nav, punctuation, none");
        }
        {   /* numpad operators and PLUS / MINUS by name; a line of unknown names keeps the old key, "none" still unbinds */
            ok = nnpad_key_vk("+") == VK_OEM_PLUS && nnpad_key_vk("PLUS") == VK_OEM_PLUS && nnpad_key_vk("EQUALS") == VK_OEM_PLUS && nnpad_key_vk("MINUS") == VK_OEM_MINUS &&
                 nnpad_key_vk("NUMPLUS") == VK_ADD && nnpad_key_vk("NUMADD") == VK_ADD && nnpad_key_vk("NUM+") == VK_ADD &&
                 nnpad_key_vk("NUMMINUS") == VK_SUBTRACT && nnpad_key_vk("NUMSUB") == VK_SUBTRACT && nnpad_key_vk("NUM-") == VK_SUBTRACT &&
                 nnpad_key_vk("NUMMUL") == VK_MULTIPLY && nnpad_key_vk("NUMDIV") == VK_DIVIDE && nnpad_key_vk("NUMDOT") == VK_DECIMAL &&
                 nnpad_key_vk("NUMPAD4") == VK_NUMPAD0 + 4 && nnpad_key_vk("KP_MINUS") == VK_SUBTRACT && nnpad_key_vk("NUM4") == VK_NUMPAD0 + 4 &&
                 nnpad_key_vk("NUM12") == 0 && nnpad_key_vk("*") == 0;
            ok = ok && parse_vk("NOTAKEY", NULL, 'X') == 'X' && parse_vk("NOTAKEY, F", NULL, 'X') == 'F' && parse_vk("none", NULL, 'X') == 0 &&
                 parse_vk("E, NUMPLUS", NULL, 0) == ('E' | VK_ADD << 8);
            check(ok, "numpad operators, PLUS / MINUS and + parse; a line of unknown key names keeps the old key, none unbinds");
        }
        h->key('W', 1); h->state(0, &btn, st, &attr);
        check(st[0] == 0 && st[1] == 32767 && (btn >> 17 & 1), "W: left stick full up (Cereza, and stick-as-button bit)");
        h->key('D', 1); h->state(0, &btn, st, &attr);
        check(st[0] == 23170 && st[1] == 23170, "W + D: a diagonal of the length of a straight push (0.707, 0.707)");
        h->key('D', 0); h->key(VK_LCONTROL, 1); h->state(0, &btn, st, &attr);
        check(st[0] == 0 && st[1] == 13106 && !(btn >> 17 & 1), "W + walk (left Ctrl): 0.4 of the travel, no stick-as-button bit");
        h->key(VK_LCONTROL, 0); h->key('W', 0);
        /* simultaneous right stick (Cheshire) on IJKL */
        h->key('I', 1); h->key('L', 1); h->state(0, &btn, st, &attr);
        check(st[2] == 23170 && st[3] == 23170, "I + L: right stick diagonal up-right (Cheshire simultaneous control)");
        h->key('I', 0); h->key('L', 0);
        /* mouse_camera defaults to off for Storybook; turning it on drives right stick */
        check(!nnpad_mouse_cfg(NULL, NULL) && !strcmp(nnpad_mouse_cam_setting(), "off"), "mouse_camera defaults to off for Storybook");
        check(nnpad_mouse_cam_set("on") && nnpad_mouse_cfg(NULL, NULL) && !strcmp(nnpad_mouse_cam_setting(), "on"), "nnpad_mouse_cam_set(\"on\") persists and activates immediately");
        h->state(0, &btn, st, &attr); Sleep(20); h->mouse(6, 0); h->state(0, &btn, st, &attr);
        int rx1 = st[2];
        check(st[2] > 3000 && st[2] < 9000 && st[3] == 0, "mouse 6 counts right in ~20 ms: right stick about 0.25 right (1200 counts/s = full)");
        Sleep(20); h->mouse(0, 6); h->state(0, &btn, st, &attr);
        check(st[3] < -3000 && st[3] > -9000 && st[2] == 0, "mouse down: right stick down");
        Sleep(20); h->state(0, &btn, st, &attr);
        check(st[2] == 0 && st[3] == 0, "mouse still: right stick back in the middle");
        /* pad and keyboard at once: buttons add up, the pad's stick wins while it is off centre */
        SDL_SetJoystickVirtualButton(js[0], SDL_GAMEPAD_BUTTON_EAST, true); h->key('W', 1); h->key(VK_BACK, 1); settle(); h->state(0, &btn, st, &attr);
        ok = (btn & 0xffff) == 3 && st[1] == 32767;
        SDL_SetJoystickVirtualAxis(js[0], SDL_GAMEPAD_AXIS_LEFTX, 32767); settle(); h->state(0, &btn, st, &attr);
        ok = ok && st[0] == 32767 && st[1] == 0;
        SDL_SetJoystickVirtualAxis(js[0], SDL_GAMEPAD_AXIS_LEFTX, 0); settle(); h->state(0, &btn, st, &attr);
        ok = ok && st[0] == 0 && st[1] == 32767;
        check(ok, "pad + keyboard on player 1 together: pad A + Backspace = A + B; the pad's stick wins while pushed, W again once it is centred");
        SDL_SetJoystickVirtualButton(js[0], SDL_GAMEPAD_BUTTON_EAST, false); h->key('W', 0); h->key(VK_BACK, 0); settle();
        /* #178: the pad was used last (its A, above): a creeping mouse does not steer, a real move takes the camera back */
        h->state(0, &btn, st, &attr); Sleep(20); h->mouse(0, -3); h->state(0, &btn, st, &attr);
        ok = st[2] == 0 && st[3] == 0;
        Sleep(20); h->mouse(0, -30); h->state(0, &btn, st, &attr);
        ok = ok && st[3] > 8191;
        Sleep(20); h->mouse(0, -3); h->state(0, &btn, st, &attr);
        check(ok && st[3] > 0, "pad used last: a slow mouse (150 counts/s) leaves the right stick centred; a brisk move steers, and then slow moves do too");
        /* interactive keyboard remapping API: bind with conflict clear, unbind, persist, reset */
        {
            unsigned g0 = nnpad_bindings_gen();
            ok = nnpad_kb_bind_key(6, 'E', 1);              /* L = E (was Q; ZL had LSHIFT, E -> conflict clears E from ZL, leaving LSHIFT) */
            ok = ok && nnpad_bindings_gen() > g0 && nnpad_kb_vk(6) == 'E' && nnpad_kb_vk(8) == VK_LSHIFT;
            h->key('E', 1); h->state(0, &btn, st, &attr); ok = ok && (btn & 0xffff) == (1ull << 6); h->key('E', 0);
            h->key('Q', 1); h->state(0, &btn, st, &attr); ok = ok && (btn & 0xffff) == 0; h->key('Q', 0);
            ok = ok && nnpad_kb_bind_key(6, 0, 0) && nnpad_kb_vk(6) == 0 && nnpad_kb_primary_vk(6) == 0;     /* unbind L */
            h->key('E', 1); h->state(0, &btn, st, &attr); ok = ok && (btn & 0xffff) == 0; h->key('E', 0);
            /* reload from disk to verify persistence */
            lock(); cfg_load(0); unlock();
            ok = ok && nnpad_kb_vk(6) == 0 && nnpad_kb_vk(8) == VK_LSHIFT;
            ok = ok && nnpad_kb_reset() && nnpad_kb_vk(6) == 'Q' && nnpad_kb_vk(8) == KB2(VK_LSHIFT, 'E') && !nnpad_mouse_cfg(NULL, NULL);
            check(ok, "keyboard remap API: nnpad_kb_bind_key clears conflicts, unbinds to none, persists to controllers.ini, nnpad_kb_reset restores defaults");
        }
        {   /* the panel's two boxes (defaults: B = BACKSPACE, V; ZL = LSHIFT, E; L = Q) */
            ok = nnpad_kb_bind_col(1, 1, 'G') && nnpad_kb_vk(1) == KB2(VK_BACK, 'G');                     /* second box only */
            ok = ok && nnpad_kb_bind_col(1, 0, 'G') && nnpad_kb_vk(1) == KB2('G', VK_BACK);               /* the row's other key: they swap */
            ok = ok && nnpad_kb_bind_col(1, 1, 'E') && nnpad_kb_vk(1) == KB2('G', 'E') && nnpad_kb_vk(8) == VK_LSHIFT;      /* taken from ZL */
            ok = ok && nnpad_kb_bind_col(1, 0, 0) && nnpad_kb_vk(1) == 'E';                              /* first box emptied: E moves up */
            ok = ok && nnpad_kb_bind_col(6, 1, 'Z') && nnpad_kb_vk(6) == KB2('Q', 'Z') && nnpad_kb_bind_col(6, 1, 0) && nnpad_kb_vk(6) == 'Q';
            h->key('E', 1); h->state(0, &btn, st, &attr); ok = ok && (btn & 0xffff) == 1ull << 1; h->key('E', 0);
            lock(); cfg_load(0); unlock();
            ok = ok && nnpad_kb_vk(1) == 'E' && nnpad_kb_vk(8) == VK_LSHIFT;
            ok = ok && nnpad_kb_reset() && nnpad_kb_vk(1) == KB2(VK_BACK, 'V') && nnpad_kb_vk(8) == KB2(VK_LSHIFT, 'E');
            check(ok, "keyboard remap, two boxes a row: one box set, swaps within the row, a key taken from another binding, an emptied first box");
        }
        /* rebinding from the file, reloaded while running */
        Sleep(1100);
        write_text(path, "[keyboard]\r\nplayer = none\r\nX = U\r\nR = none\r\nY = F\r\nZR = MOUSE5, O\r\nWALK = none\r\nmouse_camera = on\r\nmouse_invert_y = on\r\nmouse_sensitivity = 2.0\r\n");
        Sleep(1100); nnpad_poll(1);
        ok = 1;
        h->key('U', 1); h->state(0, &btn, st, &attr); ok = ok && (btn & 0xffff) == 1ull << 2; h->key('U', 0);
        h->key(VK_LBUTTON, 1); h->state(0, &btn, st, &attr); ok = ok && (btn & 0xffff) == 0; h->key(VK_LBUTTON, 0);
        h->key(VK_XBUTTON2, 1); h->state(0, &btn, st, &attr); ok = ok && (btn & 0xffff) == 1ull << 9; h->key(VK_XBUTTON2, 0);
        h->key('O', 1); h->state(0, &btn, st, &attr); ok = ok && (btn & 0xffff) == 1ull << 9; h->key('O', 0);
        h->key('W', 1); h->key(VK_LCONTROL, 1); h->state(0, &btn, st, &attr); ok = ok && st[1] == 32767; h->key('W', 0); h->key(VK_LCONTROL, 0);
        check(ok, "rebound in the file while running: X = U, ZR = MOUSE5 or O, WALK = none");
        h->state(0, &btn, st, &attr); Sleep(20); h->mouse(6, 6); h->state(0, &btn, st, &attr);
        check(st[3] > 0 && st[2] > rx1 * 3 / 2, "mouse_invert_y = on: mouse down = stick up; mouse_sensitivity = 2: about twice the deflection");
        h->kb(0);
        h->state(0, &btn, st, &attr);
        check(btn == 0 && st[0] == 0 && st[1] == 0, "keyboard off again: player 1 is the pad alone");
    }

    /* ---- [controller] logical button remapping, swap, unbind, persistence, raw state & prompt query */
    {
        unsigned g0 = nnpad_bindings_gen();
        int ok = nnpad_pad_bind(6, 8, 1);           /* swap L (6) and ZL (8) */
        ok = ok && nnpad_bindings_gen() > g0 && nnpad_pad_bind_mask(6) == (1u << 8) && nnpad_pad_bind_mask(8) == (1u << 6);
        ok = ok && nnpad_pad_prompt_button(6) == 8 && nnpad_pad_prompt_button(8) == 6;
        vj_clear(js[0], SDL_GAMEPAD_BUTTON_COUNT, 6);
        SDL_SetJoystickVirtualAxis(js[0], SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 32767); settle();
        h->state(0, &btn, st, &attr);
        NnPadState raw;
        ok = ok && (btn & 0xffff) == (1ull << 6) && nnpad_get_raw(0, &raw) && (raw.buttons & 0xffff) == (1ull << 8);
        SDL_SetJoystickVirtualAxis(js[0], SDL_GAMEPAD_AXIS_LEFT_TRIGGER, -32768);
        SDL_SetJoystickVirtualButton(js[0], SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, true); settle();
        h->state(0, &btn, st, &attr);
        ok = ok && (btn & 0xffff) == (1ull << 8);
        SDL_SetJoystickVirtualButton(js[0], SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, false);
        /* unbind Y (3) to none */
        ok = ok && nnpad_pad_bind(3, -1, 0) && nnpad_pad_bind_mask(3) == 0 && nnpad_pad_prompt_button(3) == -1;
        SDL_SetJoystickVirtualButton(js[0], SDL_GAMEPAD_BUTTON_WEST, true); settle();
        h->state(0, &btn, st, &attr);
        ok = ok && (btn & 0xffff) == 0;
        SDL_SetJoystickVirtualButton(js[0], SDL_GAMEPAD_BUTTON_WEST, false);
        /* reload from controllers.ini to confirm persistence */
        lock(); cfg_load(0); unlock();
        ok = ok && nnpad_pad_bind_mask(6) == (1u << 8) && nnpad_pad_bind_mask(8) == (1u << 6) && nnpad_pad_bind_mask(3) == 0;
        /* reset back to defaults */
        ok = ok && nnpad_pad_reset() && nnpad_pad_bind_mask(6) == (1u << 6) && nnpad_pad_bind_mask(8) == (1u << 8) && nnpad_pad_bind_mask(3) == (1u << 3);
        vj_clear(js[0], SDL_GAMEPAD_BUTTON_COUNT, 6); settle();
        check(ok, "[controller] remap API: swap L/ZL, unbind Y, nnpad_get_raw stays unremapped, prompt query reflects remap, persists & resets");
    }

    /* ---- 8 pads, slot assignment */
    {
        int ok = 1;
        for (int i = 1; i < 8; i++) { id[i] = vj_make(i, 0x100 + i, 1, 0); settle(); js[i] = SDL_OpenJoystick(id[i]); }
        for (int i = 0; i < 8; i++) if (h->style(i) != 1) ok = 0;
        check(ok, "8 pads attached one after another: players 1..8 all present");
        ok = 1;
        for (int i = 0; i < 8; i++) {
            vj_clear(js[i], SDL_GAMEPAD_BUTTON_COUNT, 6);
            SDL_SetJoystickVirtualButton(js[i], SDL_GAMEPAD_BUTTON_EAST, true);
            settle();
            for (int p = 0; p < 8; p++) { h->state(p, &btn, st, &attr); if ((btn & 1) != (p == i ? 1u : 0u)) ok = 0; }
            SDL_SetJoystickVirtualButton(js[i], SDL_GAMEPAD_BUTTON_EAST, false);
        }
        check(ok, "pad k (attach order) drives exactly player k, no crosstalk between the 8");
        ok = g_vj[7].pidx == 7;
        check(ok, "player index 7 set on the 8th pad (LED/lightbar slot)");
        SDL_CloseJoystick(js[2]); SDL_DetachVirtualJoystick(id[2]); js[2] = NULL; id[2] = 0; settle();
        check(h->style(2) == 0 && h->style(1) == 1 && h->style(3) == 1, "pad 3 unplugged: only player 3 disappears, the others keep their slots");
        SDL_CloseJoystick(js[5]); SDL_DetachVirtualJoystick(id[5]); settle();
        id[8] = vj_make(8, 0x200, 1, 0); settle(); js[8] = SDL_OpenJoystick(id[8]);
        check(h->style(2) == 1 && h->style(5) == 0, "a NEW pad takes the first free slot (player 3) while player 6 is empty");
        SDL_CloseJoystick(js[8]); SDL_DetachVirtualJoystick(id[8]); settle();
        id[5] = vj_make(5, 0x105, 1, 0); settle(); js[5] = SDL_OpenJoystick(id[5]);
        vj_clear(js[5], SDL_GAMEPAD_BUTTON_COUNT, 6); SDL_SetJoystickVirtualButton(js[5], SDL_GAMEPAD_BUTTON_EAST, true); settle();
        h->state(5, &btn, st, &attr); ok = btn & 1; h->state(2, &btn, st, &attr); ok = ok && !(btn & 1) && h->style(2) == 0;
        SDL_SetJoystickVirtualButton(js[5], SDL_GAMEPAD_BUTTON_EAST, false);
        check(ok, "pad 6 replugged while player 3 is also free: it returns to ITS slot (player 6), not the first free one");
    }

    /* ---- remap from the ini, layout labels, hot reload */
    {
        char text[4096], g5[40];
        SDL_GUIDToString(SDL_GetJoystickGUIDForID(id[0]), g5, sizeof g5);
        vj_clear(js[0], SDL_GAMEPAD_BUTTON_COUNT, 6);
        SDL_SetJoystickVirtualButton(js[0], SDL_GAMEPAD_BUTTON_SOUTH, true); settle(); h->state(0, &btn, st, &attr);
        int before = btn == 1ull << 1;
        snprintf(text, sizeof text,
                 "[general]\r\nlayout = positional\r\ndeadzone = 0.10\r\n[keyboard]\r\nplayer = none\r\n"
                 "[device %s]\r\nlayout = labels\r\nmap.PLUS = north, button14\r\nmap.MINUS = none\r\nmap.Y = none\r\naxis.RX = leftx\r\ninvert.LY = on\r\nrumble = off\r\n", g5);
        Sleep(1100);
        write_text(path, text);
        Sleep(1100); nnpad_poll(1);
        h->state(0, &btn, st, &attr);
        check(before && btn == 1ull << 0, "ini edited while running: reloaded within ~1 s; layout=labels turns south (printed A on this pad) into Pro A");
        vj_clear(js[0], SDL_GAMEPAD_BUTTON_COUNT, 6);
        SDL_SetJoystickVirtualButton(js[0], SDL_GAMEPAD_BUTTON_NORTH, true); settle(); h->state(0, &btn, st, &attr);
        check(btn == 1ull << 10, "remap: north -> Plus (map.PLUS); X no longer gets north");
        vj_clear(js[0], SDL_GAMEPAD_BUTTON_COUNT, 6);
        SDL_SetJoystickVirtualButton(js[0], SDL_GAMEPAD_BUTTON_BACK, true); settle(); h->state(0, &btn, st, &attr);
        check(btn == 0, "remap: map.MINUS = none removes the button");
        vj_clear(js[0], SDL_GAMEPAD_BUTTON_COUNT, 6);
        SDL_SetJoystickVirtualAxis(js[0], SDL_GAMEPAD_AXIS_LEFTX, 32767); settle(); h->state(0, &btn, st, &attr);
        check(st[2] == 32767, "remap: axis.RX = leftx (left stick x drives the Pro right-stick x)");
        SDL_SetJoystickVirtualAxis(js[0], SDL_GAMEPAD_AXIS_LEFTX, 0);
        SDL_SetJoystickVirtualAxis(js[0], SDL_GAMEPAD_AXIS_LEFTY, -32768); settle(); h->state(0, &btn, st, &attr);
        check(st[1] == -32767, "remap: invert.LY = on flips the up/down axis");
        SDL_SetJoystickVirtualAxis(js[0], SDL_GAMEPAD_AXIS_LEFTY, 0);
        h->vibrate(0, 1.0f, 1.0f);
        check(g_vj[0].lo == 0 && g_vj[0].hi == 0, "rumble = off for this device: nothing reaches the pad");
        /* writer used by --pad-map: write a mapping, reload, effect */
        {
            Dev dd; DevCfg c;
            memset(&dd, 0, sizeof dd); snprintf(dd.guid, sizeof dd.guid, "%s", g5); snprintf(dd.name, sizeof dd.name, "Selftest pad 0");
            cfg_init_dev(&c);
            c.map[3][0] = mk(SK_BTN, SDL_GAMEPAD_BUTTON_EAST, 0); c.map[3][1] = mk(SK_AXP, 3, 1); c.nmap[3] = 2; c.nmap[0] = 0;      /* Y <- east, axis3+ */
            c.axis[0] = mk(SK_AXF, SDL_GAMEPAD_AXIS_RIGHTX, 0); c.has_axis[0] = 1; c.inv[0] = 1;
            Sleep(1100);
            write_device(&dd, &c);
            Sleep(1100); nnpad_poll(1);
            vj_clear(js[0], SDL_GAMEPAD_BUTTON_COUNT, 6);
            SDL_SetJoystickVirtualButton(js[0], SDL_GAMEPAD_BUTTON_EAST, true);
            SDL_SetJoystickVirtualAxis(js[0], SDL_GAMEPAD_AXIS_RIGHTX, 32767); settle(); h->state(0, &btn, st, &attr);
            check((btn & 0xffff) == (1ull << 3) && st[0] == -32767, "--pad-map writer round trip: [device] section written, reloaded; map.Y = east, axis.LX = rightx inverted");
        }
        /* source detection used by --pad-map */
        {
            char names[8][24]; int n;
            vj_clear(js[0], SDL_GAMEPAD_BUTTON_COUNT, 6);
            SDL_SetJoystickVirtualButton(js[0], SDL_GAMEPAD_BUTTON_WEST, true); settle();
            lock(); n = active_sources(dev_of(0), names, 8); unlock();
            check(n == 1 && !strcmp(names[0], "west"), "--pad-map / --pad-test source detection names the pressed button (west)");
            vj_clear(js[0], SDL_GAMEPAD_BUTTON_COUNT, 6);
        }
        /* [players]: a GUID pins the device to a slot, none removes a slot */
        {
            char g3[40];
            SDL_GUIDToString(SDL_GetJoystickGUIDForID(id[3]), g3, sizeof g3);
            snprintf(text, sizeof text, "[keyboard]\r\nplayer = none\r\n[players]\r\nplayer1 = %s\r\nplayer2 = none\r\n", g3);
            Sleep(1100); write_text(path, text); Sleep(1100); nnpad_poll(1);
            vj_clear(js[3], SDL_GAMEPAD_BUTTON_COUNT, 6);
            SDL_SetJoystickVirtualButton(js[3], SDL_GAMEPAD_BUTTON_EAST, true); settle(); h->state(0, &btn, st, &attr);
            check((btn & 1) == 1 && h->style(1) == 0, "[players]: player1 = <GUID of pad 4> puts that pad on player 1; player2 = none leaves slot 2 empty");
            SDL_SetJoystickVirtualButton(js[3], SDL_GAMEPAD_BUTTON_EAST, false);
        }
    }

    /* ---- a joystick SDL has no mapping for */
    {
        SDL_JoystickID fill = vj_make(12, 0x600, 1, 0), rid;
        SDL_Joystick *rj, *fj;
        int p = -1, raw_has = 0;
        Sleep(1100); write_text(path, "[keyboard]\r\nplayer = none\r\n"); Sleep(1100); nnpad_poll(1);       /* back to the default player assignment */
        settle();
        fj = SDL_OpenJoystick(fill);                         /* fills the last free slot: 8 pads */
        rid = vj_make(10, 0x400, 0, 0);
        rj = SDL_OpenJoystick(rid);
        for (int a = 0; a < 6; a++) SDL_SetJoystickVirtualAxis(rj, a, -32768);      /* [storybook] axes resting at one end, as a mouse receiver's */
        settle();
        check(rid != 0 && !SDL_IsGamepad(rid), "a virtual joystick of unknown type has NO gamepad mapping");
        for (int i = 0; i < 8; i++) { lock(); Dev *d = dev_of(i); if (d && !d->gp) raw_has = 1; unlock(); }
        check(raw_has == 0, "8 slots full: a 9th device gets no slot and does not disturb the others");
        SDL_CloseJoystick(js[7]); SDL_DetachVirtualJoystick(id[7]); js[7] = NULL; id[7] = 0; settle();
        for (int i = 0; i < 8; i++) { lock(); Dev *d = dev_of(i); int raw = d && !d->gp; unlock(); if (raw) p = i; }
        check(p >= 0, "the unmapped joystick is opened as a plain joystick and gets the free slot");
        if (p >= 0) {
            h->state((uint32_t)p, &btn, st, &attr);
            check(st[0] == 0 && st[1] == 0 && st[2] == 0 && st[3] == 0, "unmapped joystick with every axis resting at -32768 (a mouse receiver): both sticks read centred");
            for (int a = 0; a < 6; a++) SDL_SetJoystickVirtualAxis(rj, a, 0);
            settle(); h->state((uint32_t)p, &btn, st, &attr);
            SDL_SetJoystickVirtualButton(rj, 1, true); settle(); h->state((uint32_t)p, &btn, st, &attr);
            int a = btn == 1ull << 0;
            SDL_SetJoystickVirtualButton(rj, 1, false); SDL_SetJoystickVirtualButton(rj, 0, true); settle(); h->state((uint32_t)p, &btn, st, &attr);
            int b = btn == 1ull << 1;
            SDL_SetJoystickVirtualButton(rj, 0, false); SDL_SetJoystickVirtualHat(rj, 0, SDL_HAT_UP); settle(); h->state((uint32_t)p, &btn, st, &attr);
            int u = btn == 1ull << 13;
            SDL_SetJoystickVirtualHat(rj, 0, SDL_HAT_CENTERED); SDL_SetJoystickVirtualAxis(rj, 0, 32767); settle(); h->state((uint32_t)p, &btn, st, &attr); int sx = st[0]; SDL_SetJoystickVirtualAxis(rj, 0, 0); SDL_SetJoystickVirtualAxis(rj, 1, -32768); settle(); h->state((uint32_t)p, &btn, st, &attr);
            int s = sx == 32767 && st[0] == 0 && st[1] == 32767;
            if (!(a && b && u && s)) printf("    a=%d b=%d u=%d s=%d btn=%llx stick %d %d\n", a, b, u, s, (unsigned long long)btn, st[0], st[1]);
            check(a && b && u && s, "fallback default for an unmapped joystick: button1 = A, button0 = B, hat up = d-pad up, axes 0/1 = left stick (y inverted)");
            SDL_SetJoystickVirtualAxis(rj, 0, 0); SDL_SetJoystickVirtualAxis(rj, 1, 0);
        }
        SDL_CloseJoystick(rj); SDL_DetachVirtualJoystick(rid);
    }

    /* ---- a hand-edited file with [players] but no [keyboard] */
    {
        char tp[MAX_PATH];
        snprintf(tp, sizeof tp, "%s.partial", path);
        write_text(tp, "[general]\r\n[players]\r\nplayer1 = 03000000efbe00006d04000000000000\r\n\r\n[controller]\r\nA = B\r\n");
        cfg_ensure_keyboard_section(tp);
        char *t = read_file(tp, NULL);
        int heads = 0;
        for (const char *q = t; q && (q = strstr(q, "\n[")); q++) heads++;      /* [players], [controller], then the added [keyboard] */
        check(t && has_section(t, "keyboard") && heads == 3, "missing [keyboard] added alone: no second [players] or [controller] to undo the user's");
        free(t); DeleteFileA(tp);
    }

    /* ---- clean up */
    for (int i = 0; i < 8; i++) { if (id[i] && js[i]) { SDL_CloseJoystick(js[i]); SDL_DetachVirtualJoystick(id[i]); } }
    settle();
    check(h->style(0) == 0 && h->style(7) == 0, "all pads detached: no player present");
    h->test_mode(0);
    printf("pad self-test: %d passed, %d failed\n", g_t_pass, g_t_fail);
    printf("PAD SELFTEST %s (%d/%d)\n", g_t_fail ? "FAILED" : "PASSED", g_t_pass, g_t_pass + g_t_fail);
    return g_t_fail;
}
