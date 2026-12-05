// NES bus, mapper 7, controller, frame loop.
#include "emu/nes.hpp"

namespace sol::emu {

#include "emu/nes_palette.inc"

bool Nes::load(const std::vector<u8>& ines, std::string* error) {
    if (ines.size() < 16 || ines[0] != 'N' || ines[1] != 'E' || ines[2] != 'S' || ines[3] != 0x1A) {
        if (error) *error = "not an iNES image";
        return false;
    }
    const std::size_t prgSize = static_cast<std::size_t>(ines[4]) * 0x4000;
    const int mapper = (ines[6] >> 4) | (ines[7] & 0xF0);
    if (mapper != 7 || ines[5] != 0 || ines.size() < 16 + prgSize || prgSize == 0) {
        if (error) *error = "expected a mapper 7 image with CHR-RAM";
        return false;
    }
    prg_.assign(ines.begin() + 16, ines.begin() + 16 + static_cast<std::ptrdiff_t>(prgSize));
    reset();
    return true;
}

void Nes::reset() {
    ram_.fill(0);
    cpu_ = CpuState{};
    ppu_ = PpuState{};
    // AxROM powers up in an unknown bank; Solstice's reset stub exists in every bank.
    bankReg_ = static_cast<u8>((prg_.size() / 0x8000) - 1);
    cpu_.pc = static_cast<u16>(peek(0xFFFC) | (peek(0xFFFD) << 8));
    cpu_.p = 0x24;
    cpu_.s = 0xFD;
    buttons_ = shift_ = 0;
    strobe_ = false;
}

u8 Nes::peek(u16 addr) const {
    if (addr < 0x2000) return ram_[addr & 0x7FF];
    if (addr >= 0x8000) {
        const std::size_t banks = prg_.size() / 0x8000;
        return prg_[(static_cast<std::size_t>(bankReg_ & 7) % banks) * 0x8000 + (addr - 0x8000u)];
    }
    return 0;
}

u8 Nes::read(u16 addr) {
    if (addr < 0x2000) return ram_[addr & 0x7FF];
    if (addr < 0x4000) return ppuReadReg(addr & 7);
    if (addr == 0x4016) {
        u8 bit;
        if (strobe_) {
            bit = buttons_ & 1;
        } else {
            bit = shift_ & 1;
            shift_ = static_cast<u8>((shift_ >> 1) | 0x80);
        }
        return static_cast<u8>(0x40 | bit);
    }
    if (addr == 0x4017) return 0x40;
    if (addr >= 0x8000) return peek(addr);
    if (addr >= 0x6000 && addr - 0x6000u < extraRom_.size()) return extraRom_[addr - 0x6000u];
    return 0;
}

void Nes::write(u16 addr, u8 v) {
    if (addr < 0x2000) {
        ram_[addr & 0x7FF] = v;
    } else if (addr < 0x4000) {
        ppuWriteReg(addr & 7, v);
    } else if (addr == 0x4014) {
        const u16 base = static_cast<u16>(v << 8);
        for (int i = 0; i < 256; ++i)
            ppu_.oam[static_cast<u8>(ppu_.oamAddr + i)] = read(static_cast<u16>(base + i));
        extraCycles_ += 513 + static_cast<int>(cpu_.cycles & 1);
    } else if (addr == 0x4016) {
        const bool newStrobe = (v & 1) != 0;
        if (strobe_ && !newStrobe) shift_ = buttons_;
        strobe_ = newStrobe;
        if (strobe_) shift_ = buttons_;
    } else if (addr >= 0x8000) {
        bankReg_ = v;  // AxROM: bits 0-2 PRG bank, bit 4 nametable page
    }
}

bool Nes::runFrame() {
    frameDone_ = false;
    bpHit_ = false;
    while (!frameDone_) {
        if (!step()) return false;
        if (bpHit_) return false;
    }
    return true;
}

u32 Nes::colorRgba(u8 nesColor) { return 0xFF000000u | kNesPalette[nesColor & 0x3F]; }

void Nes::frameToRgba(std::vector<u32>& out) const {
    out.resize(ppu_.frameBuffer.size());
    for (std::size_t i = 0; i < out.size(); ++i) out[i] = colorRgba(ppu_.frameBuffer[i]);
}

}  // namespace sol::emu
