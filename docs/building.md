# Building and testing dessen

This page is for working on dessen itself: the interpreter, the FreeInk binding, the
SDK and the sample apps. To write an app, you don't need any of it. Install
[dsn](https://github.com/Free-Ink/dessen-cli) and follow [writing-apps.md](writing-apps.md).

## What you need

- **A RISC-V GCC.** PlatformIO's `toolchain-riscv32-esp` works. The Makefile expects it
  at `~/.platformio/tools/toolchain-riscv32-esp/`.
- **A C++17 host compiler**, for the desktop runner and the binding's tests.
- **A [`freeink-sdk`](https://github.com/Free-Ink/freeink-sdk) checkout beside this
  repository**, at the commit in [`abi/.freeink-sync`](../abi/.freeink-sync). Elsewhere:
  `make FREEINK_SDK=/path/to/freeink-sdk test`.
- **Optional:**
  - Rust, with the `riscv32im-unknown-none-elf` and `riscv32imc-unknown-none-elf` targets, for the Rust apps (`make test RUST=no` skips them);
  - Zig, for the Zig apps;
  - Python 3, for the code generator.

## Build and test

```sh
make test              # generate, build the VM and the C and Rust apps, run the suite
                       # for rv32im on a DVM_RVC=0 VM, and for rv32imc on the default one
make test RUST=no      # C only, without Rust
make lint              # rustfmt --check and clippy -D warnings on the Rust (CI runs it)
make fmt               # cargo fmt the Rust SDK and the Rust apps
make size              # the ESP32-C3 flash cost of the VM (with and without RV32C) and the binding
zig build              # the Zig apps; zig build run -Dapp=hello runs one
```

`make test` is what CI runs, on every pull request and every push to `master`. Run it
after any change.

## Run an app on the desktop

```sh
build/dessen build/dice.bin
```

- **Keys** stand for the reader's events:

  | Key | Event |
  |---|---|
  | `c` | Confirm |
  | `b` | Back |
  | `p` | Previous |
  | `n` | Next |
  | `C` | a held Confirm |
- **Environment variables** pick the board:
  - `DESSEN_BOARD=touch|buttons|both`: the inputs it has;
  - `DESSEN_PSRAM=1`: PSRAM;
  - `DESSEN_SCREEN=480x800`: the screen size;
  - `DESSEN_MANIFEST`: the manifest whose `requires` the runner checks.

  An app the board cannot drive ends with exit code 103 (`DSN_EXIT_NEEDS`).
- **Where the desktop draws differently** from a reader: [renderer-differences.md](renderer-differences.md).

`build/dessen --version` prints the runner version that screen-test goldens record
(`host/Version.h`).

## The sample apps

| App | What it shows |
|---|---|
| [`hello`](../apps/hello.c) | The minimum: draw, refresh, wait for a key |
| [`dice`](../apps/dice.c) | A polyhedral dice roller (d4 to d100), touch and keys, hardware random |
| [`lightsout`](../apps/lightsout.c) | A grid puzzle for touch and keys, with generated solvable levels |
| [`sudoku`](../apps/sudoku.c) | Puzzle generation on the reader, with a unique solution |
| [`minimal`](../apps/minimal.c), [`home`](../apps/home.c) | Home launchers that replace the reader's home screen, mixing built-in screens and other apps |
| [`readstats`](../apps/readstats.rs) | Reading-stats cards (a heatmap, charts) from the session log, in Rust |
| [`picture`](../apps/picture.c) | Converts a JPEG and a PNG on the reader and shows how long each took |

## Put the sample apps on a card

```sh
make sd                          # stages build/sd/plugins/<app>/ for each sample app
make MARCH=rv32imc sd            # the same, compressed (a firmware built with DVM_RVC=0 refuses them)
```

Copy a staged folder into `/plugins/` on the reader's card, enable
**Settings → Connectivity → Plugins**, and open it from **Home → Plugins**. The reader
needs a CrossPoint build with dessen support: see
[writing-apps.md](writing-apps.md#getting-it-onto-a-device).

## Changing the call list

[`abi/freeink.api`](../abi/freeink.api) is the single source of truth for the calls.
`python3 tools/gen_api.py` (or `make test`) generates the C, Rust and Zig wrappers and the
firmware's dispatch from it. Never edit the generated files.

The recipe for a new call, and the rules every call follows (every value from an app is
untrusted), are in [AGENTS.md](../AGENTS.md). `make sync` reports what the FreeInk SDK
offers that dessen doesn't expose yet.
