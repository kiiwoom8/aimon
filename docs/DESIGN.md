# Aimon UI 2: the design system

One look on every surface: the phone (Android views drawn in code), the PC (Win32 + GDI+) and the web pages
(`server/*.html`, `web/*.html`, `studio/studio.html`). This file is the single source. Each platform keeps one token
block that cites it and that every panel reads:

| Platform | Token block |
|---|---|
| Web | the `:root` block of `server/web.html` (the other pages copy it through `tools/build_web.py`) |
| Phone | `PetBubble.Theme` / `ACCENT_*` / `THEMES` and the scales in `Ui.java`; empty states: `EmptyState.java` (art `res/drawable-nodpi/empty_*.webp`, text only until the file exists) |
| PC | `aimon_theme.h` (`secretary.c` `build_theme` fills it; notice, clock, notes, calendar, alarm, parcel and snap panels read it) |

A token changes in all three in one commit, and the change gets a HISTORY row.

## Rules

- Flat, crisp and quiet. Depth comes from surface steps and one soft shadow per level, not decoration. **Never**:
  gradients, glass or blur, glow, emoji as icons, colour-bar cards, a tint or filter over character art (the owner's
  standing rule).
- One accent per screen. It marks the primary action, the selection and the focus ring, nothing else.
- No text overlaps or spills out of its box, in any language (ko, en, ja) or text size (`tsize` up to 1.3; the PC at
  150 % dpi). `tools/overflow_web_test.py` measures the web pages, and the preview exes draw the PC panels.
- Live updates never move what is under the finger or drop keyboard focus. They patch in place (web `stableSwap`),
  and content arriving above keeps the scroll position.
- Loading shows the shape of what comes (a skeleton in `surface-2`), never empty text.
- A touch or key that does nothing because of a state shows why for 1-2 s beside the pet, as one quiet line. The
  touch pass-through needs no words: she turns see-through (below).

## Colour

Roles. The values are in the table after this one (light / dark). The phone and the PC take the same hex values.

| Token (web / Java / C) | Role |
|---|---|
| `--bg` / `bg` / `bg` | Page and window ground behind cards |
| `--surface` / `surface` | Cards, the bubble, sheets |
| `--surface-2` / `surface2` | Inputs, rows on hover/press, skeletons, chips |
| `--surface-3` / `surface3` | A raised element on a surface (segmented thumb, menu on a sheet). In light it is the lightest step (white) and its shadow lifts it; in dark it is one step above `surface-2`. Never a hover or press fill in light: there it equals `surface` |
| (PC `press`) | Hover/press fill of a row or button the PC paints itself: `line` in light (darker than `surface` and `surface-2`), `surface-3` in dark. `design_tokens.py --print c` writes it |
| `--ink` / `ink` | Text and icons that carry the content |
| `--ink-2` / `ink2` | Secondary text, labels |
| `--ink-3` / `ink3` | Hints, placeholders, disabled |
| `--line` / `line` | Hairlines between rows, card edges in dark |
| `--line-strong` / `lineStrong` | Field borders, focusable edges |
| `--acc` / `acc` | Primary action, selection, focus ring |
| `--acc-ink` / `accInk` | Text and icons on `acc` |
| `--acc-soft` / `accSoft` | Tonal button, selected row, chip on |
| `--ok` `--warn` `--bad` `--gold` | Status only (saved, careful, error/delete, achievement) |

Contrast floor, checked for every theme: `ink` on `surface` at least 7:1, `ink-2` 4.5:1, `ink-3` 3:1, and `acc-ink` on
`acc` 4.5:1. `bad`, `ok` and `warn` are used as text, so on `surface` they reach 4.5:1 too. `gold` is for icons and dots only, at 3:1.

Values ("Quiet Teal": cool neutrals and Aimon's own teal, from ChatGPT; `assets/ui/tokens.json` is the machine copy,
and `tools/design_check.py assets/ui/tokens.json` must pass before any platform takes a change):

