/* Host side of nn::hid devices: the one interface nnhid.c uses to read pads (nnpad_sdl.c implements it with SDL3).
 * Button numbers are the Pro Controller bits of nnhid.c (0 A, 1 B, 2 X, 3 Y, 4 StickL, 5 StickR, 6 L, 7 R, 8 ZL, 9 ZR,
 * 10 Plus, 11 Minus, 12 Left, 13 Up, 14 Right, 15 Down). Players are 0..7. */
#ifndef NNPAD_H
#define NNPAD_H
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint64_t buttons;           /* bits 0..15 only (the stick-as-button bits are derived by nnhid.c) */
    int lx, ly, rx, ry;         /* -32767..32767, up/right positive, dead zone and circular normalisation applied */
    int wired;                  /* 0 = bluetooth / wireless */
    int has_motion;             /* the device has a gyro and accelerometer */
    float accel[3];             /* in G, Nintendo axes (see nnpad_sdl.c; the frame is NOT VERIFIED against a console) */
    float gyro[3];              /* in revolutions per second, same axes */
} NnPadState;

int  nnpad_button_prompts(void);                /* [Recomps#1] [general] button_prompts: 1 switch, 2 playstation, 3 xbox, 4 keyboard (auto resolved) */
void nnpad_prompts_used(int keyboard);          /* player 1 used a pad (0) or the keyboard / mouse (1): button_prompts = auto follows */
int  nnpad_prompts_by_letter(void);             /* [Recomps#1] finding 148: player 1's face buttons by printed letter (A = the bottom button) */
const char *nnpad_prompts_setting(void);
int  nnpad_prompts_set(const char *val);
const char *nnpad_layout_setting(void);
int  nnpad_layout_set(const char *val);
const char *nnpad_deadzone_setting(void);      /* [general] deadzone, "0.10" */
int  nnpad_deadzone_set(const char *val);      /* 0.00 .. 0.90, applies at once */
int  nnpad_init(void);                           /* SDL up (no video, no window); 0 = failed. Also loads controllers.ini. */
void nnpad_poll(int force);                      /* hot-plug, config reload; cheap when called often (at most once per 4 ms) */
int  nnpad_present(int player);                  /* a device is assigned to this player slot */
int  nnpad_get(int player, NnPadState *out);     /* 0 = none; applies [controller] button remapping */
int  nnpad_get_raw(int player, NnPadState *out); /* 0 = none; unremapped hardware/layout state (for menu navigation & press-to-bind capture) */
uint64_t nnpad_remap_buttons(uint64_t raw);      /* applies [controller] button remapping to bits 0..15 */
void nnpad_rumble(int player, float low, float high);   /* amplitudes 0..1 of the low and high band */
void nnpad_disconnect(int player);               /* DisconnectNpad: hidden until one of its buttons is pressed */
int  nnpad_keyboard_player(void);                /* 0..7, -1 = nobody; fixed once resolved (see controllers.ini) */

#define KB_N 25
int  nnpad_kb_vk(int idx);                       /* configured virtual key(s): vk1 | (vk2 << 8). 0..15 = Pro buttons, 16..19 = LStick L/U/R/D, 20..23 = RStick L/U/R/D, 24 = walk; 0 = unbound */
int  nnpad_kb_primary_vk(int idx);               /* primary virtual key for idx (0 = unbound), for dynamic button prompts */
int  nnpad_kb_default_vk(int idx);               /* built-in Storybook default packed virtual key(s) for idx */
int  nnpad_kb_set(int idx, int vk_packed);       /* sets binding idx (0 = unbound) and persists [keyboard] in controllers.ini */
int  nnpad_kb_bind_key(int idx, int vk, int clear_conflicts); /* interactive capture: binds idx to single key vk (0 = unbind), optionally clearing vk from other bindings */
int  nnpad_kb_bind_col(int idx, int col, int vk); /* the PC panel: vk (0 = empty) into box col (0 first, 1 second) of idx, the other box kept; swaps within the row, clears vk from other bindings */
int  nnpad_kb_reset(void);                       /* resets all keyboard (+ mouse) bindings to Storybook defaults and persists [keyboard] */
int  nnpad_key_vk(const char *name);             /* one key name of controllers.ini (W, SPACE, LSHIFT, MOUSE1, ...) -> virtual key, 0 = unknown */
const char *nnpad_kb_key_name(int idx);          /* controllers.ini key name for idx ("A".."DOWN", "LSTICK_LEFT".."WALK") */
const char *nnpad_pro_name(int btn);             /* Switch Pro button name for 0..15 ("A".."DOWN") */
void nnpad_vk_name(int vk, char *out, size_t n); /* virtual key -> canonical controllers.ini name ("MOUSE1", "LSHIFT", "W", "none") */
void nnpad_vk_label(int vk, char *out, size_t n);/* virtual key -> short UI / prompt display label ("LMB", "L-Shift", "W", "None") */
void nnpad_kb_format(int packed_vk, char *out, size_t n, int for_ini); /* formats packed 1-2 keys for INI ("MOUSE1, O") or UI ("LMB / O") */

int  nnpad_mouse_cfg(float *sens, int *invert);  /* [keyboard] mouse_camera on? (+ sensitivity, invert-y) */
const char *nnpad_mouse_cam_setting(void);
int  nnpad_mouse_cam_set(const char *val);
const char *nnpad_mouse_inv_setting(void);
int  nnpad_mouse_inv_set(const char *val);
void nnpad_mouse_sens_setting(char *out, size_t n);
int  nnpad_mouse_sens_set(const char *val);

/* [controller] logical Switch button remapping (0..15 = Pro Controller buttons).
 * Each game button b has a 16-bit mask of physical Pro buttons that trigger it (default: 1u << b; 0 = unbound). */
uint16_t nnpad_pad_bind_mask(int game_btn);      /* physical button mask driving game_btn (0 = unbound) */
int  nnpad_pad_prompt_button(int game_btn);      /* primary physical Pro button 0..15 for dynamic prompts (-1 = unbound) */
int  nnpad_pad_set_mask(int game_btn, uint16_t mask); /* sets mask and persists [controller] in controllers.ini */
int  nnpad_pad_bind(int game_btn, int phys_btn, int swap_conflict); /* binds game_btn -> phys_btn (-1 = unbind); swaps if swap_conflict */
int  nnpad_pad_reset(void);                      /* resets all 16 controller buttons to identity and persists [controller] */
unsigned nnpad_bindings_gen(void);               /* monotonic counter bumped whenever keyboard or controller bindings change */

int  nnpad_tool(int argc, char **argv);          /* --pad-test / --pad-map <n> / SB_PAD_TEST: returns the exit code, or -1 if this is no tool request */

/* self-test hooks implemented by nnhid.c (they call the handlers the game calls) */
typedef struct {
    uint32_t (*style)(uint32_t id);
    void (*state)(uint32_t id, uint64_t *buttons, int32_t stick[4], uint32_t *attr);
    void (*vibrate)(uint32_t id, float low, float high);
    int (*six)(uint32_t id, float accel[3], float gyro[3], int *at_rest);
    void (*test_mode)(int on);
    uint32_t (*led)(uint32_t id);
    void (*kb)(int on);                          /* keyboard + mouse = player 1, driven by key() / mouse() instead of the real devices */
    void (*key)(int vk, int down);
    void (*mouse)(int dx, int dy);               /* raw mouse counts, as the window gathers them */
} NnHidHooks;
int nnpad_selftest(const NnHidHooks *h);         /* number of failed checks; only virtual devices count while it runs */
#endif
