# Changelog

What changed in dessen, newest first.

## Unreleased

- Apps can read an optional launch context from their host with
  `dsn_launch_context`. A successful read consumes the context. The host and
  app agree on its format.
- The desktop runner and the screen tests give an app up to 4 MB on a board with
  PSRAM, as a device does, from 1 MB. Without PSRAM it stays 1 MB.
- Text in the firmware's built-in reading font at any size: a call's font may
  be a number of points, `DSN_FONT_PT_MIN` (8) to `DSN_FONT_PT_MAX` (22), in
  `text_box`, `measure_text` and `line_height`. A firmware binds it with
  `FreeInkHost::setPointFont`; without that, and on the desktop, it is the
  nearest of the three menu fonts.
- `net_request` takes `DELETE`, as services that keep lists (highlights,
  shelves) ask for.
- A request (`net_request`, `fetch_to_sd`) can be 4,096 bytes long, from
  1,024: the pre-signed URL a book service hands out for a download runs past
  2,000. The binding lays it out in a block sized to it, not on the stack.
  (Rust's `save_to` still writes at most 1,024.)

## 0.2.0

- The interpreter reads aligned memory directly instead of calling `memcpy`
  for every fetch, byte and word: on an ESP32-C3 apps' own code takes about a
  third less time (0.83 to 0.56 us per app instruction in eink-qemu), for
  54 B more flash. An ESP32-S3 is as fast as before: its compiler already
  read instructions directly. Apps do not change. `dvm_load` refuses a block
  that is not 4-aligned; `new` and `malloc` always give an aligned one.
- Rust: `app::has(Need)`, whether the board has a touch panel, keys or
  PSRAM, for an app that adapts rather than refuses (`require` is built on
  it). Zig: `DeviceInfo` and `device_info()`, `dsn_device_info` as C has it,
  so every language reads `has_psram`.
- Rust: `PANIC_EXIT_CODE` is gone; a panic exits with `DSN_EXIT_PANIC`
  (112), the constant every language has.
- The Back that stops a blocking call (`fetch_to_sd`) is the app's too: after
  `DSN_ERR_CANCELLED`, the app's next wait gets it as `DSN_EV_BACK`, so it
  does what Back does on its screen (CrossPoint and the desktop runner).
  What the app refreshes before then is held off the panel, so the screen
  the Back leads to is shown with one refresh (the runner's trace marks it
  `# held`, and `# unheld` when the Back drew nothing and it is shown).
  An answer with no body is `DSN_ERR_IO` on the desktop too, as on a device,
  and keeps no file. The C cache keeps a key's last entry from an index that
  holds it twice, as the Rust one does (1,020 B of app code, from 1,148).
  `Session::backButton()`: the rect the app gave `back_button`, for dsn's
  walks.
- A bounded cache in the app-side layer: at most `slots` files (1 to 64),
  the least recently used one reused when it is full. C (`sdk/dessen.h`):
  `dsn_cache_get` / `_put` / `_remove(name, slots, key, out, cap)`, the
  path's length, 0 for a miss, or a `DSN_ERR_*`; Rust:
  `files::Cache::new(name, slots)` and `.get(key)` (`Option<Path>`),
  `.put(key)` (`Result<Path, Error>`), `.remove(key)`. The files are named by
  slot, `cache-<name>-<n>`, so the folder never holds more and nothing is
  listed; an index, `cache-<name>.index` (a format byte, then the keys'
  32-bit FNV-1a hashes and slots, least recently used first), orders them. A
  missing or damaged index is an empty cache, a slot file gone is a miss,
  fewer slots drop the keys past them with their files. No heap: 321 bytes
  of index on the stack of each call. `captest` and `layer_rs` check it.
- `apps/picture`, for trying `image_convert` on a reader: it converts a
  cover-sized JPEG and PNG and a large JPEG from its own folder, draws each,
  and says how long the conversion took. `make sd` now copies an app's own
  files (`apps/<name>/`) into its folder on the card.
- Two calls, for an app that shows a server's pictures or draws its own
  bar. `dsn_back_button(x, y, w, h)` (29) tells the host where the app's
  back arrow is: a tap there is Back (`DSN_EV_BACK`), also while a
  `dsn_fetch_to_sd` keeps the app parked, so it stops the download. The
  rect is cut to the safe area as a draw is; a width of 0, or nothing left
  on the screen, clears it, and so does the app's end (CrossPoint:
  `HeaderBackTapTarget`; the desktop runner maps a tap inside it to `b`).
  `dsn_image_convert(src, dest, height)` (55) makes a JPEG or PNG a 1-bit
  BMP through the converter the host already has for its own book covers:
  `height` 2 to 2,048, covering a box 0.6
  of that wide; a `.bmp` is copied. It blocks; `DSN_ERR_IO` with no source,
  `DSN_ERR_FORMAT` (-7, back) for what it cannot read, nothing kept on an
  error. The desktop decodes with stb_image (`host/Image.*`,
  `host/stb_image.h`, desktop only; `docs/renderer-differences.md`). Both
  cost an X3 (ESP32-C3) firmware 482 B of flash and no RAM.
