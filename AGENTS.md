# dessen — agent guide

This file orients an AI assistant (Claude Code or similar) working in this repo.
If a human asked you to "help me build a dessen app" or "add a capability,"
start here. Read [`docs/writing-apps.md`](docs/writing-apps.md) for the full
human-facing guide; this file is the working checklist and the rules you must
not break.

## What this repo is

A sandboxed app runtime for CrossPoint / FreeInk e-paper readers. An app is a
small RV32IM (or RV32IMC) binary run by a ~1.3 KB interpreter **inside** the firmware — not
flashed, not a browser script. Apps draw through the FreeInk SDK and reach the
device only through system calls.

```
vm/            the interpreter (dessen_vm.c/.h) — portable C, no deps but memcpy
sdk/           what an app links: dessen.h, generated headers, crt0.S, app.ld
abi/freeink.api  THE SINGLE SOURCE OF TRUTH for the call list
tools/gen_api.py generates sdk/dessen_calls.h, sdk/dessen_sysnums.h,
                 freeink/dessen_dispatch.inc, and the Rust/Zig app wrappers
                 (sdk/dessen.rs, sdk/dessen.zig) from the .api file
freeink/       the host binding: maps calls onto freeink::ui types (FreeInkHost)
apps/          example + test apps (.c) with menu manifests (.json)
host/          desktop runner (main.cpp) + TraceTarget for printing/asserting;
               Session, Png, Input, Describe: what dsn compiles in as well
```

Two repositories sit beside this one. The **Dessen CLI** (dessen-cli) has
`dsn`, which makes, builds, tests and runs apps: it compiles this
repository's VM, binding and runner (`host/Session.cpp` and the files it
needs) into itself to run the screen tests, plus the GitHub Action an app
repository's CI uses and an app template. **dessen-apps** has the xpui apps,
tested with it.

The firmware side (the activity that runs an app, the plugin-menu hook) lives in
the **crosspoint-reader** repo on branch `feat/dessen-apps`, behind
`-DCROSSPOINT_DESSEN_APPS`. It is not in this repo.

## Golden rules

1. **The ABI is pre-release.** There are no users yet. Renumber, rename, and
   reshape calls freely. Do **not** bump `DSN_API_VERSION` or add backward-compat
   handling until the user says apps are published. Just rebuild and note that
   firmware + apps must be rebuilt together. (Once released, `abi/freeink.api`
   numbers become append-only.)
2. **Every value from an app is untrusted.** A call's host statement must clip
   rectangles (`clip`, or `shape` for a shape the target draws whole under the
   step's clip), place points (`place`), bounds-check buffers (`dvm_ptr` via
   the `buf`/`out` types), and range-check enums before anything reaches the
   draw target or SDK. The sandbox stops memory escapes; *you* stop a bad
   coordinate or length from corrupting a draw. Never pass a raw app integer to
   an SDK call.
3. **Generated files are generated.** Never hand-edit `sdk/dessen_calls.h`,
   `sdk/dessen_sysnums.h`, `freeink/dessen_dispatch.inc`, `sdk/dessen.rs`, or
   `sdk/dessen.zig`. Edit `abi/freeink.api` and run `python3 tools/gen_api.py`.
4. **Keep it lazy.** Match CrossPoint's "unused features cost nothing" rule. The
   interpreter and binding are tiny on purpose. Add a call only when a real app
   needs it; don't speculatively mirror the whole SDK.
5. **Leave a test.** Non-trivial logic gets one runnable check (a self-checking
   app or a `test_host.cpp` assertion) wired into `make test`. An **xpui app**
   (in dessen-apps) gets screen tests for every screen and unit tests for its
   logic. Never bless a golden you have not opened, and never raise the
   tolerance to make a test pass.

## Build & test

