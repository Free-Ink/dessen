// What the panic handler (src/rt.rs) tells the host, run on the VM by
// `make rust-sdk`: BACK indexes past the end of an array, any other event
// (CONFIRM, a tap) asks the heap for more than it has. Built as it is, the
// runner says "app panicked: out of memory: 8192 bytes" for the allocation
// and "app panicked: no message" for the index; built with
// `--cfg dessen_panic_message`, the index's is "index out of bounds: the len
// is 3 but the index is 7 at examples/panic_rs.rs:<line>:<column>". Either
// way the app exits with 112.
#![no_std]
#![no_main]

extern crate alloc;

use alloc::vec::Vec;
use core::hint::black_box;

use dessen::{DSN_EV_BACK, dsn_wait_event, ev_type};

dessen::heap!(4 * 1024);

fn run() -> i32 {
    if ev_type(dsn_wait_event()) == DSN_EV_BACK {
        let numbers = [1, 2, 3];
        return numbers[black_box(7)];
    }
    let wanted: Vec<u8> = Vec::with_capacity(black_box(8192));
    wanted.capacity() as i32
}

dessen::main!(run);
