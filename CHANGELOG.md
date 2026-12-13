# Changelog

What changed in dessen, newest first.

## Unreleased

- The firmware never draws over an app while a transfer runs. A background
  download for a long transfer: `dsn_download_start(request, body, dest)`
  (call 60) takes `dsn_http_request_to_sd`'s request, body and `dest`, with
  the same checks, and returns at once; the app runs on and takes input as
  usual. The new event `DSN_EV_DOWNLOAD` (11) says it moved or ended (at
  most one waits; about once a second on a device, a step per quarter on the
  desktop), `dsn_download_status(progress)` (call 61) writes `{u32 received,
  u32 total}` (total 0: no size given) and returns the new `DSN_PENDING`
  (-9) while it runs, then its end, kept until the next start, and
  `dsn_download_cancel()` (call 62) stops it and returns its end. One runs at
  a time: while it does, every other async call and `dsn_http_response_head`
  are refused with the new `DSN_ERR_BUSY` (-10); its POST body (at most 1024
  bytes, else `DSN_ERR_TOO_BIG`) is copied by the binding. `exit`, a panic,
  a fault and every `open_*` cancel it first. A host steps the app while
  `FreeInkHost::downloadRunning()`, and lends the progress through the new
  `Services::downloadMoved` and the stop through `Services::downloadCancel`;
  `downloadStart` and `poll` are unchanged. `dsn_fetch_to_sd` and
  `dsn_http_request_to_sd` still block, with no screen of the host's: an app
  puts up its own popup first, and Back, Home and sleep stop them
  (`DSN_ERR_CANCELLED`). The desktop runner's downloads now come in steps (the
  head, then a quarter at each), a fixture's `.stall` (a byte count) stops
  one there as a server gone silent, and a `Transfer-Encoding: chunked` in
  its `.headers` gives no size; a stalled blocking download stops the runner
  on the app's own frame, and `b` stops it. `apps/downloadtest.c` and
  `apps/asynctest.c` check it in `make test`. Firmware and apps are rebuilt
  together; `DSN_API_VERSION` stays 1.
- `dsn_fs_folder(kind, sub, path)` (call 55): the app's own folders,
  `/.config/<app>` (`DSN_FOLDER_CONFIG`) and `/.config/<app>/cache`
  (`DSN_FOLDER_CACHE`), with an optional relative `sub` under them. The
  binding builds the path from the last part of `fsAppDir` and makes every
  missing level through the new `Services::fsMakeDir` (one folder, its parent
  there), so an app never makes them itself. Firmware and apps are rebuilt
  together; `DSN_API_VERSION` stays 1. `captest` checks it on the desktop.
- `DownloadPort::poll()`, called every few milliseconds while `runDownload`
  waits on the server, before it reads the cancel flag. `progress()` falls
  silent while a server sends nothing, so a firmware that reads its input
  only there missed a tap made while the server was silent. The
  default does nothing, so a port that does not override it is unchanged.
- `dsn_text_input_with(prompt, initial, out)` (call 41) opens the firmware's
  keyboard on text to edit, the first `min(initial_len, out_len)` bytes of
  `initial`, so an editor offers the value it is changing. `dsn_text_input`
  (call 40) is unchanged, and `DSN_API_VERSION` stays 1: the call is new, so
  an app built before it runs as it did. `Services::textInputStart` takes the
  starting text (`initial`, `initialLen`, already cut to the answer's room;
  empty for call 40); typing by hand, the desktop runner prints it on stderr.
- `dsn_device_info.has_psram`, in the struct's spare byte: 1 when the board
  has PSRAM, so an app that runs everywhere switches PSRAM-only features on
  as it runs. The size is unchanged, and a host from before it answers 0. A
  host sets it with `FreeInkHost::setPsram`, from the same answer it checks a
  manifest's `"requires": ["psram"]` against; the desktop runner's comes from
  `DESSEN_PSRAM`, which `make test` now covers with an exit of 103.
- `DSN_EV_HELD` (`0x200`), set on a `DSN_EV_CONFIRM` whose key was held past
  the firmware's long press, so an app offers a second action from keys as a
  `DSN_EV_LONG_PRESS` offers it from a finger. `DSN_EV_TYPE` is unchanged,
  so an app that ignores the flag sees a plain Confirm. A firmware marks it
  with `FreeInkHost::markHeld()` before the step, as it marks a sideways key;
  the desktop runner reads `C` as a held Confirm.
- HTTP headers both ways. `dsn_http_request_to_sd(request, body, dest)`
  (call 58) takes `dsn_net_request`'s request text, `GET` or `POST`, with
  its headers, and saves the answer's body at `dest` as `dsn_fetch_to_sd`
  saves it (whole or not at all),
  so a book behind a login fits on the card. The binding checks the text by
  `net_request`'s rules and hands the host its parts in a `Download`,
  through the new `Services::downloadStart`, beside `fetchStart`, which
  `dsn_fetch_to_sd` still uses unchanged, so a firmware's fetch stays as it
  is. A 401 or 403 is `DSN_ERR_DENIED`, decided by the binding from the
  answer's status. `dsn_http_response_head(out)` (call 59) gives the last
  download's status and headers, `"<status>\r\n"` then `"name: value\r\n"`
  lines, names lowercased, up to the new `DSN_RESPONSE_HEAD_MAX` (2048);
  after a `dsn_net_request` or a `dsn_fetch_to_sd` it is
  `DSN_ERR_UNAVAILABLE` (both are unchanged). A host hands the answer to a
  `ResponseHead`, the binding's, which owns the text (made at an app's first
  download, so an app that never asks pays nothing).
