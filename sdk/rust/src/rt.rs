// The Rust counterpart of sdk/crt0.S: the 16-byte image header at address 0,
// then `_start`, which calls the app's `main` and exits with its result. The
// header values come from sdk/dessen_abi.h through build.rs; `__mem_size` from
// the link script.

use crate::{
    DSN_API_VERSION, DSN_EXIT_PANIC, DSN_IMAGE_RVC, DSN_MAGIC, DSN_SYS_EXIT, dsn_exit,
    dsn_fs_app_dir, dsn_fs_write, dsn_panic,
};

/// The header's `api_version` word: `DSN_API_VERSION`, with `DSN_IMAGE_RVC`
/// set when the app is built with compressed instructions
/// (`riscv32imc-unknown-none-elf`), so a VM without them refuses it at load.
const HEADER_VERSION: u32 = DSN_API_VERSION as u32
    | if cfg!(target_feature = "c") {
        DSN_IMAGE_RVC
    } else {
        0
    };

core::arch::global_asm!(
    // Pushed sections, so no later `global_asm!` lands in either.
    ".pushsection .header, \"a\"",
    ".word {magic}",
    ".word __mem_size",
    ".word _start",
    ".word {version}",
    ".popsection",
    ".pushsection .text._start, \"ax\"",
    ".globl _start",
    "_start:", // the host sets sp to the top of guest memory
    "    call main",
    "    li a7, {exit}", // exit(main's return value)
    "    ecall",
    ".popsection",
    magic = const DSN_MAGIC,
    version = const HEADER_VERSION,
    exit = const DSN_SYS_EXIT,
);

/// Ends the app with `DSN_EXIT_PANIC` (112), so a panic is told apart from a
/// fault (101, 102) and from the app's own codes, leaving why in `crash_report.txt` in the
/// app's own folder (`fs_app_dir`), where a device keeps it, and handing it to
/// `dsn_panic`, a desktop call: the runner prints it and `dsn test` shows it
/// with the walk (a device has no such call).
///
/// What it says costs bytes in every app that can panic, so by default it is
/// only what costs next to nothing: the size of an allocation the heap could
/// not make (`out of memory: 1024 bytes`). Built with
/// `--cfg dessen_panic_message` (or in a debug build) it is the whole message
/// and where (`index out of bounds: the len is 3 but the index is 5 at
/// src/main.rs:12:5`), which brings in `core::fmt` and keeps every panic's
/// file name and line.
#[panic_handler]
fn panic(info: &core::panic::PanicInfo) -> ! {
    report(info);
    // dsn_panic ends the app on the desktop; a device answers -1: exit then.
    dsn_exit(DSN_EXIT_PANIC);
    loop {} // exit never returns; the loop only satisfies `!`
}

/// Hands the host the panic's message and place, or only the size of a
/// failed allocation, as [`panic`]'s docs say: one text, formatted here, so
/// the host only keeps it.
fn report(#[allow(unused_variables)] info: &core::panic::PanicInfo) {
    #[cfg(feature = "heap")]
    if let Some(size) = crate::heap::failed_size() {
        // The allocator's panic: its place is inside `alloc`, of no use.
        out_of_memory(size);
        return;
    }
    #[cfg(any(debug_assertions, dessen_panic_message))]
    {
        use core::sync::atomic::{AtomicBool, Ordering};
        // A message whose formatting panics comes back here: say nothing then.
        static FORMATTING: AtomicBool = AtomicBool::new(false);
        if !FORMATTING.load(Ordering::Relaxed) {
            FORMATTING.store(true, Ordering::Relaxed);
            let mut text = Text::new();
            let _ = core::fmt::write(&mut text, format_args!("{}", info.message()));
            if let Some(place) = info.location() {
                let _ = core::fmt::write(
                    &mut text,
                    format_args!(" at {}:{}:{}", place.file(), place.line(), place.column()),
                );
            }
            say(text.bytes());
            return;
        }
    }
    say(b"");
}

