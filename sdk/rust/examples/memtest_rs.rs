// Exhaustive check of the SDK's memcpy, memmove and memset (src/mem.rs), run
// on the VM by `make rust-sdk` after selftest_rs: every source and destination
// alignment pair, lengths 0 to 64, memmove at every distance from -12 to 12
// and at +-80 to 83, memset with fill values past a byte and below zero, and
// each function's return value. Called by name, as compiled code calls them,
// so this one example needs `unsafe`; the bytes around each copy are checked
// untouched. Exits 0 on success, or the number of the first check that failed.
// About 195 million VM instructions, half a second on the desktop runner.
#![no_std]
#![no_main]

use core::ffi::c_void;
use core::hint::black_box;

// The C prototypes, as the compiler expects them.
unsafe extern "C" {
    fn memcpy(dst: *mut c_void, src: *const c_void, len: usize) -> *mut c_void;
    fn memmove(dst: *mut c_void, src: *const c_void, len: usize) -> *mut c_void;
    fn memset(dst: *mut c_void, value: i32, len: usize) -> *mut c_void;
}

const SIZE: usize = 224;
static mut SOURCE: [u8; SIZE] = [0; SIZE];
static mut TARGET: [u8; SIZE] = [0; SIZE];

/// The source's pattern, distinct at every offset in reach of a copy.
fn pattern(index: usize) -> u8 {
    (index.wrapping_mul(37) ^ 0x5a).wrapping_add(index >> 3) as u8
}

/// The destination's pattern, different from the source's.
fn other(index: usize) -> u8 {
    (index.wrapping_mul(11) ^ 0xc3) as u8
}

fn fill(buffer: *mut u8, with: fn(usize) -> u8) {
    for index in 0..SIZE {
        // Safety: `index` is inside the SIZE-byte buffer.
        unsafe { core::ptr::write_volatile(buffer.add(index), with(index)) };
    }
}

fn read(buffer: *const u8, index: usize) -> u8 {
    // Safety: every caller's `index` is under SIZE.
    unsafe { core::ptr::read_volatile(buffer.add(index)) }
}

fn run() -> i32 {
    let source = &raw mut SOURCE as *mut u8;
    let target = &raw mut TARGET as *mut u8;
    let mut cases: u32 = 0;
    // memcpy: offsets 16..24 both sides (every alignment pair, twice).
    for from in 16..24usize {
        for to in 16..24usize {
            for len in 0..=64usize {
                fill(source, pattern);
                fill(target, other);
                // Safety: both ranges end inside their buffers (24 + 64 < SIZE).
                let returned = unsafe {
                    memcpy(
                        black_box(target.add(to).cast()),
                        black_box(source.add(from).cast()),
                        black_box(len),
                    )
                };
                if returned.cast() != target.wrapping_add(to) {
                    return 11;
                }
                for index in 0..SIZE {
                    let want = match index >= to && index < to + len {
                        true => pattern(index - to + from),
                        false => other(index),
                    };
                    if read(target, index) != want {
                        return 12;
                    }
                    if read(source, index) != pattern(index) {
                        return 13;
                    }
                }
                cases += 1;
            }
        }
    }
    // memmove inside one buffer: from 88..96, to = from + distance.
    let mut distances = [0isize; 33];
    for (slot, distance) in distances.iter_mut().zip(-12..=12) {
        *slot = distance;
    }
    for step in 0..4 {
        distances[25 + step] = 80 + step as isize;
        distances[29 + step] = -(80 + step as isize);
    }
    for start in 0..8usize {
        for &distance in distances.iter() {
            for len in 0..=64usize {
                let from = 88 + start;
                let to = (from as isize + distance) as usize;
                fill(source, pattern);
                // Safety: 88 - 83 >= 0 and 95 + 83 + 64 < SIZE.
                let returned = unsafe {
                    memmove(
                        black_box(source.add(to).cast()),
                        black_box(source.add(from).cast()),
                        black_box(len),
                    )
                };
                if returned.cast() != source.wrapping_add(to) {
                    return 21;
                }
                for index in 0..SIZE {
                    let want = match index >= to && index < to + len {
                        true => pattern(index - to + from),
                        false => pattern(index),
                    };
                    if read(source, index) != want {
                        return 22;
                    }
                }
                cases += 1;
            }
        }
    }
    // memset: offsets 16..24, lengths 0 to 100, values past a byte and negative.
    let values: [i32; 9] = [0, 0x5a, 0x7f, 0x80, 0xa5, 0xff, -1, -91, 0x1a5];
    for at in 16..24usize {
        for len in 0..=100usize {
            for &value in values.iter() {
                fill(source, pattern);
                // Safety: 23 + 100 < SIZE.
                let returned = unsafe {
                    memset(
                        black_box(source.add(at).cast()),
                        black_box(value),
                        black_box(len),
                    )
                };
                if returned.cast() != source.wrapping_add(at) {
                    return 31;
                }
                for index in 0..SIZE {
                    let want = match index >= at && index < at + len {
                        true => value as u8,
                        false => pattern(index),
                    };
                    if read(source, index) != want {
                        return 32;
                    }
                }
                cases += 1;
            }
        }
    }
    if cases != 8 * 8 * 65 + 8 * 33 * 65 + 8 * 101 * 9 {
        return 40;
    }
    0
}

dessen::main!(run);
