#include "dessen_vm.h"

#include <string.h>

#include "../sdk/dessen_abi.h"

int dvm_check(const uint8_t *mem, uint32_t len, uint32_t mem_cap) {
  uint32_t h[4]; // magic, mem_size, entry, api_version (| DSN_IMAGE_RVC)
  if (len < DSN_HEADER_SIZE || len > mem_cap) return DVM_LOAD_INVALID;
  memcpy(h, mem, sizeof h);
  if (h[0] != DSN_MAGIC) return DVM_LOAD_INVALID;
  if ((h[3] & ~DSN_IMAGE_RVC) != DSN_API_VERSION) return DVM_LOAD_VERSION;
  if (!DVM_RVC && (h[3] & DSN_IMAGE_RVC)) return DVM_LOAD_RVC;
  if (h[1] < len || h[1] > mem_cap || (h[1] & 15) || h[2] >= len || (h[2] & 3)) return DVM_LOAD_INVALID;
  return DVM_LOAD_OK;
}

int dvm_load(dvm_t *vm, uint8_t *mem, uint32_t len, uint32_t mem_cap) {
  uint32_t h[3]; // magic, mem_size, entry
  if (dvm_check(mem, len, mem_cap) != DVM_LOAD_OK) return 0;
  memcpy(h, mem, sizeof h);
  memset(mem + len, 0, h[1] - len);
  memset(vm, 0, sizeof *vm);
  vm->mem = mem;
  vm->mem_size = h[1];
  vm->pc = h[2];
  vm->x[2] = h[1]; // sp = top of memory
  return 1;
}

// RV32IM, plus the compressed (C) instructions unless DVM_RVC is 0 (see
// dessen_vm.h). An image may mix both freely: an RV32IM image never contains a
// 16-bit instruction, so it runs exactly as before. DVM_RVC=0 leaves the
// decoder out (and pc must then stay 4-aligned, as an RV32IM core requires).
// ponytail: assumes a little-endian host (ESP32, x86, arm64 all are).

#if DVM_RVC
#ifdef __GNUC__
#define DVM_NOINLINE __attribute__((noinline))
#else
#define DVM_NOINLINE
#endif