| Role | Light | Dark |
|---|---|---|
| `bg` | `#F5F7F7` | `#10191B` |
| `surface` | `#FFFFFF` | `#172326` |
| `surface2` | `#EDF2F2` | `#1D2C2F` |
| `surface3` | `#FFFFFF` | `#26383B` |
| `ink` | `#17282B` | `#E8F1F1` |
| `ink2` | `#46595C` | `#B7C9CB` |
| `ink3` | `#64777A` | `#91A5A8` |
| `line` | `#DEE5E5` | `#2B3B3E` |
| `lineStrong` | `#BCCACA` | `#455A5E` |
| `acc` | `#16766F` | `#75C8BE` |
| `accInk` | `#FFFFFF` | `#102527` |
| `accSoft` | `#E0F1EF` | `#203D3B` |
| `ok` | `#367343` | `#8BCB98` |
| `warn` | `#94601B` | `#E8BB78` |
| `bad` | `#B54141` | `#EE9696` |
| `gold` | `#8C691F` | `#D9B86C` |

On an accent preset, `acc-ink` is `#FFFFFF` in light and `#102527` in dark; `acc-soft` is the accent mixed 12 % into
`surface` in light and 14 % in dark (the base row above is that mix of teal).

Accents: six presets in this order, so the stored `accent` index keeps its meaning (index 0 is the base `acc`):

| # | Accent | Light | Dark |
|---|---|---|---|
| 0 | teal | `#16766F` | `#75C8BE` |
| 1 | blue | `#285FAE` | `#8DB8F5` |
| 2 | violet | `#6945A5` | `#B8A2ED` |
| 3 | pink | `#A33F70` | `#EAA2C4` |
| 4 | orange | `#A34E19` | `#F1B17D` |
| 5 | green | `#38733F` | `#9ACB95` |

Bought 말풍선 테마 (`Aware.THEME_IDS` 1-4): night, cherry, mint, mono. Each is a full set of the roles above, with colours
only, and keeps its own accent hue (night blue, cherry pink, mint green, mono grey). Night is a dark set, the other three light:

| Role | night | cherry | mint | mono |
|---|---|---|---|---|
| `bg` | `#0E141B` | `#FAF6F3` | `#EEF7F3` | `#F5F5F5` |
| `surface` | `#151F29` | `#FFFCFA` | `#F9FDFB` | `#FFFFFF` |
| `surface2` | `#1C2935` | `#F3EBE6` | `#E3F1EA` | `#EEEEEE` |
| `surface3` | `#253440` | `#FFFFFF` | `#FFFFFF` | `#FFFFFF` |
| `ink` | `#E7EFF5` | `#322923` | `#182D26` | `#242424` |
| `ink2` | `#B5C6D2` | `#66534A` | `#405B50` | `#505050` |
| `ink3` | `#8FA5B6` | `#806A60` | `#607A6D` | `#6D6D6D` |
| `line` | `#293744` | `#E8DDD7` | `#D4E5DC` | `#E0E0E0` |
| `lineStrong` | `#435666` | `#CBB8AD` | `#ABC8B9` | `#BFBFBF` |
| `acc` | `#9DB4FF` | `#D6457F` | `#0F9D8A` | `#3C3C3C` |
| `accInk` | `#15203B` | `#12060C` | `#102520` | `#FFFFFF` |
| `accSoft` | `#28344E` | `#F9E5ED` | `#D7F2E9` | `#E8E8E8` |
| `ok` | `#8BCB98` | `#367343` | `#367343` | `#367343` |
| `warn` | `#E8BB78` | `#94601B` | `#94601B` | `#94601B` |
| `bad` | `#EE9696` | `#B54141` | `#B54141` | `#B54141` |
| `gold` | `#D9B86C` | `#8C691F` | `#8C691F` | `#8C691F` |

The web page shows a theme as its accent in both page modes, so each has an accent and ink for the other mode too
(`accLight`/`accDark`, `accInkLight`/`accInkDark` in the tokens): night `#4F63D9` / `#FFFFFF`, cherry `#FF9AC1` / `#321323`, mint `#5FE0C7` / `#102C26`, mono `#D9D9D9` / `#242424`.

## Type

Web: `"Pretendard Variable", Pretendard, -apple-system, "Segoe UI Variable", "Malgun Gothic", system-ui, sans-serif`,
with Pretendard hosted by `build_web.py` (no font from another server). Phone: the system sans (`sans-serif`,
`sans-serif-medium`). PC: `Segoe UI Variable` / `Segoe UI`, with `Malgun Gothic` for Korean and `Yu Gothic UI` for Japanese.