- `dessen::runDownload` (`freeink/DessenDownload.h`): the download itself,
  for any FreeInk firmware, over the FreeInk SDK's SecureNet
  (`fetchResumable`, `SecureHttpClient`): a GET resumed with Range requests,
  a POST in one attempt, the body staged in `<dest>.part` and put in place
  only when whole, the app's headers kept to the URL it named, its
  `User-Agent` replacing the firmware's, and the answer handed to the
  `ResponseHead`. A firmware lends a `DownloadPort`: its storage, a hook
  around the transfer, its User-Agent, timeout and trust, and its download
  screen through `progress`; it calls `runDownload` from `downloadStart`'s
  work. Built only where SecureNet is (`library.json` lists it); `make
  test` runs it over SecureNet's own scripted transport
  (`freeink/test_download.cpp`). The desktop answers from a fixture's
  `.headers` and `.require` files; `apps/nettest.c` and `apps/asynctest.c`
  check the calls in `make test`.
- `dsn_image_draw(path, x, y, max_w, max_h, flags)` (call 29): a JPEG or PNG from the card (up to 2048 x 3072), decoded
  in the host's memory, fitted to the box keeping its shape, dithered to 1
  bit and drawn straight into the frame, at the box's top-left or centred in
  it (`DSN_IMAGE_CENTER`), its white painted white (`DSN_IMAGE_TRANSPARENT`:
  only its ink), cut as a `dsn_bitmap` is. The pixels never enter the app's
  memory. It returns `w << 16 | h`, 0 for a box nothing of which shows
  (nothing read), or `DSN_ERR_IO`, the new `DSN_ERR_FORMAT` (-6),
  `DSN_ERR_NO_MEMORY` (-7) or `DSN_ERR_INVALID`; `DSN_IMAGE_BOX_MAX` (2048)
  bounds the box. `Services` gains `imagePixels`; a host keeps the last
  picture for the same path, box and file. The desktop decodes with
  stb_image v2.34 (MIT or public domain, `host/stb_image.h`) in
  `host/Image.cpp`, then scales and dithers as the firmware's converters do,
  so screen tests show a device's picture; dsn compiles `host/Image.cpp` too.
  `apps/imagedraw.c` checks it in `make test`, and test_freeink the pixels.
- `dsn_fetch_to_sd` can be cancelled by the reader (Back, or leaving the
  app). A cancelled download returns the new `DSN_ERR_CANCELLED` (-8) and
  keeps no file.
- A panicking app says why. `dsn_panic(text)` (call 6) ends the app with the
  new `DSN_EXIT_PANIC` (112) and leaves the host its text: the binding keeps
  the first `DSN_PANIC_TEXT_MAX` (256) bytes, printable and never cut inside
  a UTF-8 character, as `FreeInkHost::panicMessage()`; the runner prints
  `app panicked: <text>` on stderr (`Session::error()`, so dsn shows it
  too), the firmware logs it. The Rust SDK's panic handler calls it. By
  default it reports only the size of an allocation `heap!` could not make
  (`out of memory: 1024 bytes`), about 290 bytes in an app that can panic
  and none in one that cannot; `--cfg dessen_panic_message` (and a debug
  build) adds the message and where, `<message> at <file>:<line>:<column>`,
  at the cost of `core::fmt` and every panic's location (about 7 KB in a
  large app). `PANIC_EXIT_CODE` is `DSN_EXIT_PANIC`, still 112.
  `sdk/rust/examples/panic_rs.rs` checks both builds in `make test`.
- The binding is about 16.9 KB on an ESP32-C3 (`make size`; 14.2 KB before
  these calls, 14.9 KB before the HTTP headers).
- The VM decodes the compressed (RV32C) instructions: it runs rv32imc and
  rv32im apps alike. Each 16-bit instruction is expanded to the 32-bit one it
  stands for and runs through the same execute path; reserved, F/D and
  `c.ebreak` encodings trap as illegal instructions. The VM is about 2.4 KB on
  an ESP32-C3 (1.4 KB before). An embedder builds it with `-DDVM_RVC=0` for
  the RV32IM-only VM: `dvm_run` is then the same code as before, byte for
  byte.
- Apps build as rv32imc by default (`MARCH ?= rv32imc` in the Makefile, the
  Rust SDK's docs and examples on `riscv32imc-unknown-none-elf`,
  `zig build -Dcompressed=false` for rv32im): about a quarter smaller.
  `make test` runs the whole suite twice, rv32imc into `build/` and rv32im
  into `build/rv32im/`, and so does CI; `make size` shows both VMs.
- The image header's `api_version` word has `DSN_IMAGE_RVC` (bit 31) set
  when the app uses compressed instructions: `crt0.S` sets it from
  `__riscv_compressed`, the Rust SDK from `target_feature = "c"`. A VM built
  with `DVM_RVC=0` refuses such an image at load, and so does firmware with a
  VM from before RV32C (it reads the word as an unknown API version):
  rebuild the firmware and the apps together. `DSN_API_VERSION` is unchanged.
- `dvm_check` says why `dvm_load` refuses an image (`DVM_LOAD_INVALID`,
  `DVM_LOAD_VERSION`, `DVM_LOAD_RVC`), and the desktop runner names it.