- `dsn_image_draw(bmp_path, x, y)` (C) and `dessen::image::draw(path, x, y)`
  (Rust), app-side: a 1-bit BMP drawn in strips through `dsn_fs_read_at` and
  `dsn_bitmap`, on a 512-byte stack buffer (911 B / 1,244 B of rv32im code).
  `apps/imagetest.c` checks the conversion and the pixels; `drawtest`,
  `nettest` and `layer_rs` check the rest.
- Names: a panic's text is kept in `crash_report.txt`; `DSN_EXIT_NEEDS`
  (103) is what `dsn_require`, `app::require` and the runner end with;
  Rust's `files::Path` (was `AppPath`), `impl From<i32> for Error` (was
  `Error::from_code`) and `Error::Format`. The desktop runner makes the app's
  folder (`/app`) under the storage root.
- The app-side layer: what the removed calls did, as SDK code over the
  PR's calls, so it costs the firmware nothing and an app only what it
  uses. C (`sdk/dessen.h`): `dsn_request_get` / `_post` / `_header` /
  `_send` / `_save`, `dsn_config_path` / `dsn_cache_path`,
  `dsn_require(DSN_NEED_*)`, and `dsn_panic(text, len)`, which now writes
  `crash_report.txt` and exits 112 on a device too (`tools/gen_api.py` leaves its
  wrapper to `dessen.h`). Rust (the `dessen` crate): `http::Request`
  (`get`, `post`, `header`, `body`, `send`, `save_to`), `http::Response`,
  `files::config` / `files::cache`, `app::require(Need::*)` and
  `dessen::Error`. `readstats` uses it (1.3 KB less stack on its import),
  linking the crate (`build/rust-lib`); `nettest`, `captest` and
  `sdk/rust/examples/layer_rs.rs` check it in `make test`.
- Smaller in the firmware. On an ESP32-C3 (`make size`) the VM is about
  1.3 KB and the binding about 8.1 KB; in a CrossPoint build the whole of
  dessen is about 19.6 KB less flash than before this list's calls were cut,
  and about 0.8 KB less than the call set it went back to. Firmware and apps
  are rebuilt together; `DSN_API_VERSION` stays 1.
- The call set is the PR's again: `dsn_image_draw` (29),
  `dsn_text_input_with` (41), `dsn_fs_folder` (55),
  `dsn_http_request_to_sd` (58), `dsn_http_response_head` (59) and
  `dsn_download_start` / `_status` / `_cancel` (60–62) are gone, with
  `DSN_EV_DOWNLOAD`, `DSN_PENDING`, `DSN_ERR_BUSY`, `DSN_ERR_FORMAT`,
  `DSN_ERR_NO_MEMORY`, `DSN_FOLDER_*`, `DSN_IMAGE_CENTER` / `_TRANSPARENT` /
  `_BOX_MAX`, `DSN_RESPONSE_HEAD_MAX`,
  `freeink/DessenDownload.*`, `host/Image.*` and `host/stb_image.h`.
  (Of these, numbers 29 and 55 now hold `dsn_back_button` and
  `dsn_image_convert`; `DSN_ERR_FORMAT`, `host/Image.*` and `host/stb_image.h`
  came back with the latter, and `dsn_image_draw` is now an app-side helper;
  see above.) `DSN_ERR_CANCELLED` is now -6. The firmware no longer checks a manifest's
  `requires`; the desktop runner still does (exit 103).
- Desktop calls. A line in `abi/freeink.api` marked `[desktop]` is compiled
  only with `DESSEN_DESKTOP`: a firmware's dispatch has no case and no code
  for it and answers -1, as for any unknown call. `dsn_describe` (28) and
  `dsn_panic` (6) are desktop calls; the runner, its host test and dsn build
  with `-DDESSEN_DESKTOP` (`host/DesktopServices` requires it).
- A panicking app says why. `dsn_panic(text)` ends the app on the desktop
  with `DSN_EXIT_PANIC` (112) and its text (the first `DSN_PANIC_TEXT_MAX`,
  256, bytes, printable): the runner prints `app panicked: <text>`
  (`Session::error()`, so dsn shows it too). The Rust SDK's panic handler
  writes the text to `crash_report.txt` in the app's folder (`dsn_fs_app_dir`),
  where a device keeps it, then calls `dsn_panic`, then exits 112. By
  default the text is only the size of an allocation `heap!` could not make
  (`out of memory: 1024 bytes`); `--cfg dessen_panic_message` (and a debug
  build) adds the message and where, at the cost of `core::fmt`.
  `sdk/rust/examples/panic_rs.rs` checks both builds and the file in
  `make test`.
