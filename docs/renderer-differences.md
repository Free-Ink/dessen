# Where the desktop draws differently from a device

`build/dessen`, and the screen tests (the Dessen CLI's dsn, which compiles the same runner in), draw with FreeInk's `DisplayTarget`
(`freeink-sdk/libs/ui/FreeInkUI/include/FreeInkUIDisplayTarget.h`, set up in
`host/Snapshot.h`). A CrossPoint reader draws the same dessen calls with
`GfxRendererTarget` (`FreeInkUIGfxRenderer.h`) over the firmware's
`GfxRenderer` (crosspoint-reader, `lib/GfxRenderer/GfxRenderer.cpp`, here
"GR"). The binding in between (`freeink/DessenFreeInk.cpp`) is the same code on
both. So a golden says what the app asked for and where; it is not a photograph
of the panel. This page lists what differs, so you know what a passing screen
test does not promise. Surveyed 2026-12-05, against crosspoint-reader
`feat/dessen-apps` and freeink-sdk `9d5bba3`.

The CrossPoint simulator (crosspoint-simulator) builds the firmware's own
`GfxRenderer`, so it draws as the device does: check what this page flags
there.

## First: shapes across the edge

The binding hands both targets each shape whole, under a clip of the safe
area (and the app's `dsn_set_clip`), and each renderer cuts it pixel by pixel:
`DisplayTarget` and `GfxRenderer` both clip, so a rounded rect, a stroke, a
line or a triangle across the edge shows the same part of the same shape on
both. A rect is cut 1,024 px outside the safe area first, and a point more
than 8,192 px out draws nothing, on both. Only a target that cannot clip
(neither of these) is handed nothing across the edge.

## Pixels: what a golden shows that a device does not

| | Desktop | Device | Visible |
|---|---|---|---|
| **Dark grey** | 4x4 Bayer, ~75% ink (DisplayTarget `inkForColor`) | 50% checkerboard, `(x+y)` even (GR `drawPixelDither<DarkGray>`) | every dark-grey area |
| **Light-grey 1 px lines** | ink only where x and y are both even (Bayer under 4): a line on an odd row or column has none, and what was under it stays | the same ink, white elsewhere: a line on an odd row or column draws white | a light-grey hairline, on both; use dark grey or 2 px |
| **Grey fill over something** | grey ink added; what is under it stays | `fillRectDither` replaces: the gaps turn white | grey over text, ink or a picture |
| **`DSN_SCRIM`** | light-grey ink over what is there, as `sdk/dessen_abi.h` says | replaced, as above: the screen behind a dialog becomes a plain pattern | very |
| **Grey strokes, lines, triangles, bitmaps** | dithered | black (`GfxRendererTarget` maps every colour but white to black) | grey outlines |
| **Dither phase** | panel origin is the safe area's (0,0) | the safe area starts at the bezel inset (3,9 on an X4 in portrait), so patterns shift a pixel in x | next to a pattern anchored to the app |
| **Thick lines** | square brush, centred, `2*(w/2)+1` wide, square ends | the 1 px line drawn `w` times, each a pixel lower: horizontal lines grow down, vertical ones only get longer | lines wider than 1 |
| **Diagonal lines** | Bresenham | Bresenham with other tie-breaking | ±1 px |
| **Triangles** | every pixel inside or on an edge | scanline fill: the top row is never drawn, edges truncated | 1 px at apex and edges |
| **Rounded stroke** | inner curve is the outer radius applied to the inset rect | concentric ring (inner radius r − width) | corners of thick outlines |
| **Rounded stroke, some corners** | square corners drawn | an edge with no rounded corner and its square corners are not drawn (a device bug) | very, where used |
| **Rounded fill, some corners, r > half a side** | radius clamped to half | clamped to the whole side | rare |
| **Start of an app** | white | the previous screen, until the app draws over it | an app that does not clear |
| **Small font's `J`** | a bare stem with no hook: the small font (freeink-sdk's `gallery_font.h`, Noto Sans 13 px, 1-bit) has no pixels for it, so "Jules" reads "\|ules" | the device font's J, with its hook | every small-font J; nothing clips it |
| **Button hints** (`DESSEN_HINTS`) | four outlined boxes in a 40 px band | the theme's own hints, only in portrait on boards without touch | |
| **`dsn_image_convert`** | stb_image decodes (`host/Image.cpp`, desktop only), then the device's steps redone: grey, a progressive JPEG cut to an eighth and smoothed up, else box scaling, the Atkinson dither, the same 1-bit BMP | JPEGDEC's IDCT and the PNG reader in `Txt::convertCoverImageToBmp`: edges and the dither's grain differ by a few pixels; sizes, black, white and the error codes match (both pick the decoder by the name, copy a `.bmp`, refuse an interlaced PNG and anything over 2,048 x 3,072) | grey and photo areas |
| **`dsn_back_button`** | a tap inside the exact rect is `b` (Back) | `HeaderBackTapTarget`: also taps up to 12 px around it; a long press there is not Back on either | taps just outside the rect |

Identical by construction: black and white rounded fills, light-grey ink
positions, bitmaps (both use `forEachBitmapPixel`), clipping, inverted text,
and everything the binding sanitises.

## Layout: what moves

| | Desktop | Device (X4) |
|---|---|---|
| **Small font** (`DSN_FONT_SMALL`) | Noto Sans 13 px, line 18 | Ubuntu 10, line 24 |
| **Body font** | Noto Sans 24 px, line 34 | Ubuntu 12, line 29 |
| **Title font** | DejaVu Sans 36 px, line 43 | Ubuntu 12, line 29 (the body font) |
| **Reader font** (`DSN_FONT_READER`) | the body font | the user's configured reader font (body font if unbound) |
| **A size in points** (8 to 22) | the nearest of the three: small below 12, body below 18, else title | the built-in font at that size |
| **Bold** | ignored, drawing and measuring | Ubuntu Bold, wider |
| **Italic** (`DSN_TEXT_ITALIC`) | ignored, drawing and measuring | italic style when supported by the bound font |
| **Characters** | ASCII only; others an outlined box, U+2026 three dots | wide script coverage, fallback font from the SD card |
| **Kerning, ligatures, fractional advances** | none | yes |
| **`dsn_measure_text`** | sum of advances | ink box: no trailing space or last side bearing, so centred and right-aligned text shifts a few px |
| **Wrapping** | breaks on `\n`, by word; trims to fit with an ellipsis | one line if it all fits (no `\n`); otherwise the rest of the text cut by binary search |
| **Rotated text** (`CW90`) | drawn horizontally | rotated |
| **Screen** | the size the walk names, no insets | the user's rotation; the safe area is the panel less the bezel (474x788 at 3,9 on an X4 in portrait) |

This is why apps measure everything from `dsn_screen_width/height()` and
`dsn_line_height()`, and why the screen tests run three sizes: a layout
measured that way holds on a device, though its pixels differ. A text box
shorter than the device's line height draws nothing there: the "blank UI" bug
in `docs/writing-apps.md`. The desktop's fonts are not the device's, so test
that with the device's line heights in mind.

## What would close the gap

Most rows are the desktop target being kinder or the device being simpler.
Matching them is FreeInk SDK work: a `DisplayTarget` that dithers and replaces
as `GfxRenderer` does, and a device font set for the desktop (Ubuntu 10/12 and
the bold), and work in crosspoint-reader: an overlaying scrim, grey strokes,
the partial-corner stroke. Each needs a decision about which side is right.
They are tracked together as TASK-91 in the xpui-dev backlog. Each one that
lands changes pictures, so it comes with a new runner version
(`host/Version.h`), which tells every app why its goldens moved.