```sh
make test     # generate, build VM + C and Rust apps, run the suite for rv32im (on a DVM_RVC=0 VM) and rv32imc  ← run this after any change
make sd       # stage build/sd/plugins/<app>/ (C and Rust apps) for an SD card
make test RUST=no   # C only, when Rust (riscv32imc/riscv32im targets) is absent
make MARCH=rv32imc sd  # apps with compressed instructions, which a DVM_RVC=0 VM refuses (default: rv32im)
make size     # ESP32-C3 flash cost of the VM (without and with RV32C) and the binding
make fmt      # cargo fmt the Rust SDK and the hand-written Rust apps (rustfmt.toml)
make lint     # rustfmt --check and clippy -D warnings on the Rust (CI runs it)
zig build     # the Zig apps with Zig alone (build.zig, also read by zls); zig build run -Dapp=hello
make FREEINK_SDK=/path/to/freeink-sdk test   # if the SDK isn't a sibling dir
build/dessen --version   # the runner version apps' goldens record (host/Version.h)
```

An app in a repository of its own tests its screens in CI with the Dessen
CLI's `dessen-test` action alone. What the desktop draws differently from a
device: [`docs/renderer-differences.md`](docs/renderer-differences.md).
`dsn` compiles `host/Session.cpp`, `host/Png.cpp`, `host/DesktopServices.cpp`
and `freeink/DessenFreeInk.cpp` into itself, with `-DDESSEN_DESKTOP` (the
desktop calls), through a small C interface of
its own (`native/dessen_runtime.cpp` there): changing `Session`'s interface
breaks its build, so change it in the same step.

`make test` is what CI runs (`.github/workflows/test.yml`, on every pull
request and push to master).

The RISC-V compiler is expected at `~/.platformio/tools/toolchain-riscv32-esp/`.
Note PlatformIO sometimes removes the copy under `packages/`; the Makefile uses
the stable `tools/` path.

## Recipe: build an app

1. Write `apps/<name>.c`. Study `apps/hello.c` (minimum), `apps/dice.c`
   (drawing + random), `apps/lightsout.c` / `apps/sudoku.c` (grids, touch +
   buttons). Follow the draw → refresh → `wait_event` loop; redraw only on
   change.
2. Offer **both** a touch path and a button path so the app works on every
   board: CONFIRM/BACK activate, PREV/NEXT (up/down keys) move a selection,
   swipes (`SWIPE_UP/DOWN/…`) page, taps/long-press carry `DSN_EV_X/Y`. Boards
   with keys *and* touch deliver all of them, distinctly.
