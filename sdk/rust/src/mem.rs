// memcpy, memmove and memset for the VM, small.
//
// Rust code calls these three by name for every copy and fill the compiler
// does not inline. compiler_builtins supplies them as weak symbols, written
// for speed on any target: about 1.6 KB in an app (memmove alone 984 bytes),
// which on a 64 KB VM is code an app cannot spend. These are strong symbols,
// so the link takes them instead: about 300 bytes for the three. They still
// move a word at a time where source and destination line up, and a fill
// writes four words a loop, so no app runs more VM instructions than with
// compiler_builtins' (measured on dessen-apps' walks: 0.4 to 5% fewer).
//
// Assembly, because the functions cannot be written in Rust: the compiler
// turns a copy loop back into a call to memcpy, which would call itself. Like
// any memory function they are trusted to stay inside what they are handed,
// which no Rust check can say for them: that is why they live here, in the
// crate that already owns the image header and the system calls, so that an
// app and xpui stay free of `unsafe`.
//
//
// Only for apps cargo links (rust-lld, this crate's `rt`). The Rust apps the
// dessen Makefile builds as a staticlib and links with gcc (apps/hello.rs,
// apps/readstats.rs) keep compiler_builtins' routines.
//
// RV32IM, a0..a2 as the C prototypes say; each returns a0 untouched. Each in
// a section of its own, so the link drops what an app never calls, and in a
// pushed section, so no later `global_asm!` lands in one of them.
#[cfg(target_arch = "riscv32")]
core::arch::global_asm!(
    // void *memcpy(void *dst, const void *src, size_t n)
    ".pushsection .text.memcpy,\"ax\",@progbits",
    ".globl memcpy",
    ".type memcpy, @function",
    ".p2align 2",
    "memcpy:",
    "    mv   a3, a0",     // a3: where the next byte goes
    "    add  a4, a0, a2", // a4: the end of dst
    "    li   t0, 8",
    "    bltu a2, t0, 5f", // short: bytes
    "    xor  t0, a0, a1",
    "    andi t0, t0, 3",
    "    bnez t0, 5f", // never both aligned: bytes
    // Bytes until both are word-aligned.
    "1:  andi t0, a3, 3",
    "    beqz t0, 2f",
    "    lbu  t1, 0(a1)",
    "    sb   t1, 0(a3)",
    "    addi a1, a1, 1",
    "    addi a3, a3, 1",
    "    j    1b",
    // Words while a whole one is left (at least one: n was 8 or more).
    "2:  andi t0, a4, -4", // t0: the last whole word's end
    "3:  lw   t1, 0(a1)",
    "    sw   t1, 0(a3)",
    "    addi a1, a1, 4",
    "    addi a3, a3, 4",
    "    bltu a3, t0, 3b",
    // The bytes left.
    "5:  beq  a3, a4, 7f",
    "6:  lbu  t1, 0(a1)",
    "    sb   t1, 0(a3)",
    "    addi a1, a1, 1",
    "    addi a3, a3, 1",
    "    bne  a3, a4, 6b",
    "7:  ret",
    ".size memcpy, . - memcpy", // for llvm-nm --print-size and the like
    ".popsection",
    //
    // void *memmove(void *dst, const void *src, size_t n): forwards, as
    // memcpy, unless dst starts inside src; then backwards, a byte at a time.
    ".pushsection .text.memmove,\"ax\",@progbits",
    ".globl memmove",
    ".type memmove, @function",
    ".p2align 2",
    "memmove:",
    "    bgeu a1, a0, memcpy",
    "    add  t1, a1, a2", // t1: the end of src
    "    bgeu a0, t1, memcpy",
    "    add  t0, a0, a2", // t0: the end of dst
    "    beq  t0, a0, 2f",
    "1:  addi t1, t1, -1",
    "    addi t0, t0, -1",
    "    lbu  t2, 0(t1)",
    "    sb   t2, 0(t0)",
    "    bne  t0, a0, 1b",
    "2:  ret",
    ".size memmove, . - memmove",
    ".popsection",
    //
    // void *memset(void *dst, int byte, size_t n)
    ".pushsection .text.memset,\"ax\",@progbits",
    ".globl memset",
    ".type memset, @function",
    ".p2align 2",
    "memset:",
    "    mv   a3, a0",
    "    add  a4, a0, a2",
    "    andi a1, a1, 255",
    "    li   t0, 8",
    "    bltu a2, t0, 5f",
    "1:  andi t0, a3, 3",
    "    beqz t0, 2f",
    "    sb   a1, 0(a3)",
    "    addi a3, a3, 1",
    "    j    1b",
    "2:  slli t1, a1, 8", // the byte in all four of a word's
    "    or   t1, t1, a1",
    "    slli t2, t1, 16",
    "    or   t1, t1, t2",
    "    andi t0, a4, -4",
    // Signed compares on t2, the last 16-byte block's start: under 16 bytes
    // from address 0 it goes below zero, where an unsigned compare would
    // read it as the top of memory. Guest addresses are under 2^31, so
    // signed is exact for the rest.
    "    addi t2, t0, -16",
    "    blt  t2, a3, 4f",
    "3:  sw   t1, 0(a3)",
    "    sw   t1, 4(a3)",
    "    sw   t1, 8(a3)",
    "    sw   t1, 12(a3)",
    "    addi a3, a3, 16",
    "    bge  t2, a3, 3b",
    "4:  bgeu a3, t0, 5f",
    "    sw   t1, 0(a3)",
    "    addi a3, a3, 4",
    "    j    4b",
    "5:  beq  a3, a4, 7f",
    "6:  sb   a1, 0(a3)",
    "    addi a3, a3, 1",
    "    bne  a3, a4, 6b",
    "7:  ret",
    ".size memset, . - memset",
    ".popsection",
);
