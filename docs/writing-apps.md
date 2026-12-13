# Writing a dessen app

A dessen app is a small program that runs **inside** CrossPoint firmware, in a
sandbox, without being flashed to the chip. You compile it to a tiny `.bin`,
drop it on the SD card, and launch it from the Plugins menu. It draws through
the firmware's own renderer and fonts, so it looks like part of the device.

This guide gets you from nothing to an app running on a real reader.

## What an app is (and isn't)

- It is a **RISC-V (RV32IMC) binary** that the firmware runs with a ~2.4 KB
  interpreter. The interpreter bounds-checks every memory access, so a buggy or
  hostile app cannot touch firmware memory, the SD card, or anything else it
  was not handed.
- It talks to the device **only through system calls** (`dsn_*`). It has no
  direct hardware access: no GPIO, no Wi-Fi radio, no flash. Capabilities exist
  only where the firmware chose to expose one.
- It is **not** a firmware image, a plugin.js browser script, or a Lua script.
  It is compiled C (or Rust/Zig — anything that targets bare RV32IMC or
  RV32IM), linked against the dessen SDK in [`sdk/`](../sdk).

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
- `DOWNLOAD` — not an input: your background download moved or ended (see
  [Downloads](#downloads)). No coordinates.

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
| `dsn_panic(text,len)` | Quit with `DSN_EXIT_PANIC` (112), leaving why: the runner prints `app panicked: <text>`, `dsn test` shows it with the walk, the firmware logs it. The host keeps `DSN_PANIC_TEXT_MAX` bytes of it. The Rust SDK's panic handler calls it |
| `dsn_random() -> u32` | Hardware random number |
| `dsn_clear()` | White the whole panel |
| `dsn_refresh()` | Push the frame to the display |
| `dsn_fill(x,y,w,h,color)` | Filled rect; `dsn_fill_round(...,radius,corners)` for rounded |
| `dsn_stroke(x,y,w,h,color,width,radius,corners)` | Outlined rect; a width of half the shorter side or more fills it |
| `dsn_line(x0,y0,x1,y1,width,color)` | Line, width 1–8 |
| `dsn_triangle(ax,ay,bx,by,cx,cy,color)` | Filled triangle. Any shape or line crossing the screen's edge is cut there |
| `dsn_text(x,y,s)` | One line, small font, to the right edge (convenience) |
| `dsn_text_box(x,y,w,h,s,len,font,align,max_lines,flags)` -> 0/-1 | Wrapped, aligned, bold/inverted text |
| `dsn_measure_text(s,len,font,flags) -> u32` | `width<<16 \| height` before drawing |
| `dsn_line_height(font) -> px` | Line height of a font |
| `dsn_bitmap(x,y,w,h,data,len,bw,bh,format,mode,color,rotation)` -> 0/-1 | 1-bit image |
| `dsn_image_draw(path,len,x,y,max_w,max_h,flags)` -> `w<<16 \| h`, 0 or error | A JPEG or PNG file on the card drawn straight into the frame, fitted to the box (`DSN_IMAGE_CENTER`: centred in it), dithered and opaque (`DSN_IMAGE_TRANSPARENT`: ink only), its pixels in the host's memory, never your heap. See [Images](#images) |
| `dsn_set_clip(x,y,w,h)` -> 0/error | Limit every later draw to a rectangle, until the next call; a negative width lifts it. Kept between events, never applied to the firmware's own drawing |
| `dsn_describe(x, y, w, h, report, len)` -> 0/error | Says what the app drew in a rectangle, for tests: `"kind\nlabel\nkey=value..."`. A device ignores it; the desktop records it and refuses a malformed report with -1. See [Describing what you drew](#describing-what-you-drew) |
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
  on-screen keyboard and hands back the text. `dsn_text_input_with(prompt,
  initial, out, len)` opens the same keyboard on text to edit, such as a value
  already saved: the first `min(initial_len, len)` bytes of `initial`. The
  desktop runner, typed by hand, prints the starting text on stderr (dsn's
  walks stay quiet), and the line it reads replaces it.
- **Storage** (the SD card; path rules enforced): `dsn_fs_read`,
  `dsn_fs_read_at(path, offset, out, len)` (ranged read — for files bigger than
  app memory), `dsn_fs_write`, `dsn_fs_list`, `dsn_fs_delete`,
  `dsn_fs_app_dir` (your own plugin folder), `dsn_fs_folder` (where your app
  keeps what it saves, see below), `dsn_keystore`, `dsn_image_draw`
  (a JPEG or PNG, drawn; see [Images](#images)).
- **Your app's own folders:** `dsn_fs_folder(kind, sub, sub_len, path, len)`
  gives `/.config/<app>` for `DSN_FOLDER_CONFIG` (settings and saved data) and
  `/.config/<app>/cache` for `DSN_FOLDER_CACHE` (what can be fetched again),
  `<app>` being your plugin folder's name. The reader makes every missing
  level, so never make them yourself. Pass `""` for the folder itself, or a
  relative path to have it make your own structure under it:
  `dsn_fs_folder(DSN_FOLDER_CACHE, "covers/2026", 11, path, sizeof path)`
  gives `/.config/<app>/cache/covers/2026`. An absolute path or a `..` is
  refused (`DSN_ERR_INVALID`). Keep nothing of your own in your plugin folder:
  installing the app again may replace it.
- **Network:** `dsn_net_request` (one HTTPS request), `dsn_fetch_to_sd` (stream a
  URL straight to a file), `dsn_http_request_to_sd` (a request with headers,
  its answer streamed to a file), `dsn_http_response_head` (the last
  download's status and headers), `dsn_download_start` /
  `dsn_download_status` / `dsn_download_cancel` (the same download, run
  while your app runs on); see [Downloads](#downloads).
- **Crypto:** `dsn_hash`, `dsn_aes_cbc`, `dsn_rsa_keygen`, `dsn_rsa_encrypt`,
  `dsn_rsa_decrypt`, `dsn_rsa_sign`, `dsn_pkcs12_parse`.
- **Board:** `dsn_battery` (percent, with the power state `DSN_PWR_*` in the 2nd
  byte), `dsn_backlight` / `dsn_backlight_get`, `dsn_haptic`, `dsn_accel`.
- **Launcher / home:** `dsn_open_book`, `dsn_open_app`, `dsn_open_settings`,
  `dsn_open_browser`, `dsn_open_home(DSN_HOME_*)`, `dsn_recents`,
  `dsn_recent_shelf`, `dsn_book_progress`, `dsn_book_cover`, `dsn_wifi_connect`.

Text input, network, and key generation are **async**, but they look synchronous
to your app: the firmware parks the VM while the work runs and resumes you with
the result — just read the return value. A background download
(`dsn_download_start`) is the one that does not park you; see
[Downloads](#downloads).

### Downloads

**The firmware never draws over your app while a transfer runs.** No call
here puts up a screen of its own: not `dsn_net_request`,
`dsn_fetch_to_sd`, `dsn_http_request_to_sd`, `dsn_wifi_connect`, nor a
background download. What the person sees is what your app drew, so put up
your own popup ("Loading", "Connecting") before you call.

`dsn_fetch_to_sd(url, dest)` saves the file whole or not at all, and keeps
your app parked until it ends: nothing of your app runs meanwhile, so draw
your popup and `dsn_refresh` first. Back, and whatever leaves your app (Home,
sleep), stop it: it returns `DSN_ERR_CANCELLED` and keeps no file (an older
file at `dest` stays as it was). Use it, and `dsn_http_request_to_sd`, for
short work: a page, a lookup, a cover.

`dsn_http_request_to_sd(request, body, dest)` is the same download for a
request of your own: `request` is `dsn_net_request`'s request text,
`"GET <url>\r\nName: value\r\n..."` or a `POST` with its `body`, so a
book behind a login comes with its `Authorization`. The headers are checked
as `dsn_net_request` checks them, and `Host`, `Connection`,
`Content-Length` and `Transfer-Encoding` are refused (`DSN_ERR_INVALID`):
the firmware's HTTP client sets those itself. It returns the bytes saved, or
`DSN_ERR_DENIED` when the server answered 401 or 403, `DSN_ERR_CANCELLED`,
`DSN_ERR_TOO_BIG`, `DSN_ERR_IO` (no answer, or another status), or
`DSN_ERR_INVALID`. `dsn_fetch_to_sd` stays its own call: a 401 there is
`DSN_ERR_IO`, and it keeps no head.

`dsn_http_response_head(out, len)` then tells you what came back for the
last `dsn_http_request_to_sd`: `"<status>\r\n"`, then a `"name: value\r\n"`
line for each header, names lowercased, in the order they came (a redirect's
own answer is not kept). It writes whole lines only, as many as fit;
`DSN_RESPONSE_HEAD_MAX` (2048) always takes all of it. It returns the length
written, or `DSN_ERR_UNAVAILABLE` when the last request got no answer (or
none was made), and after a `dsn_net_request` or a `dsn_fetch_to_sd`, which
keep no head. A `DSN_ERR_DENIED` download's head carries the server's
`www-authenticate`, to know which login it wants, when the answer has a
body, as a 401 usually has. **One limit:** on a device, a GET's headers are
read as its body starts, so an answer with no body (a 401 with
`Content-Length: 0`, a 204) gives only its status line; a 401 or 403 is
`DSN_ERR_DENIED` all the same. A `POST` gives every answer's headers.

#### A long download: `dsn_download_start`

For a transfer the reader waits on (a book, say), with a progress bar and
a Cancel of your own, start it in the background: your app runs on, draws,
and takes input as usual, and you show progress as it comes.

```c
static const char req[] = "GET https://example.org/book.epub\r\n";
int rc = dsn_download_start(req, sizeof req - 1, "", 0, "/book.epub", 10);
// 0: started. Draw your popup, then wait for events as always.
for (;;) {
  uint32_t e = dsn_wait_event();
  if (DSN_EV_TYPE(e) == DSN_EV_DOWNLOAD) {
    unsigned char p[8];  // {u32 received, u32 total}, little-endian
    int st = dsn_download_status(p, sizeof p);
    if (st == DSN_PENDING) { /* redraw the bar */ continue; }
    /* st: the bytes saved, or a DSN_ERR_*: the download has ended */
  } else if (DSN_EV_TYPE(e) == DSN_EV_BACK) {
    dsn_download_cancel();  // leaving: stop it first (the host would anyway)
    /* go back */
  }
}
```

What every host guarantees:

- `dsn_download_start(request, body, dest)` takes `dsn_http_request_to_sd`'s
  request text, body and `dest`, with the same checks. It returns 0 once the
  host has it, `DSN_ERR_INVALID`, `DSN_ERR_TOO_BIG` (a body over 1024 bytes;
  the host copies the body, so you may reuse your buffer at once),
  `DSN_ERR_UNAVAILABLE` (no network here), or `DSN_ERR_BUSY`. Everything the
  transfer says comes later, through `dsn_download_status`.
- `DSN_EV_DOWNLOAD` (11) arrives from `dsn_wait_event` when it moved or
  ended: at most one waits at a time. A device sends one once the size is
  known, then about once a second while bytes come, and always one at the
  end. Read `dsn_download_status` then.
- `dsn_download_status(progress, len)` writes `{u32 received, u32 total}`
  when `len` is 8 or more; `total` is 0 when the server gave no size (show
  no bar then, only a message). It returns `DSN_PENDING` (-9) while it runs,
  then its end, kept until your next `dsn_download_start`: the bytes saved,
  or `DSN_ERR_DENIED` (401, 403), `DSN_ERR_CANCELLED`, `DSN_ERR_TOO_BIG`,
  `DSN_ERR_IO`, as `dsn_http_request_to_sd` returns. `DSN_ERR_UNAVAILABLE`
  when you started none.
- `dsn_download_cancel()` stops it and keeps your app until it has stopped,
  with no file kept and an older one at `dest` untouched. It returns the end,
  as `dsn_download_status` does (the bytes saved if it ended before the stop).
- One at a time. While it runs, every other call that waits on the device is
  refused with `DSN_ERR_BUSY` (-10): `dsn_net_request`, `dsn_fetch_to_sd`,
  `dsn_http_request_to_sd`, `dsn_download_start`, `dsn_wifi_connect`,
  `dsn_text_input`, `dsn_text_input_with` and `dsn_rsa_keygen`; so is
  `dsn_http_response_head`, which gives the download's head after it ends.
  Drawing, `dsn_refresh`, `dsn_wait_event`, storage and crypto work as usual;
  `dsn_image_draw` may answer `DSN_ERR_NO_MEMORY` while the network holds
  the host's memory.
- Leaving stops it. `exit`, a panic, a fault and every `open_*` cancel it
  first, so going Home, or to the reader, never leaves a transfer behind.
  Back is yours: it reaches your app as `BACK`, as ever. Never make it wait
  on the download: let one Back leave the screen and stop the download with
  it, so a person who thinks nothing is happening can always go back.

On the desktop, a request's fixture (`<host><path>`, see `dsn`'s `net=`)
can have `.status` beside it (its status, else 200; `dsn_fetch_to_sd` saves
the body whatever it says), and for `dsn_http_request_to_sd` and
`dsn_download_start` more: `.headers` (`Name: value` lines it answers
with; `Transfer-Encoding: chunked` among them gives no size),
`.require` (`Name: value` lines the request must carry, else it answers
401) and `.stall` (a byte count: the answer stops there, as a server gone
silent, until it is cancelled). The body comes in steps: a
`DSN_EV_DOWNLOAD` for the head, one after each of the first three quarters,
then one at the end. A stalled blocking download stops the runner on your
app's own last frame when the input runs out, and a `b` stops it, as Back
does on a device.

### Images

`dsn_image_draw(path, len, x, y, max_w, max_h, flags)` shows a picture from
the card, such as a cover your app downloaded with `dsn_fetch_to_sd`, drawn
straight into the frame, so your memory never holds it. The host reads the
file (the same path rules as `dsn_fs_read`), decodes it in its own memory,
scales it to fit `max_w` x `max_h` (1 to `DSN_IMAGE_BOX_MAX` each), up or
down, keeping its shape, and dithers it to 1 bit. It puts the picture at the
box's top-left corner (or centred in it, with `DSN_IMAGE_CENTER`), and draws
it whole: its white pixels white, its ink black, over whatever was there
(with `DSN_IMAGE_TRANSPARENT`, only its ink, as `dsn_bitmap` draws
`DSN_BITMAP_BW` pixels). It draws in safe-area coordinates, cut to the
screen and to your `dsn_set_clip`, as every draw is. It returns
`w << 16 | h` as drawn, or 0 when no part of the box shows (nothing is read
then: a list can draw every row's cover and pay only for the ones on
screen):

```c
int r = dsn_image_draw("/covers/dune.jpg", 16, x, y, 120, 180, DSN_IMAGE_CENTER);
if (r < 0) draw_placeholder(x, y, 120, 180);
```

It reads JPEG (baseline and progressive) and PNG (not interlaced), found by
their first bytes, not their name, up to 2048 x 3072. The colour is turned to
grey and an alpha channel is not used (a transparent pixel shows its colour).
A progressive JPEG is decoded at an eighth of its size on a device, so it
comes out softer. Errors: `DSN_ERR_IO` (no such file), `DSN_ERR_FORMAT` (not
an image the host reads), `DSN_ERR_NO_MEMORY` (the host had no working
memory just then: a board without PSRAM, with Wi-Fi up, may; try later or
show a placeholder), `DSN_ERR_INVALID` (a bad
path, box or flag).

The call blocks while it decodes. The host keeps the last picture it
decoded, with its path, box, file size and time, so drawing it again (each
repaint of the same screen) skips the decode: a 600 x 900 JPEG fitted to
240 x 360 decodes in about 0.4 s on an X4 (0.25 s on an X4 Pro; a
1200 x 1800 one 1.5 s and 1 s), and the kept picture draws again in about
0.14 s (0.07 s). Show one picture a screen: two drawn in turn on every
repaint decode each time. The host frees the picture when your app writes or
deletes a file, starts a network call, or ends.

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

On a device the call does nothing and returns 0: it costs the firmware a
dispatch entry and nothing else, and draws nothing. The desktop runner checks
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
from `dsn_device` while it runs to switch those features on.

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
the runner exits with 103 instead of starting the app. On a reader, the
firmware answers the same questions from its own board.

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

Nothing here is C-specific. An app is just a freestanding **RV32IMC** or
**RV32IM** image (no float, ≤64 KB, `_start` → `main` → `exit`) that reaches the
host through one instruction: `ecall` with the call number in `a7`, args in
`a0`–`a6`, result in `a0`. Any language with a freestanding RV32IM backend
works — the runtime never learns what produced the bytes.

### RV32IMC and RV32IM

Apps build as **rv32imc** by default: the compressed (`C`) instructions make the
code about a quarter smaller, so more of the 64 KB is left for data, at a small
cost in speed. **rv32im** stays fully supported: `make MARCH=rv32im …`, the Rust
target `riscv32im-unknown-none-elf`, `zig build -Dcompressed=false`. `make test`
runs the whole suite both ways.

The image header says which it is: `crt0.S` (from `__riscv_compressed`) and the
Rust SDK (from `target_feature = "c"`) set `DSN_IMAGE_RVC` in its
`api_version` word for an rv32imc build. The VM is built with compressed
instructions by default and runs both. An embedder that wants the smallest VM
builds it with `-DDVM_RVC=0` (`make size` shows both): that VM runs rv32im apps
exactly as before and refuses an rv32imc one at load (`dvm_check` says
`DVM_LOAD_RVC`), so it never starts. Firmware with a VM from before RV32C reads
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

The output is the same kind of image as a C app: RV32IMC code for the dessen VM,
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
  handler (the Rust counterpart of `crt0.S`; a panic exits with
  `dessen::PANIC_EXIT_CODE`, 112, through `dsn_panic`), plus the link script;
- with the `heap` feature, `dessen::heap!(SIZE)`: an allocator over a static
  array, for apps that use `alloc`. The heap counts against the app's memory.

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

A panic tells the host why, as `app panicked: ...` (the runner's stderr, the
walk in `dsn test`, the firmware's log). By default that is only what costs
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

Freestanding **C++** works the same way: target `rv32imc` (or `rv32im`), with
no float, and link with `sdk/crt0.S` and `sdk/app.ld`.

## Adding a capability

If your app needs something the firmware can do but no call exposes yet (a new
shape, frontlight, a file read), you add **one line** to
[`abi/freeink.api`](../abi/freeink.api) and run `python3 tools/gen_api.py`. That
regenerates both the app-side wrapper and the firmware-side dispatch. See
`AGENTS.md` for the recipe and the rules every new call must follow (clip, pin,
bounds-check — every app value is untrusted).
