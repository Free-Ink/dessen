# RV32IM and RV32IMC

Both are supported. A firmware picks which VM it ships, and an app picks how it
is compiled. The image header says which an app is, so a mismatch is refused at
load with a clear error, never run wrongly.

**The firmware: which VM to compile in.**

| VM | Flash (ESP32-C3, `-Os`) | Runs | How |
|---|---|---|---|
| With compressed instructions (default) | 1,976 B | rv32imc and rv32im apps | nothing to set |
| Without (`DVM_RVC=0`) | 1,266 B | rv32im apps only; refuses an rv32imc one at load (`DVM_LOAD_RVC`) | `-DDVM_RVC=0` in the build flags (PlatformIO: `build_flags`) |

**The app: which instruction set to compile for.**

| App | Size | Runs on | How |
|---|---|---|---|
| rv32im (default) | the full 32-bit encoding | every dessen VM | C: default; Rust: `riscv32im-unknown-none-elf` (dsn's default); Zig: default |
| rv32imc | 14–28% smaller code than rv32im, about 21% typical across this repository's apps | every VM not built with `DVM_RVC=0` | C: `make MARCH=rv32imc`; Rust: `riscv32imc-unknown-none-elf` (`[build] target` in the app's `.cargo/config.toml`); Zig: `zig build -Dcompressed=true` |

**Why the VM runs both by default.** An app cannot choose its reader's
firmware, so an rv32imc build is only of use when readers can be expected to
run it. It matters most without PSRAM: the code is loaded into the app's 64 KB,
where it competes with its heap and stack, and what an app leaves of the
reader's memory is what Wi-Fi and TLS have to work with. The 0.7 KB of flash
saves about a fifth of every such app's code in RAM. A firmware that has no
flash to spare builds with `DVM_RVC=0`.

**Why apps are still rv32im by default.** Firmware released before this
refuses rv32imc, and rv32im runs everywhere. Details:
[`docs/writing-apps.md`](writing-apps.md#rv32imc-and-rv32im).
