# Logo and icon

The Storybook logo: an open storybook with a pine forest growing from its pages, under a full moon, with fireflies, in a
gold-rimmed medallion. The name is set across the medallion, and a ring of small lettering ("Once upon a time · in a
forest deep · a story waits to be read") runs round it. It is original artwork; it uses no art, characters or logos
from the game.

Colours: night forest `#04120e` to `#1f5546`, pine `#2a8a62` to `#5fd39a`, moon and parchment `#fffbea` to `#e9c46a`,
gold rim `#e8c46e` to `#b9853a`, plum cover `#4a1a3e` to `#8a3a74`, ribbon `#c04d8f`, firefly `#ffe9a0`.

| File | Use |
|---|---|
| `storybook-logo.svg` | The wordmark over the medallion, 1120 x 520, for the README, headers and banners |
| `storybook-logo.png` | `storybook-logo.svg` at 1120 x 520 |
| `storybook-logo-flat.svg` | A flat ink version for light, paper-coloured pages (the picture-book launcher mockup): the wordmark in `#46586e` with a small cut-paper book and pines, and no glow |
| `storybook-icon.svg` | The app icon: the medallion alone, on a transparent background |
| `storybook-icon.png` | `storybook-icon.svg` at 1024 px, for the Discord application (app icon and Rich Presence art asset `storybook-icon`) |

`launcher/ui/img/icon.png` (512 px) and `launcher/win32/launcher.ico` (16 to 256 px) are exported from
`storybook-icon.svg`; `launcher/ui/img/logo.png` (1120 x 520) from `storybook-logo.svg`.

The lettering is Cinzel Decorative Bold and the ring is Marcellus SC (both SIL Open Font License 1.1), converted to
outlines, so the SVGs need no font installed.

## Launcher mockup

`../mockup/launcher-mockup.html` is the launcher's look on its 1280 x 800 stage, as a reference for `launcher/ui`:
the launcher is an open storybook on a forest at night. The left page holds the logo and the menu as a table of
contents (the chosen chapter marked with a gold band, a plum ribbon edge and a leaf), the right page an engraved plate
and the chosen chapter's description. Set-up and the build use the same spread: the build lists its steps as chapters
and shows progress as a vine growing round the moon. A dark bar of button hints runs along the bottom.

| Title | Set up | Build |
|---|---|---|
| ![Title](../mockup/launcher-title.png) | ![Set up](../mockup/launcher-setup.png) | ![Build](../mockup/launcher-build.png) |

Versions, counts, times and sizes on the screens are placeholders.
