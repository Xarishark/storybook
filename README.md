<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/storybook-logo-dark.svg">
    <img src="docs/images/storybook-logo.svg" alt="Storybook" width="560">
  </picture>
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

### 1. Build `wtbuild`

```bash
cargo build --release --manifest-path tools/wtbuild/Cargo.toml
```

### 2. Run setup

Pass either your own `.xci` / `.nsp` file directly (with your console's `prod.keys` via `--keys` or auto-discovered from standard locations like `~/.switch/prod.keys`), or an already-extracted dump folder containing `exefs/` and `romfs/`:

```bash
# Directly from an XCI/NSP + prod.keys
tools/wtbuild/target/release/wtbuild setup --dump "/path/to/Bayonetta Origins Cereza and the Lost Demon.xci" --keys /path/to/prod.keys

# Or from an extracted dump folder
tools/wtbuild/target/release/wtbuild setup --dump dump
```

### 3. Run the game

```bash
mkdir -p build/run && cd build/run
WT_ROMFS=../../targets/romfs ../witch-time-game ../../targets/exefs/main.elf
```

## Layout

| Folder | What |
|---|---|
| `games/storybook/` | Game-specific configuration: dump verification (`wtbuild/mod.rs`), SDK lift roots (`lifter/`), and runtime hooks (`runtime/`) |
| `tools/wtbuild/` | Rust build tool: Switch XCI/NSP extraction, dump verification, NSO-to-ELF conversion, AArch64-to-C lifter, compiler and linker |
| `runtime/` | Host system layer (`nn::*` services, NVN on Vulkan / OpenGL, audio, input, PC settings panel) |
| `launcher/` | Desktop launcher (C++17, SDL3, RmlUi) |
| `tests/`, `tools/lifter-check/` | Shared runtime and lifter regression tests |

## Licence and credits

GPL-3.0. Built on [Affogato](https://github.com/Zexyen/Affogato), whose lifter and runtime come from [B2recomp](https://github.com/K0NL/B2recomp) (K0NL) and [ssbu-recomp](https://github.com/Denkishi/ssbu-recomp) (Denkishi). See [NOTICE.md](NOTICE.md) and [LICENSE](LICENSE).

The logo lettering is set in [Cinzel Decorative](https://fonts.google.com/specimen/Cinzel+Decorative) by Natanael Gama
(SIL Open Font License 1.1), converted to outlines; the font file itself is not included. The launcher uses
[Marcellus](https://fonts.google.com/specimen/Marcellus) and [Source Sans 3](https://fonts.google.com/specimen/Source+Sans+3)
(SIL Open Font License 1.1, `launcher/ui/fonts/`).
