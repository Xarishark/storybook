# Logo and icons

Storybook's look follows the game's own picture-book UI: every screen is a page of a pale picture book, with plenty of
blank paper, forest green as the main colour, flat 2D shapes with no glow, and hand-cut leaves around the edges. The
art is original; it uses no art, characters or logos from the game.

Colours: paper `#eeebe3`, ink `#46586e`, brush slate blue `#4f6a8a`, forest `#5f8f7f`, teal `#7fa9a6`, sage
`#9cc0b4`, pale moon `#dde7e8`.

| File | Use |
|---|---|
| `storybook-icon.svg` / `.png` | **The app icon** (option B, the ink tile): a paper cut-out of pines, a moon and an open book on the slate-blue brush colour. The PNG is 1024 px, for the Discord application (app icon and Rich Presence art asset `storybook-icon`), store pages and other application media |
| `storybook-icon-medallion.svg` / `.png` | Option A, the paper medallion: the same scene in colour on a paper disc inside a ring of leaves. An alternative for larger art (banners, cards, the about screen) |
| `storybook-icon-monogram.svg` | Option C, the wreath monogram: a Cinzel S in a leaf wreath. Not in use |
| `storybook-logo.svg` / `.png` | The logo: the wordmark in ink under a cut-paper book with pines and a moon, for light backgrounds. The PNG is 1800 x 840 |
| `storybook-logo-dark.svg` | The same with light ink, for dark backgrounds (the README uses it in dark mode) |
| `storybook-logo-classic.svg` / `.png`, `storybook-icon-classic.svg` / `.png` | The first round: the glowing medallion and wordmark on a night forest. Kept for reference |

`launcher/ui/img/icon.png` (512 px) and `launcher/win32/launcher.ico` (16 to 256 px) are exported from
`storybook-icon.svg`; `launcher/ui/img/logo.png` (900 x 420) from `storybook-logo.svg`.

The lettering is Cinzel Decorative Bold (SIL Open Font License 1.1), converted to outlines, so the SVGs need no font
installed.

## Mockups

In `../mockup/`. Versions, counts, times and sizes on the screens are placeholders.

- `launcher-picturebook.html`, the launcher's look: title, set-up and build screens on the 1280 x 800 stage. The
  menu is on the left page, with a slate-blue brush stroke behind the chosen row. The right page holds the details over
  a faint pine and moon silhouette. On the build screen, a stand of pines is inked in and filled as the build goes.
- `logo-icons-picturebook.html`, the logo and the three icon options, from 256 down to 16 px on light and dark.
- `launcher-mockup.html` (the dark book spread) and `launcher-alternatives.html` (moonlit clearing, papercraft,
  grimoire cards): earlier directions, kept for reference.

| Title | Set up | Build |
|---|---|---|
| ![Title](../mockup/picturebook-title.png) | ![Set up](../mockup/picturebook-setup.png) | ![Build](../mockup/picturebook-build.png) |

![Logo and icons](../mockup/logo-icons-picturebook.png)