| Step | px (web) / sp / pt-at-96dpi | Weight | Line | Use |
|---|---|---|---|---|
| `cap` | 12 | 500 | 1.35 | Badges, timestamps, tab labels |
| `sm` | 13 | 400/500 | 1.45 | Secondary text, row meta |
| `body` | 15 | 400 | 1.5 | Default |
| `title-s` | 17 | 600 | 1.3 | Card and row titles, the bubble's item labels |
| `title` | 18 | 600 | 1.3 | Section and sheet titles |
| `disp-s` | 24 | 650 | 1.2 | Page titles, big clock digits on cards |
| `disp` | 30 | 700 | 1.15 | A hero number |
| `num-s` / `num-m` / `num-l` | 26 / 40 / 46 | 700 | 1.0 | The big digits of the clock panel, the alarm ring and timers only, tabular figures; the PC and the phone use the same step for the same screen |

Titles from 17 up take letter spacing -0.01em (web `-.01em`). Numbers that update use tabular figures.

## Space, radius, elevation, motion

- **Space** (4-point): 4 8 12 16 20 24 32 40 (`--sp-1` .. `--sp-8`). Card padding 16 (phone and web) / 14 (PC panels,
  dense). Row height: 44 touch minimum, 36 PC. The gap between cards is 12.