- `dsn_fetch_to_sd(request, dest)` takes a request, the text
  `dsn_net_request` takes (`"GET <url>"`, then `Name: value` header lines),
  so a download carries headers such as `Authorization`; it takes a GET
  only. The binding checks the text once, for both calls (a known method, a
  printable URL, token names, printable values, at most 1,024 bytes; `Host`,
  `Connection`, `Content-Length` and `Transfer-Encoding` refused), and hands
  the host one laid-out form, `"METHOD\0URL\0name\0value\0...\0"`, with its
  length: `Services::netStart(request, len, body, bodyLen, resp, cap)` and
  `Services::fetchStart(request, len, dest)`. A 401 or 403 is
  `DSN_ERR_DENIED`; Back, Home and leaving the app cancel it
  (`DSN_ERR_CANCELLED`, no file kept). It still blocks, with no screen of the
  host's: an app puts up its own popup first. On the desktop a fixture's
  `.require` lists the headers it must carry (else 401), `.status` its
  status, and `.stall` stops it until `b` cancels it. `apps/nettest.c`
  checks it in `make test`.
- Drawing goes through the FreeInk SDK's own primitives again, under a clip:
  each step draws inside a clip of the safe area (and the app's
  `dsn_set_clip`), so the renderer cuts a shape across the edge from the
  whole shape. A rect is cut 1,024 px outside the safe area, a line or
  triangle point more than 8,192 px out draws nothing, and a bitmap reaching
  past 1,024 px is refused, so no SDK loop walks a 32767-wide shape. On a
  target that cannot clip, a shape across the edge is left out and a bitmap
  across it refused. `clear` still wipes the whole panel. The binding's own
  fill, round, stroke, line and triangle geometry is gone, and with it the
  light-grey hairline fix (see `docs/renderer-differences.md`).
- The dispatch is table-driven: one table says which arguments are pointers
  or strings, checked once before the `switch`.
- The VM is RV32IM by default (`DVM_RVC=0`); `-DDVM_RVC=1` adds the
  compressed (RV32C) instructions through a table-driven expander, each
  16-bit instruction expanded to the 32-bit one it stands for; reserved,
  F/D and `c.ebreak` encodings trap as illegal instructions.
  `vm/test_rvc.c` checks the expander against GNU as and against the old
  switch over all 65,536 halfwords.
- Apps build as rv32im by default (`MARCH ?= rv32im`, the Rust SDK's docs on
  `riscv32im-unknown-none-elf`, `zig build -Dcompressed=true` for rv32imc).
  `make test` runs the whole suite twice, rv32im on the default VM and
  rv32imc on a `DVM_RVC=1` VM (`build/dessen-rvc`), and checks that the
  default VM refuses an rv32imc app; so does CI. `make size` shows both VMs.
- The image header's `api_version` word has `DSN_IMAGE_RVC` (bit 31) set
  when the app uses compressed instructions: `crt0.S` sets it from
  `__riscv_compressed`, the Rust SDK from `target_feature = "c"`. A VM
  without RVC refuses such an image at load, and so does firmware with a VM
  from before RV32C (it reads the word as an unknown API version).
- `dvm_load` says why it refuses an image: it returns `DVM_LOAD_OK` (0),
  `DVM_LOAD_INVALID`, `DVM_LOAD_VERSION` or `DVM_LOAD_RVC`, and leaves the
  VM and its memory untouched when it refuses; the desktop runner names it.
- `dsn_device_info.has_psram`, in the struct's spare byte: 1 when the board
  has PSRAM, so an app that runs everywhere switches PSRAM-only features on
  as it runs. The size is unchanged, and a host from before it answers 0. A
  host sets it with `FreeInkHost::setPsram`; the desktop runner's comes from
  `DESSEN_PSRAM`, which `make test` covers with a manifest's
  `"requires": ["psram"]` and an exit of 103.
- `DSN_EV_HELD` (`0x200`), set on a `DSN_EV_CONFIRM` whose key was held past
  the firmware's long press, so an app offers a second action from keys as a
  `DSN_EV_LONG_PRESS` offers it from a finger. `DSN_EV_TYPE` is unchanged,
  so an app that ignores the flag sees a plain Confirm. A firmware marks it
  with `FreeInkHost::markHeld()` before the step, as it marks a sideways key;
  the desktop runner reads `C` as a held Confirm.
