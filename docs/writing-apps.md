# Writing a dessen app

A dessen app is a small program that runs **inside** CrossPoint firmware, in a
sandbox, without being flashed to the chip. You compile it to a tiny `.bin`,
drop it on the SD card, and launch it from the Plugins menu. It draws through
the firmware's own renderer and fonts, so it looks like part of the device.

This guide gets you from nothing to an app running on a real reader.

## What an app is (and isn't)

- It is a **RISC-V (RV32IM) binary** that the firmware runs with a ~1.3 KB
  interpreter. The interpreter bounds-checks every memory access, so a buggy or
  hostile app cannot touch firmware memory, the SD card, or anything else it
  was not handed.
- It talks to the device **only through system calls** (`dsn_*`). It has no
  direct hardware access: no GPIO, no Wi-Fi radio, no flash. Capabilities exist
  only where the firmware chose to expose one.
- It is **not** a firmware image, a plugin.js browser script, or a Lua script.
  It is compiled C (or Rust/Zig — anything that targets bare RV32IM, or
  RV32IMC on a VM built for it), linked against the dessen SDK in [`sdk/`](../sdk).

If you have not already, skim the four example apps in [`apps/`](../apps):
`hello.c` (minimum), `dice.c` (drawing + random), `lightsout.c` (grid + touch),
`sudoku.c` (heavier logic). They are the best reference for real usage.

## Prerequisites

- A RISC-V GCC. If you have PlatformIO with an ESP32-C3 or S3 platform
  installed, you already have one at
  `~/.platformio/tools/toolchain-riscv32-esp/bin/`. The Makefile points there.
