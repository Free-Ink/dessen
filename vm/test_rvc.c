// The RV32C decoder (built with -DDVM_RVC=1): every compressed opcode the VM
// accepts against the 32-bit instruction it stands for (encodings from GNU as:
// c.* assembled for rv32imc, the expansion for rv32im), every reserved or
// unsupported encoding trapping, all 65,536 halfwords against the switch the
// table-driven expander replaced, and fetches at the edges of the block. Then
// the image header's DSN_IMAGE_RVC bit at load. Built with the VM itself, so it
// sees the static expander; built again without the flag (build/test_norvc),
// it checks the default VM instead: no 16-bit instruction runs, a compressed
// image is refused, RV32IM runs. Exit 0 = all pass.
#include "dessen_vm.c"

#include <stdio.h>
#include <stdlib.h>

static int fails;
#define CHECK(cond, ...) \
  do { if (!(cond)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

#if DVM_RVC
static const struct { uint16_t c; uint32_t x; } kPairs[] = {
    {0x0040, 0x00410413}, // c.addi4spn s0, sp, 4 -> addi s0, sp, 4
    {0x1ffc, 0x3fc10793}, // c.addi4spn a5, sp, 1020 -> addi a5, sp, 1020
    {0x4088, 0x0004a503}, // c.lw a0, 0(s1) -> lw a0, 0(s1)
    {0x5fe0, 0x07c7a403}, // c.lw s0, 124(a5) -> lw s0, 124(a5)
    {0xc2b0, 0x04c6a023}, // c.sw a2, 64(a3) -> sw a2, 64(a3)
    {0xdfe4, 0x0697ae23}, // c.sw s1, 124(a5) -> sw s1, 124(a5)
    {0x0001, 0x00000013}, // c.nop -> addi zero, zero, 0
    {0x1501, 0xfe050513}, // c.addi a0, -32 -> addi a0, a0, -32
    {0x0ffd, 0x01ff8f93}, // c.addi t6, 31 -> addi t6, t6, 31
    {0x2ffd, 0x7fe000ef}, // c.jal . + 2046 -> jal ra, . + 2046
    {0x3001, 0x801ff0ef}, // c.jal . - 2048 -> jal ra, . - 2048
    {0x55fd, 0xfff00593}, // c.li a1, -1 -> addi a1, zero, -1
    {0x40fd, 0x01f00093}, // c.li ra, 31 -> addi ra, zero, 31
    {0x7101, 0xe0010113}, // c.addi16sp sp, -512 -> addi sp, sp, -512
    {0x617d, 0x1f010113}, // c.addi16sp sp, 496 -> addi sp, sp, 496
    {0x6141, 0x01010113}, // c.addi16sp sp, 16 -> addi sp, sp, 16
    {0x6185, 0x000011b7}, // c.lui gp, 1 -> lui gp, 1
    {0x657d, 0x0001f537}, // c.lui a0, 0x1f -> lui a0, 0x1f
    {0x7281, 0xfffe02b7}, // c.lui t0, 0xfffe0 -> lui t0, 0xfffe0
    {0x7dfd, 0xfffffdb7}, // c.lui s11, 0xfffff -> lui s11, 0xfffff
    {0x8005, 0x00145413}, // c.srli s0, 1 -> srli s0, s0, 1
    {0x83fd, 0x01f7d793}, // c.srli a5, 31 -> srli a5, a5, 31
    {0x851d, 0x40755513}, // c.srai a0, 7 -> srai a0, a0, 7
    {0x84fd, 0x41f4d493}, // c.srai s1, 31 -> srai s1, s1, 31
    {0x9a81, 0xfe06f693}, // c.andi a3, -32 -> andi a3, a3, -32
    {0x8b3d, 0x00f77713}, // c.andi a4, 15 -> andi a4, a4, 15
    {0x8c1d, 0x40f40433}, // c.sub s0, a5 -> sub s0, s0, a5
    {0x8d2d, 0x00b54533}, // c.xor a0, a1 -> xor a0, a0, a1
    {0x8e45, 0x00966633}, // c.or a2, s1 -> or a2, a2, s1
    {0x8ff9, 0x00e7f7b3}, // c.and a5, a4 -> and a5, a5, a4
    {0xaffd, 0x7fe0006f}, // c.j . + 2046 -> jal zero, . + 2046
    {0xb001, 0x801ff06f}, // c.j . - 2048 -> jal zero, . - 2048
    {0xa009, 0x0020006f}, // c.j . + 2 -> jal zero, . + 2
    {0xcd7d, 0x0e050f63}, // c.beqz a0, . + 254 -> beq a0, zero, . + 254
    {0xd081, 0xf00480e3}, // c.beqz s1, . - 256 -> beq s1, zero, . - 256
    {0xe389, 0x00079163}, // c.bnez a5, . + 2 -> bne a5, zero, . + 2
    {0xfc7d, 0xfe041fe3}, // c.bnez s0, . - 2 -> bne s0, zero, . - 2
    {0x0506, 0x00151513}, // c.slli a0, 1 -> slli a0, a0, 1
    {0x0ffe, 0x01ff9f93}, // c.slli t6, 31 -> slli t6, t6, 31
    {0x4082, 0x00012083}, // c.lwsp ra, 0(sp) -> lw ra, 0(sp)
    {0x5ffe, 0x0fc12f83}, // c.lwsp t6, 252(sp) -> lw t6, 252(sp)
    {0x8082, 0x00008067}, // c.jr ra -> jalr zero, 0(ra)
    {0x8f82, 0x000f8067}, // c.jr t6 -> jalr zero, 0(t6)
    {0x852e, 0x00b00533}, // c.mv a0, a1 -> add a0, zero, a1
    {0x8f86, 0x00100fb3}, // c.mv t6, ra -> add t6, zero, ra
    {0x9782, 0x000780e7}, // c.jalr a5 -> jalr ra, 0(a5)
    {0x9082, 0x000080e7}, // c.jalr ra -> jalr ra, 0(ra)
    {0x952e, 0x00b50533}, // c.add a0, a1 -> add a0, a0, a1
    {0x917e, 0x01f10133}, // c.add sp, t6 -> add sp, sp, t6
    {0xc006, 0x00112023}, // c.swsp ra, 0(sp) -> sw ra, 0(sp)
    {0xdffe, 0x0ff12e23}, // c.swsp t6, 252(sp) -> sw t6, 252(sp)
};

// The expander the tables replaced, kept as the reference: a switch over
// the forms, each encoded by hand.
#undef BITS
#define BITS(lo, n) ((h >> (lo)) & ((1u << (n)) - 1))
#define SX(v, n) ((uint32_t)((int32_t)((v) << (32 - (n))) >> (32 - (n))))
static uint32_t encI(uint32_t imm, uint32_t rs1, uint32_t f3, uint32_t rd, uint32_t op) {
  return imm << 20 | rs1 << 15 | f3 << 12 | rd << 7 | op;
}
static uint32_t encS(uint32_t imm, uint32_t rs2, uint32_t rs1, uint32_t f3) {
  return (imm >> 5) << 25 | rs2 << 20 | rs1 << 15 | f3 << 12 | (imm & 31) << 7 | 0x23;
}
static uint32_t encJ(uint32_t o, uint32_t rd) {
  return (o >> 20 & 1) << 31 | (o >> 1 & 0x3ff) << 21 | (o >> 11 & 1) << 20 | (o & 0xff000) | rd << 7 | 0x6f;
}
// The immediates, each computed only in the cases that use it.
#define CI SX(BITS(12, 1) << 5 | BITS(2, 5), 6) // c.addi, c.li, c.lui, c.andi
#define CL (BITS(10, 3) << 3 | BITS(6, 1) << 2 | BITS(5, 1) << 6) // c.lw, c.sw
#define CJ SX(BITS(12, 1) << 11 | BITS(11, 1) << 4 | BITS(9, 2) << 8 | BITS(8, 1) << 10 | \
              BITS(7, 1) << 6 | BITS(6, 1) << 7 | BITS(3, 3) << 1 | BITS(2, 1) << 5, 12)
static uint32_t rvcSwitch(uint32_t h) {
  const uint32_t rd = BITS(7, 5), rs2 = BITS(2, 5), rdp = 8 + BITS(7, 3), rs2p = 8 + BITS(2, 3);
  switch ((h & 3) << 3 | h >> 13) {
    case 000: { // c.addi4spn
      const uint32_t u = BITS(11, 2) << 4 | BITS(7, 4) << 6 | BITS(6, 1) << 2 | BITS(5, 1) << 3;
      return u ? encI(u, 2, 0, rs2p, 0x13) : 0;
    }
    case 002: return encI(CL, rdp, 2, rs2p, 0x03); // c.lw
    case 006: return encS(CL, rs2p, rdp, 2);       // c.sw
    case 010:
    case 012: return encI(CI, h & 0x4000 ? 0 : rd, 0, rd, 0x13); // c.addi, c.nop; c.li
    case 011:
    case 015: return encJ(CJ, ~h >> 15 & 1);                     // c.jal; c.j
    case 013:
      if (rd == 2) { // c.addi16sp
        const uint32_t i = SX(BITS(12, 1) << 9 | BITS(6, 1) << 4 | BITS(5, 1) << 6 | BITS(3, 2) << 7 | BITS(2, 1) << 5, 10);
        return i ? encI(i, 2, 0, 2, 0x13) : 0;
      }
      return CI ? CI << 12 | rd << 7 | 0x37 : 0; // c.lui
    case 014: { // c.srli, c.srai, c.andi, c.sub/xor/or/and
      const uint32_t k = BITS(10, 2), alu = BITS(5, 2);
      if (k == 2) return encI(CI, rdp, 7, rdp, 0x13);
      if (h & 0x1000) return 0; // shamt[5] on RV32, or c.subw/c.addw
      if (k < 2) return encI(k << 10 | rs2, rdp, 5, rdp, 0x13);
      return encI((alu ? 0 : 0x400) | rs2p, rdp, 0x7640 >> alu * 4 & 7, rdp, 0x33);
    }
    case 016:
    case 017: { // c.beqz, c.bnez
      const uint32_t o = SX(BITS(12, 1) << 8 | BITS(10, 2) << 3 | BITS(5, 2) << 6 | BITS(3, 2) << 1 | BITS(2, 1) << 5, 9);
      return (o >> 12 & 1) << 31 | (o >> 5 & 63) << 25 | rdp << 15 | (h >> 13 & 1) << 12 | (o >> 1 & 15) << 8 |
             (o >> 11 & 1) << 7 | 0x63;
    }
    case 020: return h & 0x1000 ? 0 : encI(rs2, rd, 1, rd, 0x13); // c.slli
    case 022: // c.lwsp
      return rd ? encI(BITS(12, 1) << 5 | BITS(4, 3) << 2 | BITS(2, 2) << 6, 2, 2, rd, 0x03) : 0;
    case 024:
      if (rs2) return encI(rs2, h & 0x1000 ? rd : 0, 0, rd, 0x33); // c.add, c.mv
      return rd ? encI(0, rd, 0, BITS(12, 1), 0x67) : 0;            // c.jalr, c.jr; c.ebreak
    case 026: return encS(BITS(9, 4) << 2 | BITS(7, 2) << 6, rs2, 2, 2); // c.swsp
    default: return 0;
  }
}
#undef CI
#undef CL
#undef CJ
#undef BITS
#undef SX

// Reserved, F/D-only, RV64/128-only, and c.ebreak: all must trap.
static const uint16_t kIllegal[] = {
    0x0000, // all zeros (defined illegal)
    0x0004, // c.addi4spn with nzuimm = 0
    0x2000, // c.fld
    0x6000, // c.flw
    0x8000, // Q0 100: reserved
    0xa000, // c.fsd
    0xe000, // c.fsw
    0x6101, // c.addi16sp with nzimm = 0
    0x6081, // c.lui ra with nzimm = 0
    0x6001, // c.lui zero with nzimm = 0
    0x9005, // c.srli with shamt[5] (RV32: reserved)
    0x9405, // c.srai with shamt[5]
    0x9c01, // c.subw (RV64)
    0x9c21, // c.addw (RV64)
    0x9c41, // Q1 100 11 1 10: reserved
    0x9c61, // Q1 100 11 1 11: reserved
    0x1082, // c.slli with shamt[5]
    0x2002, // c.fldsp
    0x4002, // c.lwsp with rd = 0
    0x6082, // c.flwsp
    0x8002, // c.jr with rs1 = 0
    0x9002, // c.ebreak
    0xa002, // c.fsdsp
    0xe002, // c.fswsp
};
#endif

static int noEcall(dvm_t *vm, void *ctx) { (void)vm; (void)ctx; return 1; }

// A block of exactly `size` bytes from malloc, so a sanitizer catches any read
// past its end.
static dvm_t vmWith(uint32_t size) {
  dvm_t vm;
  memset(&vm, 0, sizeof vm);
  vm.mem = calloc(1, size);
  vm.mem_size = size;
  return vm;
}

static void put16(dvm_t *vm, uint32_t at, uint16_t v) { memcpy(vm->mem + at, &v, 2); }
#if DVM_RVC
static void put32(dvm_t *vm, uint32_t at, uint32_t v) { memcpy(vm->mem + at, &v, 4); }
#endif

// A 32-byte image: the header, then `addi a0, zero, 7` and `jal zero, .`.
static uint32_t image[8];
static void makeImage(uint32_t version) {
  const uint32_t words[8] = {DSN_MAGIC, 64, 16, version, 0x00700513, 0x0000006f, 0, 0};
  memcpy(image, words, sizeof image);
}

// The header's DSN_IMAGE_RVC bit, and an RV32IM image running alike in both VMs.
static int loads(void) {
  int n = 0;
  _Alignas(4) uint8_t mem[68];
  const int rvcAnswer = DVM_RVC ? DVM_LOAD_OK : DVM_LOAD_RVC;
  makeImage(DSN_API_VERSION | DSN_IMAGE_RVC);
  memcpy(mem, image, sizeof image);
  dvm_t vm;
  const int rvcLoad = dvm_load(&vm, mem, sizeof image, sizeof mem);
  CHECK(rvcLoad == rvcAnswer, "rvc image: %d", rvcLoad);
  // A VM from before the bit compares the whole word with DSN_API_VERSION.
  CHECK((DSN_API_VERSION | DSN_IMAGE_RVC) != DSN_API_VERSION, "an old VM would take an rvc image");
  // A refused image leaves the VM and the block past it as they were.
  memset(&vm, 0xa5, sizeof vm);
  memset(mem, 0xa5, sizeof mem);
  makeImage(DSN_API_VERSION + 1);
  memcpy(mem, image, sizeof image);
  CHECK(dvm_load(&vm, mem, sizeof image, sizeof mem) == DVM_LOAD_VERSION, "other version");
  CHECK(vm.pc == 0xa5a5a5a5u && mem[sizeof image] == 0xa5, "a refused image changed the VM or the block");
  makeImage(DSN_API_VERSION);
  image[0] ^= 1;
  memcpy(mem, image, sizeof image);
  CHECK(dvm_load(&vm, mem, sizeof image, sizeof mem) == DVM_LOAD_INVALID, "bad magic");
  makeImage(DSN_API_VERSION);
  memcpy(mem, image, sizeof image);
  CHECK(dvm_load(&vm, mem, sizeof image, 32) == DVM_LOAD_INVALID, "wants more than the cap");
  CHECK(dvm_load(&vm, mem, 8, sizeof mem) == DVM_LOAD_INVALID, "shorter than its header");
  CHECK(dvm_load(&vm, mem, sizeof image, sizeof mem) == DVM_LOAD_OK, "rv32im image refused");
  const int rc = dvm_run(&vm, 5, noEcall, 0);
  CHECK(rc == DVM_BUDGET && vm.x[10] == 7 && vm.pc == 20 && vm.x[2] == 64, "rv32im run: rc %d a0 %u pc %u", rc,
        vm.x[10], vm.pc);
  memmove(mem + 1, image, sizeof image);
  CHECK(dvm_load(&vm, mem + 1, sizeof image, 64) == DVM_LOAD_INVALID, "a block that is not 4-aligned");
  n += 10;
  // Every load and store at each address modulo 4 gives the bytes there,
  // sign- or zero-extended, and a store leaves its neighbours alone.
  static const struct { uint32_t f3, size; int sign; } kSizes[] = {{0, 1, 1}, {1, 2, 1}, {2, 4, 0}, {4, 1, 0}, {5, 2, 0}};
  for (uint32_t at = 32; at < 36; at++)
    for (size_t k = 0; k < sizeof kSizes / sizeof *kSizes; k++) {
      const uint32_t f3 = kSizes[k].f3, size = kSizes[k].size;
      dvm_t m = vmWith(64);
      const uint32_t code[2] = {(0x00052583u & ~0x7000u) | f3 << 12,        // l? a1, 0(a0)
                                (0x00c6a023u & ~0x7000u) | (f3 & 3) << 12}; // s? a2, 0(a3)
      memcpy(m.mem, code, sizeof code);
      for (uint32_t i = 24; i < 64; i++) m.mem[i] = (uint8_t)(0x81 + i);
      m.x[10] = at, m.x[12] = 0x11223344, m.x[13] = at + 16;
      uint32_t want = 0;
      for (uint32_t i = 0; i < size; i++) want |= (uint32_t)m.mem[at + i] << 8 * i;
      if (kSizes[k].sign && want >> (8 * size - 1)) want |= ~0u << 8 * size;
      const int code2 = dvm_run(&m, 2, noEcall, 0);
      int kept = 1;
      for (uint32_t i = 24; i < 64; i++) {
        const uint32_t in = i - (at + 16);
        const uint8_t byte = in < size ? (uint8_t)(0x11223344u >> 8 * in) : (uint8_t)(0x81 + i);
        kept &= m.mem[i] == byte;
      }
      CHECK(code2 == DVM_BUDGET && m.x[11] == want && kept, "f3 %u at %u: rc %d, loaded %08x, want %08x, stored right %d", f3, at,
            code2, m.x[11], want, kept);
      free(m.mem);
      n++;
    }
#if !DVM_RVC
  { // A 16-bit instruction is no instruction here, and pc must stay 4-aligned.
    dvm_t bare = vmWith(64);
    put16(&bare, 8, 0x4515); // c.li a0, 5
    bare.pc = 8;
    int code = dvm_run(&bare, 1, noEcall, 0);
    CHECK(code == DVM_FAULT_INSN && bare.fault_addr == 8, "c.li without RVC: rc %d", code);
    bare.pc = 10;
    code = dvm_run(&bare, 1, noEcall, 0);
    CHECK(code == DVM_FAULT_MEM && bare.fault_addr == 10, "pc 2 mod 4 without RVC: rc %d", code);
    free(bare.mem);
    n += 2;
  }
#endif
  return n;
}

int main(void) {
  int n = loads();
#if DVM_RVC
  for (size_t i = 0; i < sizeof kPairs / sizeof *kPairs; i++, n++)
    CHECK(rvc(kPairs[i].c) == kPairs[i].x, "%04x expands to %08x, want %08x", kPairs[i].c, rvc(kPairs[i].c), kPairs[i].x);
  { // Every halfword, the same 32-bit instruction (or 0) as the switch.
    int differ = 0;
    for (uint32_t h = 0; h < 0x10000; h++)
      if ((h & 3) != 3 && rvc(h) != rvcSwitch(h) && differ++ < 8)
        printf("%04x: tables %08x, switch %08x\n", h, rvc(h), rvcSwitch(h));
    CHECK(differ == 0, "%d halfwords expand unlike the switch", differ);
    n++;
  }
  for (size_t i = 0; i < sizeof kIllegal / sizeof *kIllegal; i++, n++) {
    CHECK(rvc(kIllegal[i]) == 0, "%04x should be illegal, expands to %08x", kIllegal[i], rvc(kIllegal[i]));
    dvm_t vm = vmWith(64);
    put16(&vm, 8, kIllegal[i]);
    vm.pc = 8;
    const int rc = dvm_run(&vm, 10, noEcall, 0);
    CHECK(rc == DVM_FAULT_INSN && vm.pc == 8 && vm.fault_addr == 8, "%04x: rc %d pc %u", kIllegal[i], rc, vm.pc);
    free(vm.mem);
  }

  { // Links are pc + 2: c.jal and c.jalr; a mixed 16/32-bit stream.
    dvm_t vm = vmWith(64);
    put16(&vm, 0, 0x2021);     // 0:  c.jal . + 8         -> 8, ra = 2
    put16(&vm, 8, 0x4515);     // 8:  c.li a0, 5
    put32(&vm, 10, 0x00a50593); // 10: addi a1, a0, 10    (a 32-bit instruction at pc % 4 == 2)
    put16(&vm, 14, 0x4645);    // 14: c.li a2, 17
    put16(&vm, 16, 0x9602);    // 16: c.jalr a2           -> 16, ra = 18
    const int rc = dvm_run(&vm, 6, noEcall, 0);
    CHECK(rc == DVM_BUDGET && vm.x[10] == 5 && vm.x[11] == 15 && vm.x[1] == 18 && vm.pc == 16 && vm.icount == 6,
          "mixed stream: rc %d a0 %u a1 %u ra %u pc %u icount %llu", rc, vm.x[10], vm.x[11], vm.x[1], vm.pc,
          (unsigned long long)vm.icount);
    free(vm.mem);
    n++;
  }

  { // The block's last halfword: a 16-bit instruction runs; the first half of a
    // 32-bit one faults without reading past the block.
    dvm_t vm = vmWith(64);
    put16(&vm, 62, 0x4515); // c.li a0, 5
    vm.pc = 62;
    int rc = dvm_run(&vm, 10, noEcall, 0);
    CHECK(rc == DVM_FAULT_MEM && vm.x[10] == 5 && vm.fault_addr == 64 && vm.icount == 1,
          "last halfword: rc %d a0 %u fault %u", rc, vm.x[10], vm.fault_addr);
    put16(&vm, 62, 0x0513); // first half of addi a0, ...
    vm.pc = 62;
    rc = dvm_run(&vm, 10, noEcall, 0);
    CHECK(rc == DVM_FAULT_MEM && vm.fault_addr == 62, "split 32-bit: rc %d fault %u", rc, vm.fault_addr);
    n += 2;
    // An odd pc, a pc at or past the end, and a pc that wraps.
    const uint32_t bad[] = {1, 61, 63, 64, 65, 0xfffffffe, 0xffffffff};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++, n++) {
      vm.pc = bad[i];
      rc = dvm_run(&vm, 10, noEcall, 0);
      CHECK(rc == DVM_FAULT_MEM && vm.fault_addr == bad[i], "pc %u: rc %d fault %u", bad[i], rc, vm.fault_addr);
    }
    free(vm.mem);
  }

  { // c.jr to an odd address lands on the even one below (jalr clears bit 0).
    dvm_t vm = vmWith(64);
    vm.x[15] = 0x11;
    put16(&vm, 0, 0x8782); // c.jr a5
    const int rc = dvm_run(&vm, 1, noEcall, 0);
    CHECK(rc == DVM_BUDGET && vm.pc == 0x10, "c.jr odd: pc %u", vm.pc);
    free(vm.mem);
    n++;
  }

#endif
  if (fails) return 1;
  printf("%s: %d checks PASS\n", DVM_RVC ? "rvc decoder" : "vm without rvc", n);
  return 0;
}
