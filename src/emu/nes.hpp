#pragma once
// Minimal NES emulator for Solstice: 6502 CPU, 2C02 PPU (scanline renderer with sprite-0 hit),
// mapper 7 (AxROM, CHR-RAM, single-screen mirroring) and controller 1. No APU audio.
//
// The whole machine is a plain value type: copying an Nes object is a complete save state.
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace sol::emu {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

enum Button : u8 {
    kA = 0x01, kB = 0x02, kSelect = 0x04, kStart = 0x08,
    kUp = 0x10, kDown = 0x20, kLeft = 0x40, kRight = 0x80,
};

struct CpuState {
    u16 pc = 0;
    u8 a = 0, x = 0, y = 0, s = 0xFD, p = 0x24;
    u64 cycles = 0;
    bool nmiPending = false;
    bool jammed = false;  // hit an unsupported opcode
    u8 jamOpcode = 0;
};

struct PpuState {
    u8 ctrl = 0, mask = 0, status = 0, oamAddr = 0;
    u16 v = 0, t = 0;
    u8 fineX = 0;
    bool w = false;
    u8 readBuffer = 0;
    u8 openBus = 0;
    int scanline = 261, dot = 0;
    u64 frame = 0;
    u16 lineV = 0;  // v captured at the start of the current visible line
    // $2007 reads/writes while rendering is on (visible or pre-render line). This emulator does
    // them anyway, like FCEUX; a real PPU (and puNES) corrupts the access and the scroll instead.
    u32 busyAccesses = 0;
    u16 busyAccessPc = 0;  // PC after the last one
    std::array<u8, 256> oam{};
    std::array<u8, 0x800> vram{};  // two 1 KB pages (single-screen A/B)
    std::array<u8, 32> palette{};
    std::array<u8, 0x2000> chr{};  // CHR-RAM
    std::array<u8, 256 * 240> frameBuffer{};  // NES colour indices (0-63)
};

class Nes {
public:
    static constexpr int kWidth = 256, kHeight = 240;

    // Loads PRG from an iNES image (128 KB, mapper 7). Resets the machine.
    bool load(const std::vector<u8>& ines, std::string* error = nullptr);
    void reset();

    // Runs until the PPU finishes the current frame (or a breakpoint / jam stops it).
    // Returns true if the frame completed.
    bool runFrame();
    // Executes a single instruction (plus pending NMI). Returns false if jammed.
    bool step();

    // Breakpoints on CPU addresses while a given 32 KB PRG bank is mapped (bank = -1: any).
    // Execution stops *before* the instruction at the address; resume() continues past it.
    static constexpr int kMaxBreakpoints = 6;
    void setBreakpoint(int bank, u16 addr) { clearBreakpoint(); addBreakpoint(bank, addr); }
    void addBreakpoint(int bank, u16 addr) {
        if (bpCount_ < kMaxBreakpoints) bp_[bpCount_++] = {bank, addr};
        bpHit_ = false;
    }
    void clearBreakpoint() { bpCount_ = 0; bpHit_ = false; }
    bool breakpointHit() const { return bpHit_; }
    u16 breakpointAddr() const { return bpHitAddr_; }
    void resume() { bpHit_ = false; bpSkipOnce_ = true; }

    void setButtons(u8 b) { buttons_ = b; }
    // Read-only memory at $6000-$7FFF, which the real cartridge does not have (AxROM): the editor's
    // checks put data there that does not fit in the ROM yet. Empty = open bus (reads 0).
    void setExtraRom(std::vector<u8> data) { extraRom_ = std::move(data); }

    // Debug / capture access.
    u8 peek(u16 addr) const;  // CPU bus read without side effects (RAM/PRG only)
    void poke(u16 addr, u8 v) { if (addr < 0x2000) ram_[addr & 0x7FF] = v; }
    int prgBank() const { return bankReg_ & 0x07; }
    int ntPage() const { return (bankReg_ >> 4) & 1; }
    const CpuState& cpu() const { return cpu_; }
    CpuState& cpu() { return cpu_; }
    const PpuState& ppu() const { return ppu_; }
    PpuState& ppu() { return ppu_; }
    std::vector<u8>& prg() { return prg_; }
    const std::vector<u8>& prg() const { return prg_; }
    const std::array<u8, 0x800>& ram() const { return ram_; }

    // Converts the current frame buffer to 0xAARRGGBB pixels using the built-in palette.
    void frameToRgba(std::vector<u32>& out) const;
    static u32 colorRgba(u8 nesColor);

private:
    // Bus
    u8 read(u16 addr);
    void write(u16 addr, u8 v);
    u16 read16zp(u8 zp) { return static_cast<u16>(read(zp) | (read(static_cast<u8>(zp + 1)) << 8)); }

    // CPU helpers
    void push(u8 v) { write(static_cast<u16>(0x100 | cpu_.s--), v); }
    u8 pull() { return read(static_cast<u16>(0x100 | ++cpu_.s)); }
    void setZN(u8 v) { cpu_.p = static_cast<u8>((cpu_.p & ~0x82) | (v ? 0 : 0x02) | (v & 0x80)); }
    void branch(bool cond);
    void compare(u8 reg, u8 v);
    void adc(u8 v);
    void nmi();
    int execute(u8 op);

    // PPU
    u8 ppuReadReg(u16 reg);
    void ppuWriteReg(u16 reg, u8 v);
    u8 ppuRead(u16 addr);
    void ppuWrite(u16 addr, u8 v);
    u16 ntIndex(u16 addr) const { return static_cast<u16>((ntPage() << 10) | (addr & 0x3FF)); }
    static u16 paletteIndex(u16 addr) {
        u16 i = addr & 0x1F;
        if ((i & 0x13) == 0x10) i &= 0x0F;
        return i;
    }
    void ppuTick(int dots);
    void renderScanline(int line);
    bool renderingEnabled() const { return (ppu_.mask & 0x18) != 0; }
    void noteDataAccess() {
        if (renderingEnabled() && (ppu_.scanline < 240 || ppu_.scanline == 261)) {
            ++ppu_.busyAccesses;
            ppu_.busyAccessPc = cpu_.pc;
        }
    }
    void incrementY();

    std::vector<u8> prg_;
    std::array<u8, 0x800> ram_{};
    u8 bankReg_ = 0;
    std::vector<u8> extraRom_;
    CpuState cpu_;
    PpuState ppu_;
    u8 buttons_ = 0, shift_ = 0;
    bool strobe_ = false;
    bool frameDone_ = false;
    int extraCycles_ = 0;  // OAM DMA stalls
    struct Breakpoint {
        int bank;
        u16 addr;
    };
    std::array<Breakpoint, kMaxBreakpoints> bp_{};
    int bpCount_ = 0;
    bool bpHit_ = false, bpSkipOnce_ = false;
    u16 bpHitAddr_ = 0;
};

}  // namespace sol::emu