// RV32C: the 32-bit instruction a 16-bit one stands for, so one execute path
// runs both. 0 (an illegal instruction) for every reserved encoding, the F/D
// forms, the RV64/128-only forms and c.ebreak, which then trap like any
// illegal 32-bit instruction. HINTs expand to their no-op 32-bit forms.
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
// Out of line, so the 32-bit path's loop keeps its registers.
DVM_NOINLINE static uint32_t rvc(uint32_t h) {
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
#endif

void *dvm_ptr(dvm_t *vm, uint32_t addr, uint32_t len) {
  if (len > vm->mem_size || addr > vm->mem_size - len) return 0;
  return vm->mem + addr;
}

int dvm_run(dvm_t *vm, uint32_t budget, dvm_ecall_fn ecall, void *ctx) {
  uint32_t *x = vm->x, pc = vm->pc, n = 0;
  uint8_t *mem = vm->mem;
  const uint32_t msz = vm->mem_size;
  int rc = DVM_BUDGET;

#define FAULT(code, addr) \
  do { vm->fault_addr = (addr); rc = (code); goto out; } while (0)
#define SEXT(v, shift) ((uint32_t)((int32_t)(v) >> (shift)))

  for (; n < budget; n++) {
#if DVM_RVC
    // A 32-bit instruction, or a 16-bit one in its low half. Only in the
    // block's last halfword is there room for nothing but a 16-bit one.
    uint32_t in, len = 4;
    if ((pc & 1) || pc > msz - 4) {
      if ((pc & 1) || pc > msz - 2) FAULT(DVM_FAULT_MEM, pc);
      in = mem[pc] | mem[pc + 1] << 8;
      if ((in & 3) == 3) FAULT(DVM_FAULT_MEM, pc);
    } else {
      memcpy(&in, mem + pc, 4);
    }
    if ((in & 3) != 3) {
      in = rvc(in & 0xffff);
      len = 2;
    }
#else
    if ((pc & 3) || pc > msz - 4) FAULT(DVM_FAULT_MEM, pc);
    uint32_t in;
    const uint32_t len = 4;
    memcpy(&in, mem + pc, 4);
#endif
    const uint32_t rd = (in >> 7) & 31, f3 = (in >> 12) & 7, rs2 = (in >> 20) & 31, f7 = in >> 25;
    const uint32_t a = x[(in >> 15) & 31], b = x[rs2];
    const uint32_t immI = SEXT(in, 20);
    uint32_t npc = pc + len, v = 0;
    int wr = 1;  // write v to rd

    switch (in & 0x7f) {
      case 0x37: v = in & 0xfffff000; break;        // lui
      case 0x17: v = pc + (in & 0xfffff000); break; // auipc
      case 0x6f:                                    // jal
        v = npc;
        npc = pc + ((SEXT(in, 31) << 20) | (in & 0xff000) | ((in >> 9) & 0x800) | ((in >> 20) & 0x7fe));
        break;
      case 0x67: // jalr
        if (f3) FAULT(DVM_FAULT_INSN, pc);
        v = npc;
        npc = (a + immI) & ~1u;
        break;
      case 0x63: { // branches
        int take;
        switch (f3) {
          case 0: take = a == b; break;
          case 1: take = a != b; break;
          case 4: take = (int32_t)a < (int32_t)b; break;
          case 5: take = (int32_t)a >= (int32_t)b; break;
          case 6: take = a < b; break;
          case 7: take = a >= b; break;
          default: FAULT(DVM_FAULT_INSN, pc);
        }
        if (take) npc = pc + ((SEXT(in, 31) << 12) | ((in << 4) & 0x800) | ((in >> 20) & 0x7e0) | ((in >> 7) & 0x1e));
        wr = 0;
        break;
      }
      case 0x03: { // loads
        const uint32_t addr = a + immI, size = 1u << (f3 & 3);
        if (f3 == 3 || f3 > 5) FAULT(DVM_FAULT_INSN, pc);
        if (addr > msz - size) FAULT(DVM_FAULT_MEM, addr);
        memcpy(&v, mem + addr, size);
        if (f3 == 0) v = (uint32_t)(int8_t)v;
        if (f3 == 1) v = (uint32_t)(int16_t)v;
        break;
      }
      case 0x23: { // stores
        const uint32_t addr = a + ((SEXT(in, 25) << 5) | rd), size = 1u << f3;
        if (f3 > 2) FAULT(DVM_FAULT_INSN, pc);
        if (addr > msz - size) FAULT(DVM_FAULT_MEM, addr);
        memcpy(mem + addr, &b, size);
        wr = 0;
        break;
      }
      case 0x13: // op-imm
        switch (f3) {
          case 0: v = a + immI; break;
          case 1:
            if (f7) FAULT(DVM_FAULT_INSN, pc);
            v = a << rs2;
            break;
          case 2: v = (int32_t)a < (int32_t)immI; break;
          case 3: v = a < immI; break;
          case 4: v = a ^ immI; break;
          case 5:
            if (f7 & ~0x20u) FAULT(DVM_FAULT_INSN, pc);
            v = f7 ? SEXT(a, rs2) : a >> rs2;
            break;
          case 6: v = a | immI; break;
          case 7: v = a & immI; break;
        }
        break;
      case 0x33: // op
        if (f7 == 1) { // M extension
          const int32_t sa = (int32_t)a, sb = (int32_t)b;
          const int ovf = a == 0x80000000u && b == 0xffffffffu;
          switch (f3) {
            case 0: v = a * b; break;
            case 1: v = (uint32_t)(((int64_t)sa * (int64_t)sb) >> 32); break;
            case 2: v = (uint32_t)(((int64_t)sa * (int64_t)(uint64_t)b) >> 32); break;
            case 3: v = (uint32_t)(((uint64_t)a * (uint64_t)b) >> 32); break;
            case 4: v = b == 0 ? 0xffffffffu : ovf ? a : (uint32_t)(sa / sb); break;
            case 5: v = b == 0 ? 0xffffffffu : a / b; break;
            case 6: v = b == 0 ? a : ovf ? 0 : (uint32_t)(sa % sb); break;
            case 7: v = b == 0 ? a : a % b; break;
          }
        } else if (f7 == 0 || (f7 == 0x20 && (f3 == 0 || f3 == 5))) {
          const uint32_t sh = b & 31;
          switch (f3) {
            case 0: v = f7 ? a - b : a + b; break;
            case 1: v = a << sh; break;
            case 2: v = (int32_t)a < (int32_t)b; break;
            case 3: v = a < b; break;
            case 4: v = a ^ b; break;
            case 5: v = f7 ? SEXT(a, sh) : a >> sh; break;
            case 6: v = a | b; break;
            case 7: v = a & b; break;
          }
        } else {
          FAULT(DVM_FAULT_INSN, pc);
        }
        break;
      case 0x0f: wr = 0; break; // fence: nop
      case 0x73: {              // ecall only; ebreak and CSRs are illegal
        if (in != 0x73) FAULT(DVM_FAULT_INSN, pc);
        vm->pc = npc;
        const int r = ecall(vm, ctx);
        x[0] = 0;
        if (r) {
          n++;
          pc = npc;
          rc = r;
          goto out;
        }
        wr = 0;
        break;
      }
      default: FAULT(DVM_FAULT_INSN, pc);
    }
    if (wr && rd) x[rd] = v;
    pc = npc;
  }
out:
  vm->pc = pc;
  vm->icount += n;
  return rc;
}
