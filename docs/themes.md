# Themes

The desktop app and the phone app follow this page, so that both look like one product. The desktop code is
`src/app/theme.cpp`; `tests/app_test.cpp` checks every row below.

## Settings

| Key            | Values                                                                 | Default   |
|----------------|------------------------------------------------------------------------|-----------|
| `theme_mode`   | `system`, `light`, `dark`, `black` (AMOLED black)                      | `system`  |
| `theme_accent` | `offbeat`, `blue`, `teal`, `green`, `amber`, `rose`, `cover`, `wallpaper` | `offbeat` |

`system` is light or dark as the desktop or phone is, and changes with it while the app runs. An unknown
value counts as the default. `wallpaper` is Android 12 and later only (the system's dynamic colour); the
desktop and older phones treat it as `offbeat`.

## Accents

Exact colours. Light mode needs darker ones to stay readable on a light background.

| Accent    | Dark and black | Light     |
|-----------|----------------|-----------|
| `offbeat` | `#f2a65a`      | `#9a4c0c` |
| `blue`    | `#8ab4f8`      | `#2f5fb3` |
| `teal`    | `#5fd4c4`      | `#00706a` |
| `green`   | `#86d48f`      | `#276f31` |
| `amber`   | `#f2c84b`      | `#7f5d00` |
| `rose`    | `#f48fa8`      | `#b02a55` |

`offbeat` is the orange of the app icon.

**Cover colours** (`cover`): the accent comes from the cover of the song that is playing (the generated
cover if it has none):

1. Scale the cover to 24 × 24. Leave out pixels with HSV saturation under 0.3 or value under 0.25
   (grey, black, white).
2. If fewer than 5 % of the pixels are left, use `offbeat`.
3. Sort the rest into 12 hue bins, each pixel weighted by saturation × value. Take the heaviest bin's
   weighted average colour.
4. Raise its HSL saturation to at least 0.45, then change only its lightness in steps of 0.02 (lighter on
   a dark background, darker on a light one) until it has 4.5:1 against the background, surface and
   surface-variant tinted with its hue.
5. Move from the old accent to the new one in 300 ms (ease in and out), never at once.

## Roles

Every role except accent, on-accent and error is the accent's HSL hue with this lightness (L) and
saturation (S), the way Material 3 tints its surfaces with the seed colour. With a grey accent the hue
is 0.

| Role             | Used for                               | Dark L / S | Black L / S | Light L / S |
|------------------|----------------------------------------|------------|-------------|-------------|
| background       | pages, lists                           | .08 / .12  | 0 / 0       | .97 / .25   |
| surface          | sidebar, player bar, cards             | .115 / .12 | .06 / .10   | .935 / .20  |
| surface-variant  | hover, fields, secondary buttons       | .16 / .11  | .11 / .10   | .89 / .16   |
| divider          | lines, selected rows, tracks of sliders| .195 / .12 | .15 / .10   | .845 / .14  |
| outline          | borders, scroll bars                   | .26 / .12  | .22 / .10   | .74 / .10   |
| text             | titles, songs                          | .91 / .12  | .91 / .12   | .10 / .08   |
| text-secondary   | artists, hints, times                  | .66 / .05  | .66 / .05   | .35 / .05   |
| faint            | disabled things, lyric lines away from the one sung | .44 / .05 | .44 / .05 | .60 / .04 |

- **accent**: the table above; it marks what is playing, checked buttons, focus rings and the main button.
- **on-accent**: text and icons on the accent. Dark and black: the accent mixed 80 % with black. Light:
  white. If that is under 4.5:1, the other one.
- **error**: `#ffb4ab` dark and black, `#b3261e` light; text on it is the background colour.
- Hover on the accent: the accent mixed 20 % with text.
- Focus is a 1 px accent ring (text-coloured on accent buttons), in every mode.

With `offbeat`:

| Role            | Dark      | Black     | Light     |
|-----------------|-----------|-----------|-----------|
| background      | `#171412` | `#000000` | `#f9f7f5` |
| surface         | `#211d1a` | `#110f0e` | `#f2eeeb` |
| surface-variant | `#2d2924` | `#1f1c19` | `#e7e3de` |
| divider         | `#38322c` | `#2a2622` | `#ddd7d2` |
| outline         | `#4a423a` | `#3e3832` | `#c3bcb6` |
| text            | `#ebe8e5` | `#ebe8e5` | `#1c1917` |
| text-secondary  | `#ada8a4` | `#ada8a4` | `#5e5955` |
| faint           | `#76706b` | `#76706b` | `#9d9995` |
| accent          | `#f2a65a` | `#f2a65a` | `#9a4c0c` |
| on-accent       | `#302112` | `#302112` | `#ffffff` |
| error           | `#ffb4ab` | `#ffb4ab` | `#b3261e` |

## Contrast rule

WCAG 2 contrast, for every mode and every accent, the cover accent included:

- text, text-secondary and accent against background, surface and surface-variant: at least 4.5:1
- on-accent against accent: at least 4.5:1; error against background: at least 4.5:1

Lowest values over the six accents:

| Mode  | text / background | text-secondary / surface-variant | accent / surface-variant | on-accent / accent |
|-------|-------------------|----------------------------------|--------------------------|--------------------|
| Light | 16.3              | 5.3                              | 4.7                      | 6.0                |
| Dark  | 14.9              | 6.1                              | 6.7                      | 7.0                |
| Black | 16.9              | 7.1                              | 7.7                      | 7.0                |