/// Writes `text` to `crash_report.txt` in the app's own folder, then hands it to
/// `dsn_panic`. Nothing here can panic: it runs inside the panic handler.
fn say(text: &[u8]) {
    const NAME: &[u8] = b"/crash_report.txt";
    let mut path = [0u8; 256];
    if let Ok(len) = usize::try_from(dsn_fs_app_dir(&mut path))
        && let Some(slot) = path.get_mut(len..len + NAME.len())
    {
        slot.copy_from_slice(NAME);
        if let Some(whole) = path.get(..len + NAME.len()) {
            dsn_fs_write(whole, text);
        }
    }
    dsn_panic(text);
}

/// Reports `out of memory: <size> bytes`, the text written from its end, so
/// no step can index past it (nothing here may panic).
#[cfg(feature = "heap")]
fn out_of_memory(size: usize) {
    let mut text = *b"out of memory: 4294967295 bytes";
    let mut end = text.len() - b" bytes".len();
    let mut rest = size;
    loop {
        end -= 1;
        if let Some(slot) = text.get_mut(end) {
            *slot = b'0' + (rest % 10) as u8;
        }
        rest /= 10;
        if rest == 0 {
            break;
        }
    }
    // The prefix, moved up against the digits.
    let prefix = b"out of memory: ";
    let start = end - prefix.len();
    if let Some(head) = text.get_mut(start..end) {
        head.copy_from_slice(prefix);
    }
    say(text.get(start..).unwrap_or_default());
}

/// The panic's text, cut at the `DSN_PANIC_TEXT_MAX` bytes the host keeps.
/// Nothing in it can panic: it runs inside the panic handler.
#[cfg(any(debug_assertions, dessen_panic_message))]
struct Text {
    bytes: [u8; crate::DSN_PANIC_TEXT_MAX as usize],
    used: usize,
}

#[cfg(any(debug_assertions, dessen_panic_message))]
impl Text {
    const fn new() -> Text {
        Text {
            bytes: [0; crate::DSN_PANIC_TEXT_MAX as usize],
            used: 0,
        }
    }

    fn bytes(&self) -> &[u8] {
        self.bytes.get(..self.used).unwrap_or_default()
    }

    fn push(&mut self, part: &[u8]) {
        for &byte in part {
            if let Some(slot) = self.bytes.get_mut(self.used) {
                *slot = byte;
                self.used += 1;
            }
        }
    }
}

#[cfg(any(debug_assertions, dessen_panic_message))]
impl core::fmt::Write for Text {
    fn write_str(&mut self, part: &str) -> core::fmt::Result {
        self.push(part.as_bytes());
        Ok(())
    }
}

/// Sets the stack the app asks for, in bytes, where [`heap!`](crate::heap!)
/// sets its heap: `dessen::stack!(4 * 1024)`.
///
/// The image header then asks for code, data and heap plus this much stack,
/// and no more. A stack that runs out writes over the heap below it, with no
/// fault to say so, so size it from the deepest measured use with room to
/// spare. Without it the link's `APP_STACK` (or all of `APP_MEM`) is used.
#[macro_export]
macro_rules! stack {
    ($bytes:expr) => {
        // An absolute symbol the link script reads: see sdk/app.ld.
        core::arch::global_asm!(
            ".globl __app_stack",
            ".set __app_stack, {bytes}",
            bytes = const $bytes,
        );
    };
}

/// Makes `run` the app's entry point: `dessen::main!(run);`, with
/// `fn run() -> i32`. What it returns is the app's exit code.
///
/// The image's `_start` calls a function named `main`; this writes that
/// function, so an app needs no `#[unsafe(no_mangle)]` and no `extern "C"` of
/// its own, and can `#![forbid(unsafe_code)]`.
#[macro_export]
macro_rules! main {
    ($run:path) => {
        // `_start` (sdk/rust/src/rt.rs) calls `main` by name.
        #[unsafe(no_mangle)]
        extern "C" fn main() -> i32 {
            $run()
        }
    };
}
