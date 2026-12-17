#include "dessen_abi.h"

    .section .header, "a"
    .word DSN_MAGIC
    .word __mem_size
    .word _start
#ifdef __riscv_compressed /* built for rv32imc: say so (dessen_abi.h) */
    .word DSN_API_VERSION | DSN_IMAGE_RVC
#else
    .word DSN_API_VERSION
#endif

    .section .text._start, "ax"
    .globl _start
_start:                 /* host sets sp to the top of guest memory */
    call main
    li a7, DSN_SYS_EXIT /* exit(main's return value) */
    ecall
