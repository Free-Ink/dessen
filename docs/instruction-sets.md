# RV32IM and RV32IMC

Both are supported. A firmware picks which VM it ships, and an app picks how it
is compiled. The image header says which an app is, so a mismatch is refused at
load with a clear error, never run wrongly.

**The firmware: which VM to compile in.**

| VM | Flash (ESP32-C3, `-Os`) | Runs | How |
|---|---|---|---|
| Without compressed instructions (default) | 1,320 B | rv32im apps only; refuses an rv32imc one at load (`DVM_LOAD_RVC`) | nothing to set |
| With (`DVM_RVC=1`) | 2,060 B | rv32imc and rv32im apps | `-DDVM_RVC=1` in the build flags (PlatformIO: `build_flags`) |

**The app: which instruction set to compile for.**

| App | Size | Runs on | How |
|---|---|---|---|
| rv32im (default) | the full 32-bit encoding | every dessen VM | C: default; Rust: `riscv32im-unknown-none-elf` (dsn's default); Zig: default |
| rv32imc | 14–28% smaller code than rv32im, about 21% typical across this repository's apps | a VM built with `DVM_RVC=1` | C: `make MARCH=rv32imc`; Rust: `riscv32imc-unknown-none-elf` (`[build] target` in the app's `.cargo/config.toml`); Zig: `zig build -Dcompressed=true` |

**Why the default is uncompressed.** The interpreter's flash cost is part of
every firmware that carries dessen, so the default keeps it inside its 1.3 KB.
Compressed instructions save app memory instead: an app's code is loaded into
its 64 KB, where it competes with its heap and stack, and any app over about
5 KB saves more RAM than the VM's extra 0.7 KB of flash costs. A firmware that
wants that trade builds with `DVM_RVC=1`, and its apps build as rv32imc. Details:
[`docs/writing-apps.md`](writing-apps.md#rv32imc-and-rv32im).
