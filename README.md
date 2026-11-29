# Affogato

A template for static recompilations of Nintendo Switch games on PC: the game's AArch64 code is translated to C on the
player's PC from their own dump and runs on a re-implemented system layer (threads, file system, input, audio, NVN on
Vulkan). Create a repository from it for each game and fill in the one game folder.

**No game code, game assets, Nintendo SDK code or keys are in this repository.** Everything derived from a dump is
generated locally into `targets/`, `build/`, `cache/` and `runtime/gen/`, which git ignores.

## Layout

| Folder | What |
|---|---|
| `tools/wtbuild` | The build tool (Rust): checks the dump, converts NSO to ELF, lifts to C, compiles, links. `tools/wtbuild/README.md` |
| `lifter/` | The lifter's history and licence (the code is `tools/wtbuild/src/lifter`) |
| `runtime/` | The system layer the lifted code runs on: nn::* services, NVN on Vulkan / OpenGL, the PC settings panel |
| `launcher/` | One window to set up, build and play (C++17, SDL3, RmlUi). `launcher/README.md` |
| `tests/`, `tools/lifter-check` | Tests of the shared code |
| `games/standin/` | The game folder, empty: it accepts no dump and patches nothing |

The game folder holds everything that is true of one game only:

| In `games/<game>/` | What |
|---|---|
| `wtbuild/mod.rs` | The dump it accepts (sizes, SHA-256, build IDs), the addresses the lifter sends to host functions (`HOST_OVERRIDES`), instruction patches (`patches`), its runtime sources and exports. Compiled into wtbuild as `crate::game` |
| `lifter/` | `sdklift_roots.txt`, `sdklift_install.txt` (SDK functions lifted from the player's sdk; written for nnSdk 13.3.2), `fps_counters.txt` |
| `runtime/game_shim_eh.c` | The game library's own code: the `h_<name>` host versions of game functions, and what it exports to the runtime |
| `runtime/language_pick.h` | The languages the game takes |
| `runtime/nvn_vk_store.c` | How the game's shader containers get into the store that is prepared before play |

## Starting a game

1. Create a repository from this template and rename `games/standin` to `games/<yours>`.
2. Point `tools/wtbuild/src/main.rs` (`#[path = ...] mod game;`) at it and set `NAME` in its `wtbuild/mod.rs`.
3. Fill in the dump identity (`EXEFS`, `REQUIRED`, `ROMFS_FILES`, `ROMFS_MANIFEST`) and `is_game`. Until then
   `wtbuild setup` stops at `verify`.
4. `wtbuild smoke` builds the runtime and a stand-in program with no dump; `wtbuild setup --dump <folder>` builds a game.
5. Game fixes go in the game folder: an address in `HOST_OVERRIDES` and its `h_<name>` in `game_shim_eh.c`, more
   sources in `RUNTIME_SOURCES`, settings of its own as rows of `runtime/pcmenu.c`.

## Still fitted to the first game

None of this calls into a game any more, but it was written against one game and will want another look for the next:

- The renderer (`runtime/nvn_vk_m4.c`, `nvn_vk_draw.c`, `nvn_vk_fsr.c`): film grain, the HDR tonemap, FSR's passes and
  the resolution scale find their places by that game's shaders and render-target sizes. For another game they do
  nothing until taught its own; FSR also needs the game to jitter its camera (`game_fsr_*` in `game_shim_eh.c`).
- `graphics.ini` keys that need a host function in the game: `frame_rate` above 60, `cutscene_fps`, `model_lod`,
  `film_grain`, `aspect_ratio`, `hud_area`.
- The launcher: its art is Witch Time's (the wheel's rings spell the name in runes), and its build-time and
  disk-space numbers are that game's. Its name, app id and update address are three defines in
  `launcher/src/platform.h`; it does not update itself until one is set. Converted textures are switched off (`TEXTURES` in `launcher/src/app.cpp`) until a game's build
  tool has a `textures` command.
- Names: `wtbuild`, `witch-time-game`, `libwitchtime.so` and the `WT_*` variables. The launcher is `recomp-launcher`.
- Comments say where a behaviour was found ("B3", "Bayonetta 3", `[witchtime]`): history, not conditions.

## Licence and credits

GPL-3.0. The lifter and runtime come from [B2recomp](https://github.com/K0NL/B2recomp) (K0NL), which builds on
[ssbu-recomp](https://github.com/Denkishi/ssbu-recomp) (Denkishi). See `NOTICE.md` and `LICENSE`.
