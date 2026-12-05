// 6502 core (official opcodes + unofficial NOPs). Decimal mode is ignored, as on the 2A03.
#include "emu/nes.hpp"

namespace sol::emu {

namespace {
constexpr u8 C = 0x01, Z = 0x02, I = 0x04, D = 0x08, B = 0x10, U = 0x20, V = 0x40, N = 0x80;

// clang-format off
constexpr u8 kCycles[256] = {
    7,6,2,8,3,3,5,5,3,2,2,2,4,4,6,6, 2,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7,
    6,6,2,8,3,3,5,5,4,2,2,2,4,4,6,6, 2,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7,
    6,6,2,8,3,3,5,5,3,2,2,2,3,4,6,6, 2,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7,
    6,6,2,8,3,3,5,5,4,2,2,2,5,4,6,6, 2,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7,
    2,6,2,6,3,3,3,3,2,2,2,2,4,4,4,4, 2,6,2,6,4,4,4,4,2,5,2,5,5,5,5,5,
    2,6,2,6,3,3,3,3,2,2,2,2,4,4,4,4, 2,5,2,5,4,4,4,4,2,4,2,4,4,4,4,4,
    2,6,2,8,3,3,5,5,2,2,2,2,4,4,6,6, 2,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7,
    2,6,2,8,3,3,5,5,2,2,2,2,4,4,6,6, 2,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7,
};
// clang-format on
}  // namespace

void Nes::branch(bool cond) {
    const auto off = static_cast<int8_t>(read(cpu_.pc++));
    if (!cond) return;
    const u16 target = static_cast<u16>(cpu_.pc + off);
    extraCycles_ += ((target & 0xFF00) != (cpu_.pc & 0xFF00)) ? 2 : 1;
    cpu_.pc = target;
}

void Nes::compare(u8 reg, u8 v) {
    const u8 r = static_cast<u8>(reg - v);
    cpu_.p = static_cast<u8>((cpu_.p & ~C) | (reg >= v ? C : 0));
    setZN(r);
}

void Nes::adc(u8 v) {
    const unsigned sum = cpu_.a + v + (cpu_.p & C);
    const u8 r = static_cast<u8>(sum);
    cpu_.p = static_cast<u8>((cpu_.p & ~(C | V)) | (sum > 0xFF ? C : 0) | ((~(cpu_.a ^ v) & (cpu_.a ^ r) & 0x80) ? V : 0));
    cpu_.a = r;
    setZN(r);
}

void Nes::nmi() {
    push(static_cast<u8>(cpu_.pc >> 8));
    push(static_cast<u8>(cpu_.pc));
    push(static_cast<u8>((cpu_.p & ~B) | U));
    cpu_.p |= I;
    cpu_.pc = static_cast<u16>(read(0xFFFA) | (read(0xFFFB) << 8));
    cpu_.cycles += 7;
    ppuTick(7 * 3);
}

bool Nes::step() {
    if (cpu_.jammed) return false;
    if (cpu_.nmiPending) {
        cpu_.nmiPending = false;
        nmi();
    }
    if (bpSkipOnce_) {
        bpSkipOnce_ = false;
    } else {
        for (int i = 0; i < bpCount_; ++i) {
            const Breakpoint& b = bp_[static_cast<std::size_t>(i)];
            if (cpu_.pc == b.addr && (b.bank < 0 || b.bank == prgBank())) {
                bpHit_ = true;
                bpHitAddr_ = b.addr;
                return true;
            }
        }
    }
    const u8 op = read(cpu_.pc++);
    extraCycles_ = 0;
    const int cyc = execute(op);
    if (cpu_.jammed) return false;
    const int total = cyc + extraCycles_;
    cpu_.cycles += static_cast<u64>(total);
    ppuTick(total * 3);
    return true;
}

int Nes::execute(u8 op) {
    CpuState& c = cpu_;
    // ---- addressing helpers -------------------------------------------------
    auto imm = [&]() -> u16 { return c.pc++; };
    auto zp = [&]() -> u16 { return read(c.pc++); };
    auto zpx = [&]() -> u16 { return static_cast<u8>(read(c.pc++) + c.x); };
    auto zpy = [&]() -> u16 { return static_cast<u8>(read(c.pc++) + c.y); };
    auto abs = [&]() -> u16 {
        const u16 lo = read(c.pc++);
        return static_cast<u16>(lo | (read(c.pc++) << 8));
    };
    auto absIdx = [&](u8 idx, bool penalty) -> u16 {
        const u16 base = abs();
        const u16 a = static_cast<u16>(base + idx);
        if (penalty && (a & 0xFF00) != (base & 0xFF00)) ++extraCycles_;
        return a;
    };
    auto indx = [&]() -> u16 { return read16zp(static_cast<u8>(read(c.pc++) + c.x)); };
    auto indy = [&](bool penalty) -> u16 {
        const u16 base = read16zp(read(c.pc++));
        const u16 a = static_cast<u16>(base + c.y);
        if (penalty && (a & 0xFF00) != (base & 0xFF00)) ++extraCycles_;
        return a;
    };
    // Resolves the operand address for the common ALU column layout.
    auto aluAddr = [&]() -> u16 {
        switch (op & 0x1F) {
            case 0x01: return indx();
            case 0x05: return zp();
            case 0x09: return imm();
            case 0x0D: return abs();
            case 0x11: return indy(true);
            case 0x15: return zpx();
            case 0x19: return absIdx(c.y, true);
            case 0x1D: return absIdx(c.x, true);
        }
        return 0;
    };
    // Read-modify-write addressing (ASL/ROL/LSR/ROR/INC/DEC columns 6, E, 16, 1E).
    auto rmwAddr = [&]() -> u16 {
        switch (op & 0x1F) {
            case 0x06: return zp();
            case 0x0E: return abs();
            case 0x16: return zpx();
            case 0x1E: return absIdx(c.x, false);
        }
        return 0;
    };
    auto asl = [&](u8 v) -> u8 { c.p = static_cast<u8>((c.p & ~C) | (v >> 7)); v = static_cast<u8>(v << 1); setZN(v); return v; };
    auto lsr = [&](u8 v) -> u8 { c.p = static_cast<u8>((c.p & ~C) | (v & 1)); v >>= 1; setZN(v); return v; };
    auto rol = [&](u8 v) -> u8 { const u8 cin = c.p & C; c.p = static_cast<u8>((c.p & ~C) | (v >> 7)); v = static_cast<u8>((v << 1) | cin); setZN(v); return v; };
    auto ror = [&](u8 v) -> u8 { const u8 cin = static_cast<u8>((c.p & C) << 7); c.p = static_cast<u8>((c.p & ~C) | (v & 1)); v = static_cast<u8>((v >> 1) | cin); setZN(v); return v; };

    const int cycles = kCycles[op];
    switch (op) {
        // ---- ALU group ----
        case 0x01: case 0x05: case 0x09: case 0x0D: case 0x11: case 0x15: case 0x19: case 0x1D:
            c.a |= read(aluAddr()); setZN(c.a); break;  // ORA
        case 0x21: case 0x25: case 0x29: case 0x2D: case 0x31: case 0x35: case 0x39: case 0x3D:
            c.a &= read(aluAddr()); setZN(c.a); break;  // AND
        case 0x41: case 0x45: case 0x49: case 0x4D: case 0x51: case 0x55: case 0x59: case 0x5D:
            c.a ^= read(aluAddr()); setZN(c.a); break;  // EOR
        case 0x61: case 0x65: case 0x69: case 0x6D: case 0x71: case 0x75: case 0x79: case 0x7D:
            adc(read(aluAddr())); break;  // ADC
        case 0xE1: case 0xE5: case 0xE9: case 0xED: case 0xF1: case 0xF5: case 0xF9: case 0xFD:
            adc(static_cast<u8>(~read(aluAddr()))); break;  // SBC
        case 0xC1: case 0xC5: case 0xC9: case 0xCD: case 0xD1: case 0xD5: case 0xD9: case 0xDD:
            compare(c.a, read(aluAddr())); break;  // CMP
        case 0xA1: case 0xA5: case 0xA9: case 0xAD: case 0xB1: case 0xB5: case 0xB9: case 0xBD:
            c.a = read(aluAddr()); setZN(c.a); break;  // LDA
        // STA (no page penalty)
        case 0x81: write(indx(), c.a); break;
        case 0x85: write(zp(), c.a); break;
        case 0x8D: write(abs(), c.a); break;
        case 0x91: write(indy(false), c.a); break;
        case 0x95: write(zpx(), c.a); break;
        case 0x99: write(absIdx(c.y, false), c.a); break;
        case 0x9D: write(absIdx(c.x, false), c.a); break;

        // ---- shifts / inc / dec ----
        case 0x0A: c.a = asl(c.a); break;
        case 0x4A: c.a = lsr(c.a); break;
        case 0x2A: c.a = rol(c.a); break;
        case 0x6A: c.a = ror(c.a); break;
        case 0x06: case 0x0E: case 0x16: case 0x1E: { const u16 a = rmwAddr(); write(a, asl(read(a))); break; }
        case 0x46: case 0x4E: case 0x56: case 0x5E: { const u16 a = rmwAddr(); write(a, lsr(read(a))); break; }
        case 0x26: case 0x2E: case 0x36: case 0x3E: { const u16 a = rmwAddr(); write(a, rol(read(a))); break; }
        case 0x66: case 0x6E: case 0x76: case 0x7E: { const u16 a = rmwAddr(); write(a, ror(read(a))); break; }
        case 0xE6: case 0xEE: case 0xF6: case 0xFE: { const u16 a = rmwAddr(); const u8 v = static_cast<u8>(read(a) + 1); write(a, v); setZN(v); break; }
        case 0xC6: case 0xCE: case 0xD6: case 0xDE: { const u16 a = rmwAddr(); const u8 v = static_cast<u8>(read(a) - 1); write(a, v); setZN(v); break; }

        // ---- X / Y loads, stores, compares ----
        case 0xA2: c.x = read(imm()); setZN(c.x); break;
        case 0xA6: c.x = read(zp()); setZN(c.x); break;
        case 0xB6: c.x = read(zpy()); setZN(c.x); break;
        case 0xAE: c.x = read(abs()); setZN(c.x); break;
        case 0xBE: c.x = read(absIdx(c.y, true)); setZN(c.x); break;
        case 0xA0: c.y = read(imm()); setZN(c.y); break;
        case 0xA4: c.y = read(zp()); setZN(c.y); break;
        case 0xB4: c.y = read(zpx()); setZN(c.y); break;
        case 0xAC: c.y = read(abs()); setZN(c.y); break;
        case 0xBC: c.y = read(absIdx(c.x, true)); setZN(c.y); break;
        case 0x86: write(zp(), c.x); break;
        case 0x96: write(zpy(), c.x); break;
        case 0x8E: write(abs(), c.x); break;
        case 0x84: write(zp(), c.y); break;
        case 0x94: write(zpx(), c.y); break;
        case 0x8C: write(abs(), c.y); break;
        case 0xE0: compare(c.x, read(imm())); break;
        case 0xE4: compare(c.x, read(zp())); break;
        case 0xEC: compare(c.x, read(abs())); break;
        case 0xC0: compare(c.y, read(imm())); break;
        case 0xC4: compare(c.y, read(zp())); break;
        case 0xCC: compare(c.y, read(abs())); break;

        // ---- BIT ----
        case 0x24: case 0x2C: {
            const u8 v = read(op == 0x24 ? zp() : abs());
            c.p = static_cast<u8>((c.p & ~(Z | V | N)) | ((c.a & v) ? 0 : Z) | (v & (V | N)));
            break;
        }

        // ---- register transfers / inc / dec ----
        case 0xAA: c.x = c.a; setZN(c.x); break;
        case 0x8A: c.a = c.x; setZN(c.a); break;
        case 0xA8: c.y = c.a; setZN(c.y); break;
        case 0x98: c.a = c.y; setZN(c.a); break;
        case 0xBA: c.x = c.s; setZN(c.x); break;
        case 0x9A: c.s = c.x; break;
        case 0xE8: ++c.x; setZN(c.x); break;
        case 0xCA: --c.x; setZN(c.x); break;
        case 0xC8: ++c.y; setZN(c.y); break;
        case 0x88: --c.y; setZN(c.y); break;

        // ---- stack ----
        case 0x48: push(c.a); break;
        case 0x68: c.a = pull(); setZN(c.a); break;
        case 0x08: push(static_cast<u8>(c.p | B | U)); break;
        case 0x28: c.p = static_cast<u8>((pull() & ~B) | U); break;

        // ---- flags ----
        case 0x18: c.p &= static_cast<u8>(~C); break;
        case 0x38: c.p |= C; break;
        case 0x58: c.p &= static_cast<u8>(~I); break;
        case 0x78: c.p |= I; break;
        case 0xB8: c.p &= static_cast<u8>(~V); break;
        case 0xD8: c.p &= static_cast<u8>(~D); break;
        case 0xF8: c.p |= D; break;

        // ---- branches ----
        case 0x10: branch(!(c.p & N)); break;
        case 0x30: branch(c.p & N); break;
        case 0x50: branch(!(c.p & V)); break;
        case 0x70: branch(c.p & V); break;
        case 0x90: branch(!(c.p & C)); break;
        case 0xB0: branch(c.p & C); break;
        case 0xD0: branch(!(c.p & Z)); break;
        case 0xF0: branch(c.p & Z); break;

        // ---- jumps / calls ----
        case 0x4C: c.pc = abs(); break;
        case 0x6C: {
            const u16 ptr = abs();
            const u16 hiAddr = static_cast<u16>((ptr & 0xFF00) | ((ptr + 1) & 0x00FF));  // page-wrap bug
            c.pc = static_cast<u16>(read(ptr) | (read(hiAddr) << 8));
            break;
        }
        case 0x20: {
            const u16 target = abs();
            const u16 ret = static_cast<u16>(c.pc - 1);
            push(static_cast<u8>(ret >> 8));
            push(static_cast<u8>(ret));
            c.pc = target;
            break;
        }
        case 0x60: {
            const u16 lo = pull();
            c.pc = static_cast<u16>((lo | (pull() << 8)) + 1);
            break;
        }
        case 0x40: {
            c.p = static_cast<u8>((pull() & ~B) | U);
            const u16 lo = pull();
            c.pc = static_cast<u16>(lo | (pull() << 8));
            break;
        }
        case 0x00: {  // BRK
            ++c.pc;
            push(static_cast<u8>(c.pc >> 8));
            push(static_cast<u8>(c.pc));
            push(static_cast<u8>(c.p | B | U));
            c.p |= I;
            c.pc = static_cast<u16>(read(0xFFFE) | (read(0xFFFF) << 8));
            break;
        }

        // ---- NOPs (official + unofficial) ----
        case 0xEA: case 0x1A: case 0x3A: case 0x5A: case 0x7A: case 0xDA: case 0xFA: break;
        case 0x80: case 0x82: case 0x89: case 0xC2: case 0xE2: imm(); break;
        case 0x04: case 0x44: case 0x64: read(zp()); break;
        case 0x14: case 0x34: case 0x54: case 0x74: case 0xD4: case 0xF4: read(zpx()); break;
        case 0x0C: read(abs()); break;
        case 0x1C: case 0x3C: case 0x5C: case 0x7C: case 0xDC: case 0xFC: read(absIdx(c.x, true)); break;

        default:
            c.jammed = true;
            c.jamOpcode = op;
            --c.pc;
            return 0;
    }
    return cycles;
}

}  // namespace sol::emu
