/* Dynamic in-game button prompt icons (PlayStation / Xbox / Keyboard & Mouse / Switch).
 * Implemented per game in games/<name>/runtime/prompts.c and hooked from runtime/nvn_gl.c. */
#ifndef PROMPTS_H
#define PROMPTS_H
#include <stddef.h>
#include <stdint.h>

/* State key for an identified prompt atlas. Changes whenever the active prompt family,
 * face-button layout, or relevant keyboard/mouse bindings change, triggering a live re-upload. */
uint64_t prompts_state_key(int atlas_id);

/* Identify an unmodified game button-prompt texture from its NVN metadata and swizzled bytes.
 * Returns a positive atlas id if recognized, or 0 for all other textures (including user mods). */
int prompts_identify(int nvn_format, int w, int h, int levels, int layers, size_t data_size, const uint8_t *swizzled);

/* Returns non-zero if this identified atlas currently needs RGBA-level patching (used for
 * compressed atlases like ASTC4 so they skip pre-decoded caches only when patching is active). */
int prompts_needs_rgba_patch(int atlas_id);

/* Patch an identified atlas's level-0 linear RGBA8 pixel buffer in-place before GPU upload. */
void prompts_patch(int atlas_id, uint8_t *linear_rgba, int w, int h, int nvn_format);

#endif
