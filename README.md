<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/storybook-logo-dark.svg">
    <img src="docs/images/storybook-logo.svg" alt="Storybook" width="560">
  </picture>
</p>

<p align="center">
  <a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>
</p>

# Storybook

An unofficial static recompilation of **Bayonetta Origins: Cereza and the Lost Demon** (Nintendo Switch, Title ID `0100CF5010FEC000`, `nnSdk 13.3.2`) for PC, built on the [Affogato](https://github.com/Zexyen/Affogato) recompilation template. It builds the game on your PC from your own legally dumped copy.

**No copyrighted game code, game assets, Nintendo SDK code, firmware or keys are included in this repository.** Everything derived from your own copy of the game is generated locally into `dump/`, `targets/`, `build/`, `cache/` and `runtime/gen/`, which git ignores.

## Supported version

- **Bayonetta Origins: Cereza and the Lost Demon** (`0100CF5010FEC000`), `main` build ID `a1ce2940d813acab`, `nnSdk 13.3.2` (231 RomFS files)

## Building from your own dump

### Prerequisites (Linux)

- Rust (`cargo`), `clang`, `lld`
- SDL3, Vulkan headers, `glslang`, FFmpeg, OpenGL development libraries

### 1. Build `sbbuild`

```bash
cargo build --release --manifest-path tools/sbbuild/Cargo.toml
```

### 2. Run setup

Pass your own `.nup` directly (an unencrypted package that can hold the game with its update and DLC: no keys needed; make one from your dump with [NUP](https://github.com/a55uka/nup)), or your own `.xci` / `.nsp` file directly (with your console's `prod.keys` via `--keys` or auto-discovered from standard locations like `~/.switch/prod.keys`, and for a package with a console-personalized ticket your `title.keys`, beside `prod.keys` or via `--title-keys`), or an already-extracted dump folder containing `exefs/` and `romfs/`:

```bash
# Directly from a .nup (no keys)
tools/sbbuild/target/release/sbbuild setup --dump "/path/to/Bayonetta Origins Cereza and the Lost Demon.nup"

# Directly from an XCI/NSP + prod.keys
tools/sbbuild/target/release/sbbuild setup --dump "/path/to/Bayonetta Origins Cereza and the Lost Demon.xci" --keys /path/to/prod.keys

# Or from an extracted dump folder
tools/sbbuild/target/release/sbbuild setup --dump dump
```

### 3. Run the game

```bash
mkdir -p build/run && cd build/run
SB_ROMFS=../../targets/romfs ../storybook-game ../../targets/exefs/main.elf
```

## Upscaling

Experimental FSR 3.1 (Native AA and Quality to Ultra Performance), and experimental DLSS (Windows and Linux), FSR 4 and Intel XeSS Super Resolution (Windows), whose vendor files the launcher downloads once you accept their licence (*Settings → Upscaling*: Get DLSS, Get FSR 4, Get XeSS), or your own DLLs.

## RecompLauncher

Storybook ships [`recomplauncher.json`](recomplauncher.json) in every release for [RecompLauncher](https://recomplauncher.com):
pick your `.nup` (no keys), your NSP/XCI file (with your `prod.keys`) or your extracted dump folder there and it builds the game with no window
(`storybook-launcher --prepare`, with `sbbuild setup`'s arguments), shows the display, graphics, upscaling and controller settings
on the game's page, and starts the game with `storybook-launcher --play`.

Started by RecompLauncher (`RECOMPLAUNCHER=1`), the launcher does not look for updates, as RecompLauncher installs them,
and your settings, saves, logs (the last five runs) and shader caches are kept in the game folder's `recompdata/`
(`--data <folder>` or `SB_DATA` does the same anywhere; nothing is copied in from `config/` or `build/userdata`),
while the built game stays in `build/` and `targets/`. Big Picture mode starts the game borderless when `graphics.ini`
says windowed, and with Button prompts on Auto the prompts follow the controller RecompLauncher names until the game
sees one. On Linux a release comes as a `.tar.gz` and as an `.AppImage` of the same folder, which RecompLauncher unpacks
when it installs it.

## Layout

| Folder | What |
|---|---|
| `games/storybook/` | Game-specific configuration: dump verification (`sbbuild/mod.rs`), SDK lift roots (`lifter/`), and runtime hooks (`runtime/`) |
| `tools/sbbuild/` | Rust build tool: Switch XCI/NSP extraction, dump verification, NSO-to-ELF conversion, AArch64-to-C lifter, compiler and linker |
| `runtime/` | Host system layer (`nn::*` services, NVN on Vulkan / OpenGL, audio, input, PC settings panel) |
| `launcher/` | Desktop launcher (C++17, SDL3, RmlUi) |
| `tests/`, `tools/lifter-check/` | Shared runtime and lifter regression tests |

## Licence and credits

GPL-3.0. Built on [Affogato](https://github.com/Zexyen/Affogato), whose lifter and runtime come from [B2recomp](https://github.com/K0NL/B2recomp) (K0NL) and [ssbu-recomp](https://github.com/Denkishi/ssbu-recomp) (Denkishi). See [NOTICE.md](NOTICE.md) and [LICENSE](LICENSE).

The logo lettering is set in [Cinzel Decorative](https://fonts.google.com/specimen/Cinzel+Decorative) by Natanael Gama
(SIL Open Font License 1.1), converted to outlines; the font file itself is not included. The launcher uses
[Marcellus](https://fonts.google.com/specimen/Marcellus) and [Source Sans 3](https://fonts.google.com/specimen/Source+Sans+3)
(SIL Open Font License 1.1, `launcher/ui/fonts/`).
