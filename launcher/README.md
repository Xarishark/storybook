# The launcher

One window for setting up, building and playing: it checks your dump, runs the build with live progress, lists mods,
edits `config/graphics.ini`, and then starts the game in the same window. C++17, SDL3 and
[RmlUi](https://github.com/mikke89/RmlUi) on SDL's GPU API. Linux and Windows; on macOS it builds (Homebrew's `sdl3`
and `freetype`), draws its screens with Metal, starts the game as `build/storybook-game`, as on Windows, and is also
put in a bundle, `build/Storybook.app` (`macos/make_app.sh`); `--play` was run there, the screens were not tried by hand.

## Naming a project

`src/platform.h` holds what a project made from this template sets: `APP_NAME` (the window title, the title screen, the
shortcut), `APP_ID` (the windows' app id and the desktop entry) and `UPDATE_REPO` (`owner/name` of the GitHub repository
whose releases the launcher updates itself from; empty, it never looks). The program itself is
`storybook-launcher` (`LAUNCHER_NAME`, and the target in `CMakeLists.txt`). The wheel, hands and stripe in `ui/img` and the
icon are Storybook's art, kept as the look; the wheel's rings spell that name in runes.

## Build

Needs CMake 3.20+, a C++17 compiler, SDL3 3.2 or newer (with its CMake config) and FreeType. RmlUi 6.3 is fetched by
CMake, or pass `-DRMLUI_SOURCE_DIR=<checkout>` to build without network access.

```
cmake -S launcher -B build/launcher -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/launcher
./build/storybook-launcher
```

On Windows it is cross-built with llvm-mingw (`-DCMAKE_TOOLCHAIN_FILE=<mingw toolchain>`, as the release workflow
does), statically linked but for `SDL3.dll`, and also makes the top-level `storybook-launcher.exe`, a small program that starts
`build\storybook-launcher.exe` (a zip cannot hold a link).

The program is written to `build/storybook-launcher` and finds the repository from its own folder (or from `LAUNCHER_REPO`).
The screens are in `launcher/ui` (RML and RCSS) and are read at start, so they can be changed without rebuilding.

## Releases

`.github/workflows/release.yml` builds the launcher on Ubuntu 22.04 with SDL3 (`release-3.4.18`). Pushing a tag such
as `v0.1.0` publishes a release with `Storybook-<tag>-linux-x86_64.tar.gz` (and `-linux-aarch64`, built the same way
on an ARM runner and never run on a device): the part of the repository a player's PC reads plus
`build/storybook-launcher`, the `libSDL3.so.0` it uses, `build/sbbuild` (the build tool, `tools/sbbuild`), the runtime built
in CI (`prebuilt/`, with FFmpeg) and clang + lld (`deps/llvm`). Unpack it and run `./storybook-launcher`. Building the game then
needs only a Vulkan driver and OpenGL from the system ("Build (Linux)" in the main README). The same folder is also attached as
`Storybook-<tag>-<arch>.AppImage`: its first start copies it into a `Storybook` folder beside the AppImage
(`~/.local/share/Storybook` when that folder is read-only) and later starts play from there. Running the
workflow by hand only builds the archive and keeps it as a workflow artifact.

