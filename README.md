# dessen

**Apps for your e-paper reader, without reflashing its firmware.**

[![test](https://github.com/Free-Ink/dessen/actions/workflows/test.yml/badge.svg)](https://github.com/Free-Ink/dessen/actions/workflows/test.yml)

Write a small app in C, Rust or Zig, copy it to the reader's SD card, and open it from the
menu. The reader runs it inside its own firmware: sandboxed, drawn with the reader's own
fonts, on every board, touch or buttons.

![Six dessen apps: an OPDS catalog's book and feed, reading statistics, Sudoku, a home launcher and a dice roller](docs/images/apps.png)

<sub>The OPDS Browser, reading stats, Sudoku, a home launcher and Dice. Every screen is
drawn by the reader's own renderer and fonts, from the apps' screen tests.</sub>

## Why dessen

- **An app is a file, not a firmware.** Drop it in `/plugins/` and launch it. The firmware
  stays one build, and the apps ship on their own.
- **Tiny.** The interpreter is **1.3 KB** of flash, and with its binding to the device,
  about **9.6 KB**. A firmware that doesn't enable dessen carries none of it.
- **Safe.** Every memory access is checked: an app can't reach outside its own memory,
  the flash or the radio. It sees the device only through calls the firmware offers, and
  every value it passes is checked before it reaches the screen.
- **Native.** Apps draw through the reader's own renderer and fonts, so they look like
  the reader and fit its screen, bezel included.
- **Real code.** An app is compiled RISC-V machine code, run as a chip would run it: no
  bytecode of its own, no garbage collector, no script engine.

## What an app can do

| | |
|---|---|
| **Draw** | Text in the reader's fonts, shapes, bitmaps and pictures. JPEG and PNG are converted by the reader's own cover converter |
| **Take input** | Taps, long presses, swipes and the reader's keys, as the same events on every board |
| **Keep files** | Read and write on the card. The SDK gives each app its own settings and a bounded cache |
| **Go online** | Join Wi-Fi, make HTTP and HTTPS requests with headers, and download files to the card. Back and Home stop a download |
| **Use crypto** | Hashes, RSA, secure random numbers and a key store |
| **Be the home screen** | Replace the reader's home with a launcher, open books, show recent reading |
| **React to the reader** | Firmware events (a book opened or finished, sleep), and reading statistics from the session log |

## Get started

**Write an app.** [dsn](https://github.com/Free-Ink/dessen-cli), the Dessen CLI, makes
the app, tests its screens, runs it in an emulator and installs it on your reader:

```sh
curl -fsSL https://raw.githubusercontent.com/Free-Ink/dessen-cli/main/install.sh | sh
mkdir my-app && cd my-app
dsn new        # an app with screen tests and CI, ready to change
dsn test       # its screens, drawn as the reader draws them
dsn run        # in an emulator, on a CrossPoint build with dessen
dsn install    # onto your reader's card
```

`dsn new` writes the app with [XPUI](https://github.com/XPUI-Framework/xpui-framework),
a declarative UI framework for e-paper:

```rust
impl Screen for Tally {
    type Message = Msg;

    fn body(&self) -> impl View<Msg> {
        let reset = Button::new("Reset", Msg::Reset);
        let add = Button::new("Add One", Msg::Add).style(ButtonStyle::Prominent);
        NavigationScreen::new(vstack![24;
            Text::new(join!(self.count)),
            hstack![16; reset, add],
        ])
    }

    fn update(&mut self, message: Msg) {
        self.count = match message {
            Msg::Add => self.count + 1,
            Msg::Reset => 0,
        };
    }
}
```

Or draw yourself, in plain C:

```c
#include "dessen.h"

int main(void) {
  int w = dsn_screen_width(), h = dsn_screen_height();
  dsn_clear();
  dsn_text_box(0, h / 2 - 20, w, 40, "Hello", 5, DSN_FONT_TITLE, DSN_ALIGN_CENTER, 1, 0);
  dsn_refresh();
  return dsn_wait_event();   // sleep until a tap or a key, then exit
}
```

The full guide: **[docs/writing-apps.md](docs/writing-apps.md)**.

## Readers

dessen runs on [CrossPoint](https://github.com/crosspoint-reader/crosspoint-reader), the
open firmware for e-paper readers, built on the [FreeInk SDK](https://github.com/Free-Ink/freeink-sdk).

| Reader | Chip | Input | Apps up to |
|---|---|---|---|
| Xteink X3, X4 | ESP32-C3 | keys | 64 KB |
| Xteink X4 Pro | ESP32-S3 + PSRAM | touch and keys | more, with PSRAM |
| BOOX Picco | ESP32-S3 + PSRAM | touch | more, with PSRAM |
| EEGOREAD A4 | ESP32-S3 + PSRAM | touch | more, with PSRAM |

An app says what it needs in its manifest (touch, keys or PSRAM), and a board that can't
give it says so instead of running it.

CrossPoint's dessen support is in review:
[crosspoint-reader#4559](https://github.com/crosspoint-reader/crosspoint-reader/pull/4559).

## The family

| Project | What it is |
|---|---|
| **dessen** (this repository) | The interpreter, the device binding, the C, Rust and Zig SDKs, and sample apps |
| [Dessen CLI](https://github.com/Free-Ink/dessen-cli) | `dsn`: make, check, test, measure, run and install apps |
| [XPUI](https://github.com/XPUI-Framework/xpui-framework) | A declarative UI framework for e-paper apps, with its [dessen backend](https://github.com/XPUI-Framework/xpui-backends) |
| [dessen-apps](https://github.com/Free-Ink/dessen-apps) | Apps built with XPUI, with their screen tests |

## Documentation

| | |
|---|---|
| [Writing apps](docs/writing-apps.md) | The guide: the app's shape, the API, screen standards, testing, events, boards |
| [Drawing icons](docs/drawing-icons.md) | E-paper graphics for games and tools: legible, cheap to draw, kind to the panel |
| [How it works](docs/architecture.md) | The interpreter, the call list, the binding, the flash cost and the code's layout |
| [RV32IM and RV32IMC](docs/instruction-sets.md) | Which instruction set a firmware and an app pick, and why |
| [Alternatives we evaluated](docs/alternatives.md) | Lua, QuickJS, WASM and others, measured on the same chip |
| [Building dessen](docs/building.md) | Building, testing and running dessen itself |
| [Renderer differences](docs/renderer-differences.md) | Where the desktop draws differently from a reader |
| [AGENTS.md](AGENTS.md) | For working with an AI assistant: the rules and the recipes |

## Status

**Pre-release, version 0.2.0.** The interface between apps and the firmware still
changes, so build the firmware and the apps from the same dessen version. Feedback and
apps are very welcome.

## Why "dessen"

Named after **Jason Dessen**, the physicist at the center of Blake Crouch's
*Dark Matter*. He builds a chamber, the Box, that holds a person in quantum
superposition: inside it you are every version of yourself at once, in the box
and not in the box, and nothing is real until a choice collapses it into a
single world.

A dessen app lives the same way. The `.bin` on the SD card is both an app and
not an app: inert bytes until the firmware opens the box and runs it. It
executes *inside* the firmware yet was never flashed *into* it; it is present on
the device yet separable from it; it is, at rest, a superposition of every app
the reader could become. Launching one is the observation that collapses it: of
all the versions waiting in `/plugins/`, this is the one the device is, right
now, until you leave and it returns to being just a file.

And the sandbox is the Box itself: a sealed space where an app runs in its own
world, able to see out through narrow windows (the system calls) but never to
reach out and touch the world that contains it. Whatever happens in there stays
in there. Close the lid and the device is exactly as it was.

> *"Are you happy with your life?"*, the question that opens the Box. Every app
> is a different answer.

## Contributing

Start with [docs/building.md](docs/building.md); `make test` must pass. A new capability
is one line in [`abi/freeink.api`](abi/freeink.api), and it must check every value an app
passes: [AGENTS.md](AGENTS.md) has the rules and the recipes.