- **Radius**: `xs` 6 (badges), `sm` 10 (fields, chips, buttons), `md` 12 (rows in a group, small cards, stat tiles), `lg` 16 (cards,
  the bubble, sheets on the PC), `xl` 28 (phone sheets' top corners), `pill` 999 (switches, segmented, tags).
- **Elevation**: `e1` cards (light: a 1 px `line` edge, no shadow; dark: a `line`
  edge, no shadow); `e2` menus, the bubble and notice cards (light: `0 4px 16px -4px rgba(16,18,22,.14), 0 1px 3px
  rgba(16,18,22,.06)`; dark: `0 8px 24px -6px rgba(0,0,0,.55)` + `line-strong` edge); `e3` sheets and dialogs (light: `0 16px
  48px -12px rgba(16,18,22,.22)`; dark: `0 20px 56px -12px rgba(0,0,0,.7)` + `line-strong` edge; in dark `line` on
  `surface-3` is 1.05:1, so a raised menu would lose its edge). The PC draws its own
  shadow pad in `secretary.c`, at the same blur and alpha.
- **Motion**: `fast` 120 ms (press, hover, small fades), `base` 200 ms (open a menu or the bubble), `slow` 320 ms (a
  sheet). Ease out is `cubic-bezier(.2,.8,.2,1)` and ease in is `cubic-bezier(.4,0,1,1)`. Nothing moves when reduced
  motion is on (web `prefers-reduced-motion`, phone animator scale 0 = `PetBubble.still`, PC
  `SPI_GETCLIENTAREAANIMATION` off).

## Components

| Component | Shape |
|---|---|
| Button | Height 36 (PC, web desktop) / 44 (touch), radius `sm`, `title-s`-weight 600 at `sm`/`body` size, label centred. Kinds: primary (`acc` / `acc-ink`), tonal (`acc-soft` / `acc`), ghost (no fill, `ink-2`, `surface-2` on press), danger (tonal in `bad`; the destructive choice of a confirm card is filled `bad` with its text in `surface` (white in light, near-black in dark), and its Cancel is ghost). Only the one main action of a view is filled; the rest are ghost or tonal. Icon buttons are square at the same height. |
| Chip / filter | Ghost: outline icon, label and chevron, no border and no fill at rest (the owner's filter style). On: `acc-soft`. Radius `sm` (a chip is pressed; a badge, which is not, is `xs`). One line, the rest in a menu. |
| Switch | 36x22 pill, thumb 18, off `line-strong` track, on `acc`, 120 ms. |
| Segmented | `surface-2` pill track, `surface-3` thumb with a light shadow, the selected label `acc` 600, the rest `ink-2` 500, all segments one width. Never a filled `acc` thumb. |
| Row | Icon 20 in `ink-2`, title `body`, meta `sm` `ink-2`, trailing value or chevron. Grouped rows sit in one `md` card with `line` dividers inset by the icon column. |
| Card | `surface`, radius `lg`, `e1`, padding 16. Header: `title-s`, trailing ghost action. |
| Colour card (a note's own colour) | A tint, not the full colour: the colour mixed 12 % into `surface` in light, 18 % in dark; text stays `ink`. The full colour shows only in its picker dot. |
| Sheet / dialog | `surface`, `e3`. Phone sheets: top corners `xl`, a grab bar 36x4 `line-strong` only where a swipe down closes the sheet (no bar that does nothing). Lists first, no field focused unless typing is the sheet's only purpose. A tap outside closes it (exceptions: the 메모 panel). |
| Toast | Inverse (`ink` ground, `surface` text), radius `sm`, `e2`, one line, bottom centre, 2.5 s. |
| Field | `surface-2` fill, no border at rest, `line-strong` 1 px on hover, 2 px `acc` ring on focus (inset in lists). |
| Tab bar | Equal-width tabs, icon 24 + `cap` label, selected `acc` with filled icon. |
| Badge | `cap`, radius `xs`, `acc-soft` / `acc`, or status colours at 12 % fill. |
| Empty state | Art 160 px tall (from `assets/ui/`), `title-s`, one `sm` line, one tonal button. A section with nothing to show for a reason the user cannot change is hidden, not drawn empty. The art is dropped (text stays) when the whole block does not fit its area with 24 px above and below; a one-line "nothing" row inside a list stays text. The art: `empty-notes` (no notes, memo pad, archive), `empty-alarms` (alarms, timers), `empty-calendar` (a day or agenda with nothing), `empty-community` (web community and ideas), `empty-offline` (PC notes could not load), `welcome-hero` (web welcome, up to 240 px). |
| Pass-through (phone) | She eases to 45 % overall opacity in 120 ms while taps go through her, and back to 100 % in 240 ms when the 1.5 s hold ends. No number, card or bubble. |

## Icons and art

- Icons: Material Symbols Rounded, `FILL 0`, weight 450, optical size 24 (`FILL 1` for a selected tab).
  The web page hosts the font. The PC and phone draw the same glyphs from `aimon_google_icons.h` and `GoogleIcon.java`.
- Art (empty states, the welcome hero) comes only from ChatGPT web or Gemini, never drawn or retouched by an agent.
  It lives in `assets/ui/` (PNG, transparent) and is copied by the builds: the web by `build_web.py` (WebP), the phone into
  `res/drawable-nodpi/`, and the PC as a resource. Its style follows the pets' art.

## Checks

- Web: `python tools/build_web.py`, then `overflow_web_test.py`, `modules_web_test.py` and `notes_web_test.py` with
  `--pics` in light and dark.
- PC: `bubble_preview.exe`, `notice_preview.exe`, `notes_preview.exe` and `clock_preview.exe` (light, dark, High
  Contrast, 100 % and 150 %).
- Phone: `tools/android_javac.sh` and the JVM tests. CI runs the emulator tests.
- Colours: `python tools/design_check.py <tokens.json>` checks every contrast floor above for the base light and dark
  sets, the six accents and the four themes, and exits 1 on a miss.
- Colour values to code: `python tools/design_tokens.py [assets/ui/tokens.json]` runs `design_check.py` first, stops on a miss, then rewrites the
  colour block of `server/web.html` (`aimon-colors:light|dark` markers: roles, six accents, themes, `--accent-soft-a`) and `studio.html`'s
  `--acc-ink`; `--check` writes nothing and exits 1 when they differ. `--print java` and `--print c` print the rows for `PetBubble.java` and
  `aimon_theme.h` (their owners paste them). Without `themes` in the tokens, web.html keeps today's theme lines.
  `build_web.py` copies the same roles from web.html into login, welcome, status and privacy (`/*@aimon-roles*/`, `/*@aimon-roles-dark*/`), the `theme-color` metas and the
  manifest `background_color`; the Google sign-in button alone keeps Google's own colours.
- Looks are judged by ChatGPT on the screenshots above. The agents measure contrast, overflow and alignment.