The same tag also publishes `Storybook-<tag>-windows-x86_64.zip`, cross-built on Ubuntu with llvm-mingw and then tested
on a Windows runner (`sbbuild smoke` against the runtime it ships): `storybook-launcher.exe`, `build\storybook-launcher.exe`, `SDL3.dll`,
`build\sbbuild.exe`, the runtime (`prebuilt\`, with FFmpeg) and LLVM's Windows clang + lld (`deps\llvm`). It needs only a Vulkan
driver ("Build (Windows)" in the main README). `Storybook-<tag>-macos-arm64.tar.gz` has the launcher, its bundle and the build tool only: the Mac builds the
runtime itself.

## How it works

- **Build.** Runs `sbbuild setup` (`build/sbbuild` in a release, `tools/sbbuild/target/release/sbbuild` in a checkout,
  built with cargo first; the launcher says so when it is missing) and reads its `[i/10]` step lines and `build/logs/compile.log` for
  progress. Stop sends SIGTERM (on Windows it ends the build's job object); the next build resumes.
- **Button hints.** The footer shows the game's own prompts (`gen:glyph`, drawn by `runtime/prompt_art.h`): those of the
  device used last, or of `button_prompts` in `config/controllers.ini` when that names one (read at start).
- **Mods.** Listed with `sbbuild mods-tree`; switches are written to `config/mods.ini` (the rules: `tools/sbbuild/README.md`, "Mods"). Code mods need a rebuild
  from the mods step, data mods apply at the next start.
- **Converted textures.** After a build that succeeds, `sbbuild textures` (#54) runs on the build screen unless `bc7_textures`
  is off or the drive lacks the room, which the screen says. It can be stopped; Settings shows its size and continues it.
  Remove sets `bc7_textures = off`, which later builds respect, and deletes `build/cache/bc7`.
  Turn off / Turn on (#136) only writes the key and keeps the folder: on a hard disk the pack's reads starve the game's own loading.
- **Play in the same window.** The runtime link step also makes `build/libstorybook.so`. The launcher loads it, hands its
  SDL window over (SDL global property `storybook.window`, which `runtime/display.c` adopts) and calls `sb_host_main`.
  When the game exits through `ExitProcess`, `plat_exit_hook` starts the launcher again (`storybook-launcher --returned
  <code>`), unless the player closed the window or it was started with `--play`. If `libstorybook.so` is missing or fails to load, the launcher hides its
  window and runs `build/storybook-game` instead. On Windows the game always runs that way, as
  `build\storybook-game.exe` with its own window. Either way the game's output goes to `build/run/storybook-game.log`, and the four runs before stay beside it as
  `storybook-game.1.log` to `.4.log`. With a data folder (`--data <folder>`, `SB_DATA`, or RecompLauncher's
  `RECOMPLAUNCHER_DATA`) the logs are in its `logs/`.
- **Updates.** A release build (`SB_VERSION` `vX.Y.Z`) asks GitHub for the latest release at start and, if it is
  newer, offers "Update to vX.Y.Z" on the title menu. That downloads this platform's archive with the system's `curl`,
  checks it against the SHA-256 digest GitHub lists for it (`build/sbbuild sha256`), unpacks it with `tar` (Windows 10 and 11 ship
  `curl` and `tar`), moves its files over the installed ones (keeping the player's `config/`) and starts the new
  launcher. The replaced files wait in `build/update` until the next start. A release launcher will not start a game
  that `build/built_version` says another release built (also after unpacking a release by hand); it opens the build
  screen. The next build redoes the steps the new
  sources feed (`REDO_ON_UPDATE` in `tools/sbbuild/src/setup.rs`).
- **Straight to the game.** `storybook-launcher --play` (on Windows `storybook-launcher.exe --play`) starts the game at once and ends
  when it does, for a Steam shortcut (Steam Deck game mode), Playnite, LaunchBox or a desktop entry. A release build first
  waits for the update check (up to 5 s): when a newer release is out, the launcher stays open and offers it, and Play
  there still ends with the game. It also stays when the game is not built yet, or was built by another release (the
  build screen). On Windows the top-level `storybook-launcher.exe` waits for `build\storybook-launcher.exe` and ends with it, so those
  launchers see the game running (#143). Settings, Display, Desktop shortcut writes a shortcut that does this
  (`create_shortcut` in `src/platform.cpp`): `<APP_NAME>.lnk` on the Windows desktop, `<APP_ID>.desktop` in the Linux
  application menu and on the desktop. Its icon (`win32/launcher.ico`, `ui/img/icon.png`) is the wheel's dark layers
  inside the lettered ring, with the hands, on the indigo ground.
- **Input.** Mouse, keyboard (arrows, Enter, Escape) and controllers (d-pad or stick, A/Cross select, B/Circle back;
  left and right change a setting).

Fonts in `ui/fonts` (Marcellus, Source Sans 3) are under the SIL Open Font License (the `OFL-*.txt` files next to
them). The pictures in `ui/img` (the clockwork wheel, its hands, the runic stripe) are the project's own, made
from the design page in the project files; `src/ui_render.cpp` says how they are stored.