- A C++17 host compiler (`cc`/`c++`) for the desktop runner and tests.
- A checkout of [`freeink-sdk`](https://github.com/Free-Ink/freeink-sdk) next to
  this repo (the binding reads its UI headers). Override with
  `make FREEINK_SDK=/path/to/freeink-sdk`.

Build everything and run the tests:

```sh
make test     # builds the VM, the apps, and runs the suite
make sd       # stages launchable plugin folders under build/sd/plugins/
```

## Your first app

Create `apps/clock.c`:

```c
#include "dessen.h"

int main(void) {
  int w = dsn_screen_width(), h = dsn_screen_height();
  dsn_clear();
  int lh = dsn_line_height(DSN_FONT_TITLE);
  dsn_text_box(0, (h - lh) / 2, w, lh, "Hello", 5, DSN_FONT_TITLE, DSN_ALIGN_CENTER, 1, 0);
  dsn_refresh();              // show it on the panel
  return dsn_wait_event();    // sleep until a button/tap, then exit
}
```

Add it to the `APPS` (and optionally `SD_APPS`) list in the
[`Makefile`](../Makefile), then:

```sh
make build/clock.bin          # compile
build/dessen build/clock.bin  # run it on the desktop
```

The desktop runner prints each drawing call and reads a key from stdin as an
event: `c` confirm, `b` back, `p` prev, `n` next. The desktop runner enables file
access when you set `DESSEN_FS_ROOT` to the directory the app may use. Set
`DESSEN_NET_ROOT` to enable local HTTP fixtures. A request for
`https://example.test/hello` reads `example.test/hello` inside that root. The
characters a Windows file name cannot hold (`\ : * ? " < > |` and control
characters) are written as `%XX` in the file's name, so fixtures can be
committed and checked out anywhere: `https://example.test/list?page=2` reads
`example.test/list%3Fpage=2`, and `example.test:8080/x` reads
`example.test%3A8080/x`. Nothing else is decoded or encoded. An optional
`hello.status` file supplies the HTTP status. Fetching to a file
requires both roots. Choose directories that contain only data intended for the app.

## The shape of every app

Apps are **event-driven**, not frame-driven. The pattern is: draw, refresh,
block on `dsn_wait_event()`, react, repeat. On e-ink you redraw only when
something changed, because every refresh is a visible flash. Blocking on
`wait_event` also lets the device sleep between presses.

```c
#include "dessen.h"

int main(void) {
  draw();
  for (;;) {
    int e = dsn_wait_event();
    switch (DSN_EV_TYPE(e)) {
      case DSN_EV_BACK: return 0;                 // leave the app
      case DSN_EV_CONFIRM: /* ... */ break;
      case DSN_EV_PREV: case DSN_EV_NEXT: /* move a cursor */ break;
      case DSN_EV_TAP: {
        int x = DSN_EV_X(e), y = DSN_EV_Y(e);     // where, in app coordinates
        /* ... */
        break;
      }
      default: continue;                          // nothing to redo
    }
    draw();                                        // only after a real change
  }
}
```

### Events are semantic, not physical

You get semantic events, never raw buttons. The firmware maps each board's keys
and gestures to these, so the **same binary** works on a touch-and-button reader
and a buttons-only one:

- `CONFIRM` / `BACK` — the confirm/back keys (activate / go back).
- `PREV` / `NEXT` — the up/down keys (and focus-prev/next). Use them to **move a
  selection**, not to page. Left and Right arrive as `PREV` and `NEXT` too, with
  `DSN_EV_SIDEWAYS` set in the event, so an app that only reads `DSN_EV_TYPE(e)`
  treats both pairs alike, and one that wants a second axis can tell them apart.
  (The firmware has to mark them; until it does, the flag never appears.)
  A `CONFIRM` held past the firmware's long press carries `DSN_EV_HELD`: the
  keys' press-and-hold, as `LONG_PRESS` is a finger's. An app that only reads
  `DSN_EV_TYPE(e)` sees a plain `CONFIRM`; one that offers a second action
  on the same control (options, a menu) reads the flag. A firmware without a
  long press for its keys never sets it.
- `TAP` / `LONG_PRESS` — a touch and a press-and-hold; both carry `x, y`
  (`DSN_EV_X/Y(e)`).
- `SWIPE_UP` / `SWIPE_DOWN` / `SWIPE_LEFT` / `SWIPE_RIGHT` — the four touch
  swipes (no coordinates). Use vertical swipes to **page/scroll**.

A board with up/down keys *and* touch (most of them) delivers both, so these stay
distinct: keys move the selection, a swipe pages, a tap opens. Always offer a
button path *and* a touch path (as the examples do) so your app is usable
everywhere. Holding **Back** for one second always force-quits, so the user is
never trapped.

### Coordinates respect the bezel automatically

`(0,0)` is the top-left of the device's **safe area**, and `dsn_screen_width/height()`
return the safe area's size — the bezel and rounded-corner insets are already
excluded. Draw to those bounds and nothing lands under a bezel. `dsn_clear()`
still wipes the whole panel. Taps on the bezel are not delivered. Call
`dsn_device()` if you want the raw panel size, the insets, the minimum
comfortable tap size, or whether the board has touch.

Button hints are the host's to draw, in its own look and over its own keys:
call `dsn_button_hints("Back\nSelect\nUp\nDown", len)` with one label per
action (back, confirm, previous, next; an empty line for none), after drawing
the screen and before `dsn_refresh()`. `dsn_device()` reports `hint_height`,
the band along the bottom it draws in: keep that clear. It is 0 where the
device shows no hints (a touch board, no keys, or turned), and then the call
does nothing, so an app can make it everywhere.

## The API

Fonts, colors, and text are the firmware's own, so your app matches the device.
All calls are declared in [`sdk/dessen_calls.h`](../sdk/dessen_calls.h)
(generated) with constants in [`sdk/dessen_abi.h`](../sdk/dessen_abi.h). Current
surface:

| Call | Does |
|---|---|
| `dsn_screen_width() / _height()` | Safe-area size |
| `dsn_device(&info, sizeof info)` | Panel size, insets, touch/button flags, orientation, PSRAM (`has_psram`), button-hint band |
| `dsn_wait_event() -> e` | Block for the next event; decode with `DSN_EV_TYPE/X/Y(e)` |
| `dsn_exit(code)` | Quit (also happens if `main` returns) |
| `dsn_panic(text,len)` | Quit with `DSN_EXIT_PANIC` (112), leaving the text in `crash_report.txt` in the app's folder; on the desktop the runner also prints `app panicked: <text>` and `dsn test` shows it with the walk (the [app-side layer](#the-app-side-layer), over the desktop call 6; a Rust panic does the same) |
| `dsn_random() -> u32` | Hardware random number |
| `dsn_clear()` | White the whole panel |
| `dsn_refresh()` | Push the frame to the display |
| `dsn_fill(x,y,w,h,color)` | Filled rect; `dsn_fill_round(...,radius,corners)` for rounded |
| `dsn_stroke(x,y,w,h,color,width,radius,corners)` | Outlined rect |
| `dsn_line(x0,y0,x1,y1,width,color)` | Line, width 1–8 |
| `dsn_triangle(ax,ay,bx,by,cx,cy,color)` | Filled triangle. A shape or line across the screen's edge is cut there (see below) |
| `dsn_text(x,y,s)` | One line, small font, to the right edge (convenience) |
| `dsn_text_box(x,y,w,h,s,len,font,align,max_lines,flags)` -> 0/-1 | Wrapped, aligned, bold/inverted text |
| `dsn_measure_text(s,len,font,flags) -> u32` | `width<<16 \| height` before drawing |
| `dsn_line_height(font) -> px` | Line height of a font |
| `dsn_bitmap(x,y,w,h,data,len,bw,bh,format,mode,color,rotation)` -> 0/-1 | 1-bit image |
| `dsn_set_clip(x,y,w,h)` -> 0/error | Limit every later draw to a rectangle, until the next call; a negative width lifts it. Kept between events, never applied to the firmware's own drawing |
| `dsn_describe(x, y, w, h, report, len)` -> 0/error | Desktop only: says what the app drew in a rectangle, for tests: `"kind\nlabel\nkey=value..."`. The desktop records it and refuses a malformed report with -1; a device has no such call (-1). See [Describing what you drew](#describing-what-you-drew) |
| `dsn_back_button(x,y,w,h)` -> 0/error | Where your back arrow is: a tap there is Back (`DSN_EV_BACK`), also while a `dsn_fetch_to_sd` keeps the app parked, so it stops the download. Cut to the safe area like a draw; a width of 0, or a rect wholly off the screen, clears it, and so does the app's end. Call it again after each redraw that moves the arrow. `DSN_ERR_UNAVAILABLE` on a host without it. See [Pictures and the back arrow](#pictures-and-the-back-arrow) |
| `dsn_button_hints(labels, len)` -> 0/error | The host draws its own button hints: back, confirm, previous, next, one per line (empty: none). Nothing where `hint_height` is 0; -1 for over four lines, a control byte, or a label over `DSN_HINT_LABEL_MAX` bytes |
| `dsn_recent_shelf(first,count,list,len)` -> bytes or error | Recently opened books first, then recently added books. Use a zero-based `first` and a `count` up to `DSN_SHELF_PAGE_MAX`. Each row is `path<TAB>title<TAB>author<TAB>-1<LF>` or a blank line for an unreadable entry. Zero means end of shelf. |

Advance `first` by the number of lines you received, including blank lines.
Allow `DSN_SHELF_RECORD_MAX` bytes per requested row to fit a full page. Use
`dsn_book_progress()` for the reading progress of visible books. Rebuild the
firmware and app binaries together when migrating to the recent shelf call.

Colors: `DSN_WHITE / DSN_BLACK / DSN_LIGHT_GRAY / DSN_DARK_GRAY`, and for
`dsn_fill` only `DSN_SCRIM`: light-gray ink over what is already there, for
dimming behind a dialog. Whether the background shows through depends on the
firmware's renderer; on one that cannot, it looks like `DSN_LIGHT_GRAY`.
Fonts: `DSN_FONT_SMALL / _BODY / _TITLE`. Text flags: `DSN_TEXT_BOLD / _INVERTED`.

Every draw runs under a clip of the safe area (and your `dsn_set_clip`), so the
renderer cuts a shape where it crosses the edge, from the whole shape. A rect
reaching more than 1,024 px past the safe area is cut there first; a line or
triangle with a point more than 8,192 px out draws nothing, and a bitmap
reaching more than 1,024 px out is refused (-1). On a firmware whose renderer
cannot clip, a shape across the edge is left out and a bitmap across it is
refused: keep what matters inside the screen.

Calls that can fail on bad input (`text_box`, `bitmap`) return `-1`; check it
during development. The host silently refuses anything out of range — it never
trusts an app value — so a bug draws nothing rather than corrupting the device.

### Full reference

The table above is the drawing core. The rest are **capabilities** — each
feature-detectable (it returns `DSN_ERR_UNAVAILABLE` when the host doesn't grant
it, so you can fall back). The complete list lives in
[`abi/freeink.api`](../abi/freeink.api) (the source of truth), with per-call host
behaviour in [`docs/proposed-capabilities.md`](proposed-capabilities.md). By group:

- **Core:** `dsn_time` (Unix seconds), `dsn_clock` (local time struct),
  `dsn_device_id` (stable printable id), `dsn_random_bytes`,
  `dsn_locale` (BCP47 UI language code, e.g. `"en"` — for localizing your own strings).
- **Text input:** `dsn_text_input(prompt, out, len)` — the firmware runs its own
  on-screen keyboard and hands back the text.
- **Storage** (the SD card; path rules enforced): `dsn_fs_read`,
  `dsn_fs_read_at(path, offset, out, len)` (ranged read — for files bigger than
  app memory), `dsn_fs_write`, `dsn_fs_list`, `dsn_fs_delete`,
  `dsn_fs_app_dir` (your own plugin folder), `dsn_keystore`,
  `dsn_image_convert` (a JPEG or PNG made a 1-bit BMP; see
  [Pictures and the back arrow](#pictures-and-the-back-arrow)).
- **Network:** `dsn_net_request` (one HTTPS request), `dsn_fetch_to_sd` (a
  GET, with headers, streamed straight to a file); see [Downloads](#downloads).
- **Crypto:** `dsn_hash`, `dsn_aes_cbc`, `dsn_rsa_keygen`, `dsn_rsa_encrypt`,
  `dsn_rsa_decrypt`, `dsn_rsa_sign`, `dsn_pkcs12_parse`.
- **Board:** `dsn_battery` (percent, with the power state `DSN_PWR_*` in the 2nd
  byte), `dsn_backlight` / `dsn_backlight_get`, `dsn_haptic`, `dsn_accel`.
- **Launcher / home:** `dsn_open_book`, `dsn_open_app`, `dsn_open_settings`,
  `dsn_open_browser`, `dsn_open_home(DSN_HOME_*)`, `dsn_recents`,
  `dsn_recent_shelf`, `dsn_book_progress`, `dsn_book_cover`, `dsn_wifi_connect`.

Text input, network, and key generation are **async**, but they look synchronous
to your app: the firmware parks the VM while the work runs and resumes you with
the result — just read the return value.

### Downloads

**The firmware never draws over your app while a transfer runs.** Neither
`dsn_net_request`, `dsn_fetch_to_sd` nor `dsn_wifi_connect` puts up a screen
of its own: what the person sees is what your app drew, so put up your own
popup ("Loading", "Connecting") and `dsn_refresh` before you call.

Both calls take the same request text: `"GET <url>"`, then a
`"Name: value"` line for each header, lines ended by `\n` or `\r\n`
(`dsn_net_request` also takes `POST` and `PUT`, with a body). The binding
checks it once, for both: a known method, a printable URL with no space,
header names that are tokens, printable values, at most 1,024 bytes; `Host`,
`Connection`, `Content-Length` and `Transfer-Encoding` are refused, since the
firmware's HTTP client sets those itself. Anything else is
`DSN_ERR_INVALID`, and nothing is sent.

```c
static const char req[] = "GET https://example.org/book.epub\nAuthorization: Basic dTpw\n";
int rc = dsn_fetch_to_sd(req, sizeof req - 1, "/book.epub", 10);
```

`dsn_fetch_to_sd(request, dest)` saves the answer's body whole or not at
all, and keeps your app parked until it ends. Back (the key, the swipe or
a tap on your `dsn_back_button`) and Home stop it at once, even while the
server is silent (on CrossPoint, a plain `http://` connect is the one wait
they cannot cut short): it returns `DSN_ERR_CANCELLED` and keeps no file
(an older file at `dest` stays as it was). A Back that stops it is still
yours: once you have the error and wait for input again, that Back comes
as `DSN_EV_BACK`, so it does what Back does on the screen you are on, as if
nothing had been loading (Home leaves the app, as it always does). What you
refresh before that wait is held off the panel: the screen the Back leads to
is the next one shown, with one refresh (if the Back draws nothing, the held
frame is shown then). Do not leave the screen on `DSN_ERR_CANCELLED`
yourself, or Back leaves twice.
It returns the bytes saved, or `DSN_ERR_DENIED` when the server answered
401 or 403 (a login it wants), `DSN_ERR_TOO_BIG`, `DSN_ERR_IO` (no answer,
another status, or an answer with no body) or `DSN_ERR_INVALID`.

On the desktop, a request's fixture (`<host><path>`, see `dsn`'s `net=`) can
have `.status` beside it (its status, else 200), `.require` (`Name: value`
lines the request must carry, else it answers 401) and `.stall` (the
download never ends, until it is cancelled). A stalled download stops the
runner on your app's own last frame when the input runs out, and a `b`
stops it, as Back does on a device.

### Pictures and the back arrow

`dsn_image_convert(src, src_len, dest, dest_len, height)` makes the JPEG or
PNG at `src` a 1-bit BMP at `dest`, through the converter the host already
has for its own book covers, so a picture costs the firmware no decoder of
its own. The BMP is `height` rows
tall (2 to 2,048) and covers a box 0.6 of that wide: the picture is scaled
by the larger of the two ratios, so it is never narrower than the box nor
shorter than `height`. A `.bmp` is copied as it is. The host picks the
decoder by the name (`.jpg`, `.jpeg`, `.png`); the paths follow the storage
rules, and `src` and `dest` must differ (in any case: on FAT, `/a.jpg` and
`/A.JPG` are one file). It returns 0, `DSN_ERR_IO` (no
`src`), `DSN_ERR_FORMAT` (-7: not a picture it reads, such as an
interlaced PNG or one over 2,048 x 3,072, or a BMP it could not write) or
`DSN_ERR_INVALID`; on an error nothing is kept at `dest`, not even a file
that was there before, so convert into a new name when the old one matters. It blocks while it
works (a large JPEG takes seconds), with no screen of its own, so draw a
"Loading" first; on an ESP32-C3 without PSRAM a JPEG needs about 52 KB of
free heap, and the host lets go of what it can first.

`dsn_image_draw(bmp_path, x, y)` (C, `sdk/dessen.h`) and
`dessen::image::draw(path, x, y)` (Rust) draw such a BMP at its own size
with its top-left corner at (`x`, `y`): its rectangle white, then its ink.
They read it a strip of rows at a time with `dsn_fs_read_at` into a 512-byte
buffer on the stack and draw each strip with `dsn_bitmap`, so the picture
never sits in app memory; strips above or below the screen are not read.
They take any uncompressed 1-bit BMP up to 4,096 pixels wide, rows
top-down or bottom-up, either palette order: 0, or `DSN_ERR_IO`,
`DSN_ERR_FORMAT`, `DSN_ERR_TOO_BIG` (in Rust, `Error::Io`, `Format`,
`TooBig`). They are app code, about 0.9 KB in C and 1.2 KB in Rust
(rv32im), and 560 / 600 B of stack.

```c
char bmp[64];
int n = dsn_cache_path("cover.bmp", bmp, sizeof bmp);
if (n > 0 && dsn_image_convert("/books/cover.jpg", 16, bmp, n, 200) == 0)
  dsn_image_draw(bmp, 20, 40);
```

`dsn_back_button(x, y, w, h)` is for an app that draws its own bar: give it
the back arrow's tap rectangle (at least the bar's height) and a tap there
reaches you as Back, the same event the Back key sends, even while a
download keeps your app parked. A tap counts exactly inside the rectangle,
on a reader as on the desktop runner (a host whose own back target reaches
past its edges takes that margin off). Set it once the
screen is drawn, clear it (a width of 0) on a screen without the arrow; the
host clears it when the app ends.

### The app-side layer

The SDK adds a little code of its own over the calls, for what most apps
would otherwise write themselves: requests with headers, the app's own
files and a bounded cache, and what the board must have. It is app code
(C `static inline` in `sdk/dessen.h`, Rust modules in the `dessen` crate),
so the firmware carries none of it and an app pays only for what it uses. Grow it here, never as new
calls in `abi/freeink.api`.

**Requests.** In C the request text is built in a buffer the app owns, and
its length is passed along: each function returns the new length or a
`DSN_ERR_*`, which the next one passes on without calling the host
(`DSN_ERR_TOO_BIG`: it did not fit; `DSN_ERR_INVALID`: a CR or LF in a part,
so no header can be slipped into a value).

```c
char req[512];
int n = dsn_request_get(req, sizeof req, "https://example.org/book.epub");
n = dsn_request_header(req, sizeof req, n, "Authorization", auth);
int saved = dsn_request_save(req, n, "/books/book.epub");  // dsn_fetch_to_sd

int status;
n = dsn_request_post(req, sizeof req, "https://example.org/api");
n = dsn_request_send(req, sizeof req, n, body, body_len, &status);  // dsn_net_request
// n: the body's length, moved to the front of req; status: any HTTP status
```

In Rust a `Request` holds its parts by reference (up to four headers) and
writes the text only when it is sent. `send` puts the text at the front of
the buffer it is given and the answer after it; `save_to` writes it on its
own stack, 256 bytes for a usual request and 1,024 only for a longer one.

```rust
use dessen::http::Request;

let mut buf = [0u8; 1024];
let answer = Request::get(url).header("Accept", "application/json").send(&mut buf)?;
if answer.status == 200 { parse(answer.body) }
let saved = Request::get(url).header("Authorization", auth).save_to("/books/a.epub")?;
```

Both return `dessen::Error` (`Invalid`, `Io`, `TooBig`, `Unavailable`,
`Denied`, `Cancelled`, `Other(code)`). Any HTTP status is an answer to
`send`; `save_to`, as `dsn_fetch_to_sd`, gives `Denied` for a 401 or 403 and
`Cancelled` when Back or Home stopped it.

**The app's own files.** No call makes folders, so settings and cache sit
flat in the app's folder (`dsn_fs_app_dir`): `dsn_config_path("settings",
out, cap)` is `<folder>/settings` and `dsn_cache_path("cover.png", out, cap)`
is `<folder>/cache-cover.png`, NUL-terminated, the length returned. A name
that is empty or has a `/` is `DSN_ERR_INVALID`. In Rust,
`files::config("settings")?` and `files::cache(...)` return a `files::Path`,
which derefs to its bytes: `dsn_fs_write(&path, data)`,
`request.save_to(&path)`. A call's error code becomes a `dessen::Error`
with `Error::from(code)`.

**A bounded cache.** For files fetched again and again (pictures, pages),
which must not fill the card: at most `slots` files (1 to 64; a count
outside is taken as the nearer end), the least recently used one reused
when it is full. The files are named by slot,
`<folder>/cache-<name>-<n>` with `n` from 0 to `slots - 1`, so the folder
never holds more of them and nothing is ever listed; beside them,
`<folder>/cache-<name>.index` is a format byte (1), then 5 bytes a key (its
32-bit FNV-1a hash, little-endian, and its slot), least recently used
first. `get` gives the key's file and makes it the most recently used;
`put` gives a file for a new key, deleted, ready to write (the key's own
slot, else an unused one, else the least recently used key's); `remove`
drops a key and its file, for a write that failed. A missing, short or
damaged index is an empty cache, not an error; a key whose file is gone
(deleted by hand, or never written) is a miss, and its entry goes. Asked
with fewer slots than before, a cache drops the keys in the slots past
them and deletes their files. Two keys with the same 32-bit hash share an
entry, so the second finds the first's file: keep keys to what names a
file (an address), and the files to what can be fetched again. A cache
`name` follows `dsn_cache_path`'s rules, and owns `cache-<name>-<n>` and
`cache-<name>.index`: give `dsn_cache_path` no name of those forms. Each
call reads the index (at most 321 bytes) onto its stack, and writes it back
when it changed; no heap.

```c
char bmp[64];  // the path, as dsn_cache_path's; dsn_cache_remove uses it too
int n = dsn_cache_get("pictures", 32, url, bmp, sizeof bmp);  // 0: a miss
if (n == 0 && (n = dsn_cache_put("pictures", 32, url, bmp, sizeof bmp)) > 0 &&
    dsn_image_convert(src, src_len, bmp, n, 200) < 0) {
  dsn_cache_remove("pictures", 32, url, bmp, sizeof bmp);
  n = 0;
}
if (n > 0) dsn_image_draw(bmp, 20, 40);
```

```rust
let pictures = files::Cache::new("pictures", 32);
if let Some(path) = pictures.get(url) {
    image::draw(&path, 20, 40)?;
} else {
    let path = pictures.put(url)?;
    if dsn_image_convert(src, &path, 200) < 0 {
        pictures.remove(url);
    }
}
```

**What the board must have.** `dsn_require(DSN_NEED_TOUCH)` (or
`DSN_NEED_BUTTONS`, `DSN_NEED_PSRAM`, or-ed), and in Rust
`app::require(Need::Touch)` once per need, return when the board has it.
Else they say what is missing on the screen, wait for a key or a tap, and
end the app with `DSN_EXIT_NEEDS` (103), as the desktop runner's manifest
check does. The
manifest's `requires` is still what lets a launcher leave the app out; this
is for a host that started it anyway.

**Panics.** `dsn_panic(text, len)` writes the text to `crash_report.txt` in
the app's folder, hands it to the desktop and exits with 112; a Rust panic does
the same from the crate's runtime.

What each costs, in rv32im code at the sample apps' flags (C) or
`opt-level = "z"` (Rust), past what every app links anyway:

| Item | C code | Rust code | C stack | Rust stack |
|---|---:|---:|---:|---:|
| a GET with a header, `send` | 453 B | 1,021 B | 16 B + the buffer | 176 B + the buffer |
| a GET with a header, `save` / `save_to` | 431 B | 1,204 B | 16 B + the buffer | 452 B; 1.2 KB past 256 B of text |
| one config path / config and cache | 110 / 287 B | 531 / 745 B | the buffer (256 B here) | about 480 B |
| `require` | 259 B | 238 B | 32 B | 28 B |
| `dsn_panic` | 206 B | in the runtime | 256 B | in the runtime |
| `dsn_image_draw` / `image::draw` | 911 B | 1,244 B | 560 B | about 600 B |
| a bounded cache: get, put and remove, past a cache path | 1,020 B | 1,692 B | about 420 B + the path | about 400 B + a `Path` (256 B) a result |

Zig has the calls (`sdk/dessen.zig`) and `device_info()`, the board as
`dsn_device_info` has it, but not this layer yet.

### Reading stats

The firmware keeps an append-only log of measured reading sessions at
`/.crosspoint/reading_sessions.jsonl` — **one JSON object per line**:

| key | meaning |
|---|---|
| `doc` | 32-hex sync document id of the book |
| `start` | Unix time of the first counted page |
| `secs` | active reading seconds |
| `tz` | UTC offset in minutes at `start` |
| `from` / `to` | whole-book progress in basis points (0..10000) |

The log is never trimmed, so **stream it with `dsn_fs_read_at`** a chunk at a
time — never load it whole, it outgrows the 64 KB app memory. Parse line by line;
a plain substring search for `"key":` is sound (quotes inside strings are
escaped). Aggregate into per-day seconds (a heatmap), per-hour, streaks, pages,
etc. The full worked example is [`apps/readstats.rs`](../apps/readstats.rs) — a
Rust home launcher that renders heatmap + bar-chart cards. (The schema is owned
by crosspoint `src/sync/ReadingSessionLog.h`.)

## Laying out a screen

The firmware's fonts and components give you the device's look for free, but a
few rules keep spacing honest. `apps/home.c` follows all of them.

- **Size text boxes by line height — never hardcode a height.** `dsn_text_box`
  draws **nothing** (returns `-1`) if its rect is shorter than one line of the
  font. A box that looked fine with a 16px test font vanishes on a device whose
  body font is ~30px. Height a row or box with `dsn_line_height(font)` (× the
  line count), not a guessed pixel value.
- **Let the box center the text.** The firmware vertically centers text in the
  rect you pass, so give a row its full height and a single `y` — don't add your
  own offset on top, or it double-centers.
- **Measure before you place.** For content that sits below variable or wrapped
  text, use `dsn_measure_text` rather than a magic gap, so the layout holds for
  any string and any board font size.
- **One gutter, everywhere.** Pick a single side margin (~28px) and draw every
  screen to `GUTTER … width-GUTTER`. A title row with a hairline rule
  (`dsn_line` in `DSN_LIGHT_GRAY`) under it gives structure cheaply.
- **Selection = an inset rounded pill.** `dsn_fill_round(... , radius, corners)`
  inset from the gutter reads better than an edge-to-edge gray bar. Keep
  contrast: don't draw a gray element (e.g. a progress bar) on the gray
  selection fill — swap it to white when the row is selected.

## Screen standards

Every screen of every app follows these, whatever language it is written in.
They are what makes an app feel like part of the device rather than a demo.
The xpui apps in [dessen-apps](https://github.com/Free-Ink/dessen-apps) lay
out their screens this way.

### Anatomy: bar, content, line

A screen is three bands inside one side margin:

```
┌──────────────────────────────────────┐
│ Shelf 1  3 of 7 plants     (New) (?) │  bar
│                                      │
│              content                 │
│                                      │
│        one line of guidance          │  line (optional)
└──────────────────────────────────────┘
```

- **The bar** is one line of body text plus 16 px (`dsn_line_height(DSN_FONT_BODY) + 16`),
  which is also a comfortable thing to tap. Left: where you are. Right: what
  you can do.
- **The content** takes what is left and sizes itself from it.
- **The line** under the content is one short sentence, or the screen's one
  primary button when there is a next step (xpui: `NavigationScreen::hint`,
  or a `footer` with a `ButtonStyle::Prominent` button).
- **Margins** come from xpui's layout metrics (`Theme::content_area()`, which
  the backend fills in; nothing to do with the firmware's visual theme), or a
  single gutter constant in C. Every band uses the same one.
- **No host title band** when the bar already says where you are. An app's
  name belongs in the launcher, not on every screen.

### The bar

| | Root screen | Pushed screen |
|---|---|---|
| Left | a bold label, then detail in regular weight (`Shelf 1  3 of 7 plants`) | **a back arrow**, then the screen's title in bold |
| Right | actions, as small icon buttons | actions, if any |

- **Every screen's bar starts 8 px from the top of the panel**, so a pushed
  screen's title sits where the root screen's label did. xpui's
  `NavigationScreen` draws this bar: on dessen its `Theme` puts it 8 px down
  and a body line + 16 px tall, with the screen's title and its `detail` on
  the left. (The panel's safe area still adds its own inset above
  everything an app draws; that is the device's, not yours to remove.)
- **Every screen's bar has a rule under it**, across the full width (on e-paper
  a title with nothing under it does not read as a title; xpui's
  `NavigationScreen::bar_rule(false)` drops it for a screen that needs to).
  A pushed screen's bar also has a back arrow before the title:
  `NavigationScreen` draws it on any screen the navigator can go back from.
- **The back arrow is drawn in three 3 px strokes** (xpui's `BackArrow`), a
  line of body text tall.
- At most three actions (`NavigationScreen::toolbar`, small icon
  `BarButton`s). Help is `?`, and is the rightmost.
- A bar action is a symbol everyone reads (`+`, search, `?`); an action
  that needs a word (`New`) is a button in the body. Do not invent icons
  for verbs.

### Navigation is a stack

- **A second page is a second screen**, pushed onto the stack (`xpui::present`),
  not a flag that swaps the first screen's body. The game underneath keeps its
  state and comes back untouched.
- **Every pushed screen has a back arrow at the top left** that pops it
  (`xpui::dismiss`). The arrow and the title beside it are one tap
  target.
- **The system Back does the same thing** as the arrow, and on the root screen
  it leaves the app. Do not claim Back for anything else.
- **Never "tap anywhere to go back"**, and never a screen with no visible way
  out.

### Buttons and taps

- **Outlined capsule** = an ordinary action. **Solid ink capsule** = the one
  primary action on the screen (`Next Shelf`). Never two solid buttons. In
  xpui: `ButtonStyle::Bordered` (a `Button`'s default) and
  `ButtonStyle::Prominent`.
- **A tap target is at least the bar's height** in both directions, with 8 px
  between neighbours. Make the whole row or cell tappable, not just its glyph.
- **Ask before destroying work**, with the host's own dialog (`Modal::confirm`),
  the confirming choice first, and only when there is something to lose: New on
  an untouched board just deals again.

### Words

- **Firmware fonts only** (`DSN_FONT_SMALL/BODY/TITLE`); bold for the label in
  the bar, a heading, and a button, nowhere else.
- **A one-line label is at most about 36 characters**, or it is cut off on a
  narrow panel. Anything longer is wrapped by measuring (`dsn_measure_text`),
  never by guessing.
- **The line under the content says the most useful next thing**, and changes
  with the state: what is wrong (`Plants marked ! are touching.`) before what
  to do (`Tap a cubby to place a plant.`). It never recites the rules.
- **Rules and explanations live on a help screen** behind `?`, with a picture
  of right and wrong before the text.
- **Title Case for anything that names**: a screen's title, a heading, a
  button, a dialog's question and its choices (`How to Play`, `Next Shelf`,
  `Shelf Complete!`). **Sentence case with a full stop for anything that
  explains**: the line under the content, help text. No exclamation marks
  except on success.

### Show state where it is

- Put the state **on the thing**: a number's plaque turns solid when its row is
  right and grey when it is over; a plant that breaks a rule gets a `!` badge.
  The player should not have to read a sentence to find the problem.
- Three weights are enough: outlined (to do), solid (done), grey (wrong).
- Game graphics (pieces, boards, marks) follow
  [`drawing-icons.md`](drawing-icons.md).

### Layout

- **Everything is measured**: sizes come from the screen size and
  `dsn_line_height`, never from pixel constants (gaps and minimums excepted).
- **Portrait and landscape, 480 px to 1448 px**: compute the content's size
  from whichever dimension is short, and centre what is left over. The screen
  tests run every walk at 480×800, 800×480 and 1448×1072; only 480×800 has
  goldens, so look at the others' pictures in `build/screens/` after a change.
- **Size every text box with the line height** (see above): a short box draws
  nothing.

### E-paper

- **Redraw only when something changed**, and the same state must draw the
  same picture (seed any variety from position, not from a clock or random).
- **No animation, no spinners.** A step that takes a while says so once, in
  words, before it starts.
- Large solid-black areas ghost; keep ink for shapes and type.

### Before calling a screen done

- [ ] Bar, content, line; one margin; no host title band.
- [ ] Every bar has a rule under it; a pushed screen has a back arrow, and Back pops it.
- [ ] One primary button at most; destructive actions ask.
- [ ] No label is cut off on a 480 px wide screen.
- [ ] State is visible on the thing itself.
- [ ] Looked at in the simulator, at the smallest and largest board.
- [ ] `make test` drives it: a tap that opens each screen, and the way back. For
      an xpui app (in dessen-apps) that is a walk per screen in
      `tests/xpui/<app>.scenarios` (with `expect=` text that proves it got
      there), and the standards it meets on its `standards =` line.
- [ ] Heap and stack measured with every screen open (`make peaks` in dessen-apps).

## Constraints to design around

- **Memory:** one fixed block, 64 KB today (see `sdk/app.ld`). No `malloc` is
  wired up; use static and stack storage. Keep big arrays modest. (On PSRAM
  boards this cap can be raised per-app later; ask if you need it.)
- **No libc:** the SDK is freestanding. You have the `dsn_*` calls and whatever
  you write yourself. There is no `printf`, `memcpy` from a header, or 64-bit
  divide helper unless you add one. Integer math and your own small helpers are
  the norm — see how the examples format numbers by hand.
- **Speed:** interpreted, so fine for UI and game logic but not for pixel-level
  image work or text layout — those belong in host calls. In practice the e-ink
  refresh dominates everything anyway.
- **Draw only on change:** redrawing every loop makes the screen flash
  constantly. Track state and redraw after a real change.

## Testing

Non-trivial apps should leave one runnable check behind. There are two styles
in this repo:

1. **Self-checking app:** a build that runs entirely in the VM and `return`s 0
   on pass or a failing check number — see `apps/selftest.c` and
   `apps/drawtest.c`. Run with `build/dessen build/selftest.bin`.
2. **Binding test:** drive the real app against a recording draw target and
   assert on the calls it makes — see `freeink/test_host.cpp`. This is how
   `dice`, `lightsout`, and `sudoku` are checked.

Wire either into the `test:` target so `make test` covers your app.

An app can also have **screen tests**: walks through every screen, at three
screen sizes, drawn by this repository's runner (compiled into `dsn`) with
FreeInk's own framebuffer target and real fonts, and checked against the
screen standards and the rules every screen keeps. At 480×800 each screen's
picture and the position of every text and button are also compared with
committed goldens, within 1 px. They are `dsn test`, from the
[Dessen CLI](https://github.com/Free-Ink/dessen-cli), with
a GitHub Action an app's own repository runs them with; its
`docs/scenarios.md` is the reference. The xpui apps in dessen-apps are tested
this way, with unit tests on the host for their logic.

### Test data

On a device the firmware gives an app its world: the files on the card, the
books on the shelf. On the desktop the test gives it, as a folder, and the
same folder serves every app: there is nothing to add to dessen or `dsn` for
an app's data. The folder is the app's storage (`DESSEN_FS_ROOT`; in a walk,
`fs=<folder>`, which `dsn` copies first, so a run never writes to your
tests). What the firmware itself would hand over is read from files under
`.dessen/` in it; without them the runner keeps its own:

| File | What it gives | Without it |
| --- | --- | --- |
| `.dessen/shelf.tsv` | `dsn_recents`, `dsn_recent_shelf` and `dsn_book_progress`: a book a line, `path<TAB>title<TAB>author<TAB>progress`. A path of 1 to 511 bytes from `/`, a title and an author of up to 255 bytes, a progress of 0 to 100 for a book opened (a recent book; they come first, in the file's order) or -1 for one only added. A blank line is an entry the firmware could not read. An empty file is an empty shelf. | Dune (37%) and Hyperion (5%) opened, Neuromancer added |

A line that breaks these rules stops the run (exit 2) with the file and line.
Network fixtures are a second folder, `DESSEN_NET_ROOT` (`net=<folder>` in a
walk), laid out as [Your first app](#your-first-app) describes. dessen-apps' `tests/xpui/fixtures/` has
examples: an empty and a full shelf, a reading log, and a sync account with
its server.

### Describing what you drew

A test can find a text or a button from the draw calls alone, but not what a
toggle's state is, which shapes make one slider, or that a grid is a grid.
`dsn_describe` lets an app (or the toolkit it uses) say so, in any language:

```c
static const char report[] = "toggle\nWi-Fi\nstate=on";
dsn_describe(x, y, w, h, report, sizeof report - 1);
```

```rust
dsn_describe(x, y, w, h, b"toggle\nWi-Fi\nstate=on");
```

```zig
_ = dsn.describe(x, y, w, h, "toggle\nWi-Fi\nstate=on");
```

The report is lines: a **kind** (one word of `a-z 0-9 - _`, at most 24
bytes: `text`, `button`, `toggle`, `progress`, any word your app needs), a
**label** (what a reader would call it, at most 200 bytes; empty or left out
when there is none), then **properties**, one `key=value` a line (a key is a
word like the kind, a value at most 100 bytes, at most 16 of them, no key
twice). Everything is printable text, at most `DSN_DESCRIBE_MAX` (512) bytes
in all; the limits are in `sdk/dessen_abi.h`.

It is a desktop call: a device has no such call (it returns -1 there, as
any unknown call does) and the firmware carries no code for it, so an app
ignores what it returns. The desktop runner checks
the report, refuses a malformed one with `DSN_ERR_INVALID` (-1), so a test run
shows it, and records a good one in the trace with its rectangle, cut to the
screen like a draw:

```
describe 40,100 120x50 toggle state=on | Wi-Fi
```

`dsn test` (the screen tests, in the Dessen CLI) reads these alongside the
draw calls; the screen tests' checks can name what was described.
Report each thing a reader sees once, where it is drawn, after drawing it;
layout that shows nothing needs no report.

An xpui app gets this for free in its test build (built with xpui's `inspect`
feature): every xpui component reports itself. What an app draws itself it reports with `xpui::describe!`,
which a shipped build compiles to nothing, arguments and all:

```rust
xpui::describe!("button", rect, "New", "style" => "bordered");
```

A board game, for example, reports its board as one `grid` whose properties
are its cells and their numbers.

The desktop runner takes, besides the keys and taps above, `T<x>,<y>;` (a
long press) and `^ v < >` (swipes). `DESSEN_TRACE=detail` prints every argument
of every draw call, `DESSEN_SNAPSHOT=<file.png>` draws with FreeInk's
framebuffer target and real fonts and writes the last frame there,
`DESSEN_NOW=<unix seconds>` stops the clock, `DESSEN_SEED=<n>` makes the
random numbers the same on every run, and `DESSEN_COVERS=1` makes full-size
covers. The shelf and other host data come from the storage root ([Test
data](#test-data)).

## Reacting to firmware events

The firmware emits a small set of events (`reader.open`, `reader.exit`,
`reader.session`, `book.downloaded`, `sleep.enter`, `reader.end`). Your plugin
can hook one by adding an `events` section to its `device.json` that names your
app:

```jsonc
{
  "events": {
    "reader.exit":    { "app": "app.bin", "mode": "read"   },
    "book.downloaded":{ "app": "app.bin", "mode": "launch" }
  }
}
```

- **`read`** — the firmware appends the event (one JSON line) to
  `app-events.jsonl` in your plugin folder. Nothing happens on screen; your app
  processes the queue the next time it runs.
- **`launch`** — same queue, and the firmware also opens your app full-screen
  right away (except for `sleep.enter`, where there is no UI). Opening a new app
  mid-flow is intrusive, so prefer `read` unless the event really should
  interrupt the reader.

`reader.end` fires once when the reader reaches the last page. A `reader.end`
handler may also set `"replaces": "end of book"` — reaching the end then opens
your app full-screen *in place of* the firmware's end-of-book menu (this implies
`launch`). Your app owns that screen: offer your own actions and exit (or launch
another book) through the usual syscalls. Paging to the end again re-opens it.

```jsonc
"reader.end": { "app": "app.bin", "mode": "launch", "replaces": "end of book" }
```

Read the queue from your own app directory and clear it when done — it is plain
text, one JSON object per line:

```c
char dir[128];
dsn_fs_app_dir(dir, sizeof dir);          // e.g. "/plugins/myapp"
char path[160];
int plen = /* build dir + "/app-events.jsonl" into path */;
char buf[1024];
int n = dsn_fs_read(path, plen, buf, sizeof buf);
if (n > 0) { /* parse the lines you care about */ dsn_fs_delete(path, plen); }
```

The `vars` object carries the event's fields (`book`, `percent`, `title`, …).
Events route to `app-events.jsonl`, never the network outbox, so the firmware's
own event delivery never touches or deletes your queue.

## Which boards an app needs

Most apps need nothing in particular: they offer a touch path and a button path
and run on every board. An app that is unusable without one kind of input says
so in its manifest:

```json
{ "title": "Sketch", "description": "Draw with a finger", "requires": ["touch"] }
```

| `requires` | meaning |
|---|---|
| absent or `[]` | runs on any board (the norm) |
| `["touch"]` | needs a touch panel |
| `["buttons"]` | needs physical keys |
| `["psram"]` | needs PSRAM (large buffers, book covers) |

`["psram"]` is for an app that cannot run without PSRAM. An app that runs
everywhere and only does more with PSRAM leaves it out, and reads `has_psram`
from `dsn_device` while it runs to switch those features on: in C
`info.has_psram`, in Rust `app::has(Need::Psram)`, in Zig
`dsn.device_info().has_psram`, in xpui `Device::has_psram`.

A launcher reads this **before** the app runs, to decide whether to offer it on
this board; a host that meets a word it does not know treats the app as not
runnable rather than guess. It is not how a running app adapts. That comes from
`dsn_device`: `has_touch` and `has_buttons` for navigation, `hint_height` for
whether button hints show. The same app gets hints on a buttons-only board and
none on a touch board, which no fixed manifest value could say.

On the desktop, `DESSEN_BOARD=touch|buttons|both` picks the board (default:
buttons, no touch), `DESSEN_PSRAM=1` gives it PSRAM (default: none), and
`DESSEN_MANIFEST=apps/<app>.json` names the manifest to check; a
`manifest.json` beside the image is checked too. When the board falls short,
the runner exits with 103 (`DSN_EXIT_NEEDS`) instead of starting the app. A firmware launcher
that checks it answers the same questions from its own board; one that does
not starts the app, which then reads `dsn_device`.

## What a store lists

A manifest can also say what a store will list the app by. The firmware's menu
ignores these keys.

```json
{ "title": "Sketch", "description": "Draw with a finger",
  "id": "org.example.sketch", "version": "1.0.0", "website": "https://example.org/sketch",
  "authors": ["Ana Lima <ana@example.org>"], "contributors": ["Bo Chen"],
  "icon": "icon.png" }
```

- **`id`:** reverse-DNS, and it never changes.
- **`version`:** written as Cargo writes one.
- **`website`:** the app's own page.
- **`authors` and `contributors`:** people written as Cargo's `authors` were,
  `"Name <email>"` or `"Name"`. Contributors are the people who helped later.
- **`icon`:** a 64×64 PNG beside the manifest, in black, white and two greys.

None of these keys is needed. The Dessen CLI's `dsn check` holds each one
present to what it should be (its `docs/dsn.md`, "The manifest").

## Getting it onto a device

```sh
make sd
```

stages `build/sd/plugins/<app>/` folders, each with `app.bin` and a
`manifest.json` (copied from `apps/<app>.json` — `title` and `description` show
in the menu, and `requires`, below, says which boards can drive the app). Copy the folder into `/plugins/` on the reader's SD card, then:

1. **Settings → Connectivity → Plugins** (enable).
2. **Home → Plugins → <your app>**.

To use the bundled `home` app as your launcher, open the built-in Library
to create or refresh its index. Then choose **Recents** under
**Settings → Display → Home Launcher**. Home shows recently opened books first and fills out the shelf
with recently added books from the Library. A book already shown as opened
appears once. Without an index, Home still shows recently opened books.

The firmware launches any plugin folder that contains an `app.bin`. Holding
**Back** quits back to the menu.

A home-launcher app can offer **shortcuts to other dessen apps**: call
`dsn_open_app(path, len)` with a plugin's `/plugins/<name>/app.bin`. It opens
that app full-screen (like `dsn_open_book` opens the reader); when the app exits,
the firmware returns to your launcher. See the `Dice` entry in `apps/minimal.c`.

> The firmware side lives behind `-DCROSSPOINT_DESSEN_APPS` and is **off by
> default**. The device must be running a CrossPoint build with it enabled (see
> the `feat/dessen-apps` branch and the `[dessen_apps]` section in its
> `platformio.ini`). Firmware and apps are built from the same ABI, so rebuild
> both together when the call list changes.

## Other languages

Nothing here is C-specific. An app is just a freestanding **RV32IM** (or
**RV32IMC**) image (no float, ≤64 KB, `_start` → `main` → `exit`) that reaches the
host through one instruction: `ecall` with the call number in `a7`, args in
`a0`–`a6`, result in `a0`. Any language with a freestanding RV32IM backend
works — the runtime never learns what produced the bytes.

### RV32IMC and RV32IM

Apps build as **rv32im** by default, which every VM runs: a firmware's VM
leaves the compressed (`C`) instructions out to save its own flash. **rv32imc**
makes the code about a quarter smaller, so more of the 64 KB is left for data,
but only a VM built with `-DDVM_RVC=1` runs it: `make MARCH=rv32imc …`, the
Rust target `riscv32imc-unknown-none-elf`, `zig build -Dcompressed=true`.
`make test` runs the whole suite both ways, rv32imc on a VM with RVC.

The image header says which it is: `crt0.S` (from `__riscv_compressed`) and the
Rust SDK (from `target_feature = "c"`) set `DSN_IMAGE_RVC` in its
`api_version` word for an rv32imc build. The VM is built without compressed
instructions by default (`DVM_RVC=0`, `make size` shows both): it refuses an
rv32imc app at load (`dvm_load` returns `DVM_LOAD_RVC`), so it never starts.
An embedder with flash to spare builds it with `-DDVM_RVC=1`, and it runs
both. Firmware with a VM from before RV32C reads
the flagged word as an unknown API version and refuses the app too: rebuild the
firmware and the apps together.

The C `hello` is rewritten verbatim in two other languages as worked examples,
each linking against the *same* `sdk/crt0.S` and `sdk/app.ld` as the C apps. The
`ecall` wrappers are **generated** from `abi/freeink.api` by `tools/gen_api.py` —
the same single source of truth as the C header — so every call is first-class
in all three languages, with the ABI's arg-packing handled for you:

- [`apps/hello.rs`](../apps/hello.rs) — **Rust** (`#![no_std]`, no allocator).
  `include!("../sdk/dessen.rs")`, then call `dsn_clear()`, `dsn_text_box(…)`, …
  `make rust` (one-time: `rustup target add riscv32imc-unknown-none-elf riscv32im-unknown-none-elf`).
- [`apps/readstats.rs`](../apps/readstats.rs) — a full Rust app: reading-stats
  cards (heatmap, bar charts) from the firmware's session log, streamed with
  `dsn_fs_read_at` because the log outgrows app memory. Any `apps/<name>.rs`
  builds with `make build/<name>.bin`.
- [`apps/hello.zig`](../apps/hello.zig) — **Zig** (freestanding, no std).
  `@import` the `dsn` module (`sdk/dessen.zig`), then `dsn.clear()`, `dsn.text_box(…)`.
  `make zig` (one-time: install Zig). Or with Zig alone: `zig build` writes
  `zig-out/bin/hello_zig.bin` (the same image, linked by Zig instead of gcc) and
  `zig build run` runs it; a new Zig app is one entry in `apps` in
  [`build.zig`](../build.zig). zls reads the same file, so `dsn.*` resolves in the editor.

Rust is part of the normal build: `make test` builds and checks the Rust apps
along with the C ones, and `make sd` stages them (`hello_rs/`, `readstats/`). Both stop with the install command
if the riscv32imc or riscv32im target is missing; `make test RUST=no` / `make sd RUST=no`
leaves Rust out. Zig is staged as `hello_zig/` whenever Zig is installed. To
pick the staged apps by hand, pass `make sd SD_LANG_APPS="hello_rs"`, or
`SD_LANG_APPS=""` for C only.

The output is the same kind of image as a C app: RV32IM code for the dessen VM,
not for the reader's chip. One `app.bin` runs on every board, ESP32-C3 (RISC-V)
and ESP32-S3 (Xtensa) alike. Only the firmware is built per chip.

### The Rust SDK crate

For a Rust app built with `cargo`, depend on the `dessen` crate in
[`sdk/rust/`](../sdk/rust) instead of `include!`-ing `sdk/dessen.rs`. It has no
dependencies, and it gives you:

- the calls, from the same generated `sdk/dessen.rs`;
- every `DSN_*` constant from `sdk/dessen_abi.h` (events, colours, fonts,
  errors), generated at build time, so nothing is copied by hand;
- with the default `rt` feature, the image header, `_start` and a panic
  handler (the Rust counterpart of `crt0.S`; a panic writes why to
  `crash_report.txt` in the app's folder and exits with `DSN_EXIT_PANIC`,
  112), plus the link script;
- with the `heap` feature, `dessen::heap!(SIZE)`: an allocator over a static
  array, for apps that use `alloc`. The heap counts against the app's memory;
- the [app-side layer](#the-app-side-layer): `http::Request`, `files::config`
  and `files::cache`, `app::require` and `app::has`, `image::draw`, and the `Error` they
  return. It needs
  no feature, and works without `rt` too (`apps/readstats.rs` links the
  crate that way, beside `crt0.S`).

```toml
# Cargo.toml
[dependencies]
dessen = { path = "../dessen/sdk/rust", features = ["heap"] }
```

```toml
# .cargo/config.toml
[build]
target = "riscv32imc-unknown-none-elf"       # or riscv32im-unknown-none-elf
[target.riscv32imc-unknown-none-elf]
rustflags = ["-C", "link-arg=-Tdessen.ld"]   # add "-C", "link-arg=--defsym=APP_MEM=131072" for 128 KB,
                                             # and "-C", "link-arg=--defsym=APP_STACK=8192" to ask only
                                             # for code + data + heap + that stack
```

Or size the stack in the app itself, next to its heap: `dessen::stack!(4096)`
makes the header ask for code, data and heap plus exactly that much stack, and
wins over `APP_STACK`. A stack that runs out writes over the heap below it with
no fault to say so, so size it from a measured peak with room to spare.

A panic leaves why in `crash_report.txt`, in the app's folder (`dsn_fs_app_dir`),
and on the desktop as `app panicked: ...` too (the runner's stderr, the walk
in `dsn test`, through the desktop call `dsn_panic`). By default that is only what costs
next to nothing: the size of an allocation `heap!` could not make
(`out of memory: 1024 bytes`); any other panic says `no message`. Build with
`--cfg dessen_panic_message` (a debug build has it) for the message and where,
`index out of bounds: the len is 3 but the index is 7 at src/main.rs:28:16`:
that keeps every panic's file name, line and message in the image and brings
in `core::fmt`, about 7 KB in a large app, so turn it
on to find a panic, not in what you ship:

```toml
# .cargo/config.toml, next to the link flags
rustflags = ["-C", "link-arg=-Tdessen.ld", "--cfg", "dessen_panic_message"]
```

`cargo build --release` then links with Rust's own `rust-lld`; no gcc or
`crt0.S` is involved. `objcopy -O binary` the ELF into `app.bin`.
[`sdk/rust/examples/selftest_rs.rs`](../sdk/rust/examples/selftest_rs.rs) is a
complete app, and `make rust-sdk` builds and runs it along with the heap's unit
tests.

### Apps built with xpui

[xpui](https://github.com/XPUI-Framework/xpui-framework) is a Rust UI
framework with a dessen backend, `xpui-dessen` (in xpui-backends): a screen is
a type with `body()` and `update()`, and xpui lays it out, moves focus and
routes taps. The xpui apps, Rust versions of hello, dice, Lights Out, Sudoku
and the three home launchers, live in the
[dessen-apps](https://github.com/Free-Ink/dessen-apps) repository, with their screen and unit tests.
Its [`docs/xpui-apps.md`](https://github.com/Free-Ink/dessen-apps/blob/main/docs/xpui-apps.md) is the guide to writing one: the
entry point, memory, image size, and what keeps an image small.
The Dessen CLI's `dsn new` makes a new xpui app that builds and passes
`dsn check` as it is, and `dsn test` once its first run has written the
goldens: start there.

Freestanding **C++** works the same way: target `rv32im` (or `rv32imc`), with
no float, and link with `sdk/crt0.S` and `sdk/app.ld`.

## Adding a capability

If your app needs something the firmware can do but no call exposes yet (a new
shape, frontlight, a file read), you add **one line** to
[`abi/freeink.api`](../abi/freeink.api) and run `python3 tools/gen_api.py`. That
regenerates both the app-side wrapper and the firmware-side dispatch. See
`AGENTS.md` for the recipe and the rules every new call must follow (clip, shape, place,
bounds-check — every app value is untrusted).

## Optional read-only reading history

A host may offer local reading-history queries to applications. Probe
`dsn_reading_stats_read(DSN_STATS_CAPABILITY, 0, buffer, 0)`; version 1
returns 1, unsupported services return UNAVAILABLE. Unknown older syscalls
may return INVALID. Neither error means an empty history. Hosts must
authorize access to the history and any selected book.

- `dsn_reading_stats_start(book, len, anchor_day)`: async query. Empty
  selector means device totals; a 32-hex document ID or authorized absolute
  book path selects a book as well. The anchor is a local Unix day number;
  zero means use the latest valid recorded date. Returns 0 on success,
  DSN_STATS_NO_HISTORY (1) if absent, or an error including
  DSN_STATS_NO_MEMORY (-9) or DSN_ERR_CANCELLED if the host cancels. A new
  query replaces the previous snapshot.
- `dsn_reading_stats_read(kind, first, out, cap)`: reads completed query
  results, not the source book. All integers are unsigned little-endian.
  Returns bytes written except for capability and release. On failure,
  the host must not modify the output.

Version 1 read kinds:

| Kind | Meaning |
|---|---|
| 0 | Capability, first=0, empty output. |
| 1 | Summary, first=0, exactly 192 bytes. |
| 2 | Days, first=local Unix day, up to 64 whole 16-byte records. |
| 3 | Books, first=zero-based index, up to 64 whole 16-byte IDs. |
| 4 | Release, first=0, empty output, returns 0. |
| 5 | Book metadata, first=zero-based index, up to 8 whole 100-byte records. |

Summary layout: at offsets 0,4,8,12,16,20,24,28 are u32 version, flags
(bit 0: book count limited, bit 1: incomplete source tail), anchor day,
latest day, active days in the window, selected book active days,
distinct book count, reserved zero. Offsets 32 and 40 are u64 source
byte count and rejected records (zero if not applicable). Offsets 48
and 104 hold 56-byte device and selected-book totals respectively:
u64 seconds, sessions, dated sessions, then four u64 durations for
morning (06:00–12:00), afternoon (12:00–17:00), evening (17:00–21:00) and night (21:00–06:00).
Offset 160 holds four u64 period durations for the seven days ending at
the anchor.

Each day record contains overall and selected-book seconds (u64).
The window covers up to 371 days ending at the anchor; absent day buckets
are zero. Each book ID is an opaque packed 16-byte identifier. Retain up
to 1024 IDs in ascending order and set the limited flag on overflow.
Book metadata: bytes 0–15 ID, 16–17 progress in basis points (65535 means
unknown), 18 title byte length (0–80), 19 reserved zero, 20–99 zero-padded
UTF-8 title. End of a page returns zero bytes. Metadata represents recorded
history, not live book state. Undated sessions count toward lifetime totals,
not calendar or time-of-day totals.

Release the snapshot before memory-intensive operations. The host may
discard a snapshot when needed and must discard pending work and snapshots
when the application ends. No reading history is changed or uploaded
by these calls; no source file format, device identity, ownership claim or
external service is part of the contract.
