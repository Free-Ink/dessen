// Self-check for the Rust SDK, run on the VM by `make rust-sdk`: the image
// header and entry point (it runs at all), the generated constants and calls,
// the heap under `alloc` (growing and shrinking in place), and the SDK's own
// memcpy, memmove and memset (src/mem.rs). Exits 0 on success, or the number
// of the first check that failed. A panic exits with dessen::PANIC_EXIT_CODE.
#![no_std]
#![no_main]
#![forbid(unsafe_code)]

extern crate alloc;

use alloc::boxed::Box;
use alloc::string::String;
use alloc::vec::Vec;
use core::hint::black_box;
use dessen::*;

dessen::heap!(8 * 1024);

fn check(number: i32, ok: bool) -> Result<(), i32> {
    if ok { Ok(()) } else { Err(number) }
}

fn run() -> Result<(), i32> {
    // 1-2: constants come from dessen_abi.h, calls from abi/freeink.api.
    check(
        1,
        DSN_EV_CONFIRM == 1 && DSN_ERR_UNAVAILABLE == -4 && DSN_MAGIC == 0x314e_5344,
    )?;
    check(2, DSN_SHELF_RECORD_MAX == DSN_BOOK_PATH_MAX + 2 * 255 + 6)?;
    check(
        3,
        ev_type(DSN_EV_TAP as u32 | 7 << 8 | 9 << 20) == DSN_EV_TAP,
    )?;
    check(4, dsn_screen_width() > 0 && dsn_screen_height() > 0)?;

    // 5-8: the heap.
    let capacity = HEAP.capacity();
    check(5, HEAP.free_bytes() == capacity)?;
    {
        let mut values: Vec<u32> = Vec::new();
        for value in 0..500 {
            values.push(value * 3); // grows through several reallocs
        }
        let boxes: Vec<Box<[u8; 24]>> = (0..20u8).map(|fill| Box::new([fill; 24])).collect();
        let mut text = String::new();
        for _ in 0..10 {
            text.push_str("dessen ");
        }
        let tripled = |(index, &value): (usize, &u32)| value == index as u32 * 3;
        check(6, values.iter().enumerate().all(tripled))?;
        let filled =
            |(index, block): (usize, &[u8; 24])| block.iter().all(|&byte| byte == index as u8);
        let all_filled = boxes.iter().map(|block| &**block).enumerate().all(filled);
        check(7, all_filled && text.len() == 70)?;
    }
    // Everything dropped: the heap is one block again.
    check(
        8,
        HEAP.free_bytes() == capacity && HEAP.largest_free() == capacity,
    )?;

    // 9-10: realloc grows into the free space after a block and shrinks where
    // it is, so neither needs room for a second copy.
    let mut bytes: Vec<u8> = Vec::with_capacity(64);
    let start = bytes.as_ptr();
    bytes.reserve_exact(4096);
    check(9, bytes.as_ptr() == start)?;
    bytes.extend_from_slice(b"dessen");
    bytes.shrink_to_fit();
    let kept = capacity - HEAP.free_bytes();
    check(
        10,
        bytes.as_ptr() == start && kept <= 16 && bytes == b"dessen",
    )?;
    drop(bytes);

    // 11-14: memcpy, memmove both ways, and memset, from every alignment, for
    // every length up to a few words, none included. `black_box` keeps the
    // compiler from doing the copy itself.
    let mut all = true;
    for from in 0..12 {
        for to in 0..12 {
            for len in 0..40 {
                all &= copies(from, to, len);
            }
        }
    }
    check(11, all)?;
    let moves_all = |forwards: bool| {
        let mut all = true;
        for near in 0..12 {
            for gap in 0..12 {
                for len in 0..40 {
                    let (from, to) = match forwards {
                        true => (near + gap, near),
                        false => (near, near + gap),
                    };
                    all &= moves(from, to, len);
                }
            }
        }
        all
    };
    check(12, moves_all(true))?;
    check(13, moves_all(false))?;
    let mut all = true;
    for at in 0..12 {
        for len in 0..40 {
            all &= fills(at, len, 0xa5) && fills(at, len, 0);
        }
    }
    check(14, all)?;
    Ok(())
}

/// 96 bytes numbered 0 to 95, and what `to..to + len` holds once `len` of
/// them were copied there from `from` (`None` outside it).
fn numbered() -> [u8; 96] {
    let mut bytes = [0; 96];
    for (index, byte) in bytes.iter_mut().enumerate() {
        *byte = index as u8;
    }
    bytes
}

fn copied(index: usize, from: usize, to: usize, len: usize) -> Option<u8> {
    (to..to + len)
        .contains(&index)
        .then(|| (index - to + from) as u8)
}

/// memcpy: `len` numbered bytes from `from` into a blank buffer at `to`.
fn copies(from: usize, to: usize, len: usize) -> bool {
    let source = numbered();
    let mut target = [0xee; 96];
    let (from, to, len) = (black_box(from), black_box(to), black_box(len));
    target[to..to + len].copy_from_slice(&source[from..from + len]);
    let want = |index| copied(index, from, to, len).unwrap_or(0xee);
    target
        .iter()
        .enumerate()
        .all(|(index, &byte)| byte == want(index))
}

/// memmove: `len` bytes from `from` to `to` in the same buffer, overlapping.
fn moves(from: usize, to: usize, len: usize) -> bool {
    let mut bytes = numbered();
    let (from, to, len) = (black_box(from), black_box(to), black_box(len));
    bytes.copy_within(from..from + len, to);
    let want = |index| copied(index, from, to, len).unwrap_or(index as u8);
    bytes
        .iter()
        .enumerate()
        .all(|(index, &byte)| byte == want(index))
}

/// memset: `len` bytes at `at` set to `value`, and none either side.
fn fills(at: usize, len: usize, value: u8) -> bool {
    let mut bytes = numbered();
    let (at, len) = (black_box(at), black_box(len));
    bytes[at..at + len].fill(black_box(value));
    let want = |index| match (at..at + len).contains(&index) {
        true => value,
        false => index as u8,
    };
    bytes
        .iter()
        .enumerate()
        .all(|(index, &byte)| byte == want(index))
}

fn dsn_screen_width() -> i32 {
    (dsn_screen() >> 16) as i32
}
fn dsn_screen_height() -> i32 {
    (dsn_screen() & 0xffff) as i32
}

dessen::main!(entry);

fn entry() -> i32 {
    match run() {
        Ok(()) => 0,
        Err(number) => number,
    }
}
