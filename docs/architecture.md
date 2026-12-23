# How dessen works

dessen runs an app, a small RISC-V binary on the reader's card, inside the reader's
firmware. This page is the map: the parts, what each one guards, what it costs, and where
the code lives. To write an app, start with [writing-apps.md](writing-apps.md) instead.

## The parts

```
app.c ──(RISC-V GCC)──▶ app.bin ──┐
                                  │  loaded from the SD card
   abi/freeink.api ──(gen_api.py)─┤
        │                         ▼
        ├─▶ sdk/*.h   (app side)  ┌─────────────────────────────┐
        └─▶ dispatch  (host side) │ firmware                    │
                                  │  ┌────────────┐   ┌────────┐│
                                  │  │ dessen VM  │──▶│ binding││──▶ FreeInk SDK
                                  │  │ (RV32IM)   │◀──│ (calls)││    (draw, input, …)
                                  │  └────────────┘   └────────┘│
                                  └─────────────────────────────┘
```

- **The VM** ([`vm/`](../vm)) is a portable RV32IM interpreter. It bounds-checks
  every memory access, so an app can never reach outside its own block. An
  embedder can also build it with the compressed (C) instructions
  (`-DDVM_RVC=1`): it then runs rv32imc apps (about a quarter smaller) as well.
  Without them, the default, it refuses an rv32imc app at load.
- **The call list** ([`abi/freeink.api`](../abi/freeink.api)) is the single source
  of truth. [`tools/gen_api.py`](../tools/gen_api.py) turns it into both the
  app-side wrappers and the firmware-side dispatch, so exposing a new capability
  is one line.
- **The binding** ([`freeink/`](../freeink)) maps each call onto FreeInk SDK types,
  sanitizing every untrusted app value before it reaches the renderer.
- Apps carry their own logic; the firmware provides the device. The app API is a
  projection of the SDK, not a reimplementation.

Flash cost on an ESP32-C3, with the firmware's own flags: 1,320 B interpreter
(2,060 B with `-DDVM_RVC=1`) + 8,268 B binding ≈ **9.6 KB** (`make size`).
Most of the binding is the capability set (storage, crypto, network, board
sensors, text input), and drawing is a small fraction of it. The crypto, network
and storage *work* is not in that number. It reuses firmware code that is already
there. Zero when the firmware build doesn't enable it.

## Repository layout

```
vm/            the RV32IM/RV32IMC interpreter
sdk/           what an app links: dessen.h, generated headers, crt0.S, app.ld
abi/freeink.api  the call list (source of truth); gen_api.py generates from it
freeink/       the host binding onto FreeInk SDK types
apps/          demo + test apps (.c) and their menu manifests (.json)
host/          desktop runner + a recording draw target for tests
tools/         gen_api.py (codegen), sync_check.py (SDK drift report)
docs/          the guides: writing apps, how it works, building, drawing icons
AGENTS.md      guide for building apps / capabilities with an AI assistant
```

The firmware side (the activity that runs an app, the plugin-menu hook) lives in
the CrossPoint repo, behind `-DCROSSPOINT_DESSEN_APPS`.

## Beyond e-paper

The e-paper reader is the first binding. It is not the whole project. Take it
away and what is left is reusable: a ~1.3 KB sandboxed RISC-V interpreter plus a
generator that turns one `.api` file into both the app-side wrappers and the
firmware-side sanitizing dispatch. The VM is portable C with no dependency but
`memcpy`. Only [`freeink/`](../freeink) is device-specific.

So the same pattern fits any constrained device that wants to run untrusted
third-party apps without reflashing. A smartwatch running faces and widgets. A
mechanical keyboard loading macros instead of recompiling firmware. A synth or
pedal running user patches against an audio buffer. A home-automation hub running
local rules. A handheld running tiny games. Each new target is its own `.api`
plus a binding onto its hardware, and the core, the sandbox, and the codegen stay
the same.

The tradeoff carries over too. An app is a compiled binary, so you need a
compiler rather than a text file you edit on the device. A host-side authoring
tool is what closes that gap.

## More

- [instruction-sets.md](instruction-sets.md): RV32IM and RV32IMC, for the firmware and for an app.
- [alternatives.md](alternatives.md): the engines we measured before choosing this design.
- [building.md](building.md): building, testing and running dessen itself.