3. Build every screen to the **screen standards** below (bar, content, line; a
   back arrow on every pushed screen; one primary button).
   Draw to `dsn_screen_width/height()` (the safe area); never hardcode a panel
   size. Use the firmware fonts (`DSN_FONT_*`), not your own glyphs, unless you
   deliberately want bitmap digits (see `dice.c`). Follow the layout rules in
   [`docs/writing-apps.md`](docs/writing-apps.md#laying-out-a-screen) — above all,
   **size every text box with `dsn_line_height()`**: a box shorter than the font's
   line height draws *nothing* (the #1 "blank UI" bug), and it only shows up on a
   real device, since the desktop test font is tiny.
4. Remember the limits: 64 KB fixed memory, no libc, no `malloc`, no 64-bit
   divide helper unless you add one. Hand-write small helpers like the examples.
   Use the SDK's [app-side layer](docs/writing-apps.md#the-app-side-layer)
   (requests, the app's own files and a bounded cache, `require`) before raw calls; it is app
   code, so it grows there, never in `abi/freeink.api`.
5. Add `<name>` to `APPS` (and `SD_APPS` if it should launch on a device) in the
   `Makefile`; add `apps/<name>.json` with `title` + `description`. Add
   `"requires": ["touch"]` (or `["buttons"]`, `["psram"]`) only if the app is
   unusable without it; an app with both paths needs no `requires`.
6. `build/dessen build/<name>.bin` to run on the desktop (`c/b/p/n` = events;
   `DESSEN_BOARD=touch|buttons|both` picks the board, `DESSEN_PSRAM=1` gives it
   PSRAM, `DESSEN_MANIFEST` the manifest it checks; exit 103 (`DSN_EXIT_NEEDS`) = the board cannot
   drive the app).
7. Add a check and run `make test`.

## xpui apps

The xpui apps (Rust, on the xpui framework: the launchers, the Rust
versions of the C apps and more) live in the [dessen-apps](https://github.com/Free-Ink/dessen-apps)
repository, with their screen tests (`dsn test`, from the Dessen CLI, on
this repository's runner compiled into dsn) and unit tests. Its
`AGENTS.md` has the recipe for testing one. A change here that moves what the
runner draws or reports shows up in their goldens: run `make test` there too.

## Recipe: add a capability (one new call)

When an app needs something FreeInk/CrossPoint can do but no call exposes:

1. Pick the next free number in [`abi/freeink.api`](abi/freeink.api) (append;
   group by range: core 0–15, DrawTarget 16–31, leave room for UI/storage/net
   blocks later).
2. Add one line:
   `N name(type arg, ...) [-> i32|u32] : <host C++ statement>`
   - Types: `i32 u32` (one register each); `i16 u16 u8` (packed, neighbours
     share a register); `str` (NUL-terminated host copy); `buf` (read-only
     bytes); `out` (bytes the host writes back). Max 7 registers per call.
   - The statement sees args as locals plus `target`, `screen` (a `View` =
     safe-area size+origin), `self` (the `FreeInkHost`), and `vm`. Set `result`
     to return.
   - **Sanitize**: `clip(x,y,w,h,screen)` for rects, `shape(self,x,y,w,h,screen)`
     for a shape drawn whole under the clip, `place(self,screen,points,xy,n)` for
     points, range-check every enum/flag, and reject (`result = -1`) rather than
     trust. Look at calls 17–25 for the pattern.
   - A call only the desktop runner has (a test aid) is marked `[desktop]`
     before the `:`; its case is compiled only with `DESSEN_DESKTOP`, so a
     firmware carries no code for it and answers -1.
3. If the SDK side needs a helper (like `drawText`/`drawBitmap`/`writeDeviceInfo`),
   add it to the anonymous namespace in `freeink/DessenFreeInk.cpp`.
4. Add matching constants to `sdk/dessen_abi.h` if the call takes enums/flags.
5. `python3 tools/gen_api.py` (or just `make test`, which runs it).
6. Use it from a test app and assert on it in `freeink/test_host.cpp` via the
   recording `TraceTarget`.
7. The firmware side needs no change for a new drawing call — it already passes
   its `DrawTarget`. A capability backed by a *service* (frontlight, files,
   network) is different: it needs firmware wiring and, for anything that
   blocks (TLS, large reads), a "call-in-progress / resume" state that does not
   exist yet. Flag that to the user before starting — don't invent a blocking
   call inside the render task.

## Screen standards

Every screen you build follows these. The full version, with the reasons and a
checklist, is [`docs/writing-apps.md`](docs/writing-apps.md#screen-standards);
the xpui apps in [dessen-apps](https://github.com/Free-Ink/dessen-apps) follow
them.

1. **Bar, content, line.** A bar across the top (one line of body text + 16 px
   high), the content, and one line under it; all inside one margin. No host
   title band when the bar says where you are.
2. **The bar says where you are and what you can do.** Root screen: a bold
   label and detail on the left. Pushed screen: a **back arrow** (three 3 px
   strokes) and its title; an app that draws its own bar hands the arrow's
   tap rect to `dsn_back_button`, so a tap on it is Back. Every screen has a rule
   under the bar, unless the screen has a reason to go without it.
   Both start 8 px from the top; xpui's `NavigationScreen` draws this bar, its
   arrow and its `toolbar`. Actions on the right as small icon buttons
   (`BarButton`), at most three, `?` last; an action that needs a word is a
   button in the body.
3. **Navigation is a stack.** A second page is a pushed screen
   (`xpui::present`), never a flag that swaps a body. Its back arrow pops it
   (`xpui::dismiss`) and so does the system Back. Never "tap anywhere to
   go back".
4. **One primary button.** Solid ink capsule for the screen's one next step,
   outlined for everything else. Ask before destroying work, with the host's
   dialog, and only when there is work to lose.
5. **Tap targets are at least the bar's height**, 8 px apart.
6. **Words.** Firmware fonts; Title Case for titles, headings, buttons and
   dialog choices (`Next Shelf`), sentence case for sentences; a one-line
   label is at most about 36 characters;
   the line under the content says the most useful next thing for the current
   state, not the rules. Rules go on a help screen behind `?`.
7. **State is shown on the thing itself** (outlined = to do, solid = done,
   grey = wrong, a badge on what breaks a rule), not described in a sentence.
8. **Everything is measured** from the screen size and `dsn_line_height`;
   it must hold in portrait and landscape from 480 px to 1448 px (the screen
   tests check every size; goldens are at 480×800).
9. **E-paper.** Redraw only on change; the same state draws the same picture;
   no animation.
10. **Look at it.** Check each screen in the simulator before calling it done,
    and leave a screen-test walk for every screen (dessen-apps' `AGENTS.md`).
    Game graphics follow [`docs/drawing-icons.md`](docs/drawing-icons.md).

## When NOT to proceed without asking

- Exposing **network, filesystem, or Bluetooth** — these need a firmware-side
  async mechanism and a permission model that aren't built yet.
- Anything that would let an app read outside its block or call an SDK method
  with an unchecked app value.
- Raising the 64 KB memory cap (fine on PSRAM boards, needs a per-app size
  mechanism and a board-aware cap).
- Touching the crosspoint-reader repo — that's a separate branch and build; say
  so and keep changes there isolated.

## Useful references

- [`docs/writing-apps.md`](docs/writing-apps.md) — the human guide, API table,
  constraints.
- [`docs/drawing-icons.md`](docs/drawing-icons.md) — how to draw e-paper
  graphics for a mini-game in code: pieces, boards and state marks that are
  legible, cheap to draw and kind to the panel. Read it before drawing any.
- `abi/freeink.api` — the whole call list, with the format spec at the top.
- `freeink/DessenFreeInk.cpp` — the sanitizers (`clip`, `shape`, `place`, `guestStr`,
  `drawText`, `drawBitmap`) every call relies on.
- FreeInk SDK: `freeink-sdk/libs/ui/FreeInkUI/include/` — `DrawTarget`,
  `DeviceContext`, `TextStyle`, the component library you're projecting from.

## Staying in sync with the FreeInk SDK

`make sync` reports FreeInk surface dessen does not yet expose, and whether the
SDK commit moved since the last review. It is a **report, not a generator** —
exposing a method still means writing the sanitized call by hand (rule 2), so
this cannot be fully automated. What it gives you:

- **New un-exposed methods** on a tracked SDK class (currently `DrawTarget`) —
  candidates to wrap via the recipe above.
- **Stale calls** — a `.api` statement calling a method the SDK renamed or
  removed, which would break the build.
- **Pin drift** — the SDK commit changed since `abi/.freeink-sync`.

Deliberately-skipped methods go in `abi/.sync-ignore` (with a reason) so the
report stays quiet until something genuinely new appears. After reviewing new
surface, `make sync-accept` records the current SDK commit.

To run it automatically, call `make sync` from CI, or add it to the firmware
repo's SDK-bump workflow — a submodule update to freeink-sdk is exactly when new
components appear. Wiring a local git hook is left to the user (don't install
one without asking). Widen coverage by adding classes to `SURFACES` in
`tools/sync_check.py` (e.g. a frontlight or storage manager once those are
exposed).
