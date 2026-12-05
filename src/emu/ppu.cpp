// 2C02 PPU: register interface, loopy scrolling, scanline renderer, sprite-0 hit.
//
// Each visible line is rendered in one go at dot 256 using the scroll (v) captured at the
// start of the line and the mapper's nametable page at that moment, which is accurate
// enough for Solstice's status-bar split (sprite-0 hit polling + mapper page switch).
#include "emu/nes.hpp"

namespace sol::emu {

u8 Nes::ppuRead(u16 addr) {
    addr &= 0x3FFF;
    if (addr < 0x2000) return ppu_.chr[addr];
    if (addr < 0x3F00) return ppu_.vram[ntIndex(addr)];
    return ppu_.palette[paletteIndex(addr)];
}

void Nes::ppuWrite(u16 addr, u8 v) {
    addr &= 0x3FFF;
    if (addr < 0x2000)
        ppu_.chr[addr] = v;
    else if (addr < 0x3F00)
        ppu_.vram[ntIndex(addr)] = v;
    else
        ppu_.palette[paletteIndex(addr)] = static_cast<u8>(v & 0x3F);
}

u8 Nes::ppuReadReg(u16 reg) {
    PpuState& p = ppu_;
    switch (reg) {
        case 2: {
            const u8 r = static_cast<u8>((p.status & 0xE0) | (p.openBus & 0x1F));
            p.status &= 0x7F;
            p.w = false;
            p.openBus = r;
            return r;
        }
        case 4:
            p.openBus = p.oam[p.oamAddr];
            return p.openBus;
        case 7: {
            noteDataAccess();
            const u16 addr = p.v & 0x3FFF;
            u8 r;
            if (addr >= 0x3F00) {
                r = ppuRead(addr);
                p.readBuffer = ppuRead(static_cast<u16>(addr - 0x1000));
            } else {
                r = p.readBuffer;
                p.readBuffer = ppuRead(addr);
            }
            p.v = static_cast<u16>((p.v + ((p.ctrl & 0x04) ? 32 : 1)) & 0x7FFF);
            p.openBus = r;
            return r;
        }
        default:
            return p.openBus;
    }
}

void Nes::ppuWriteReg(u16 reg, u8 v) {
    PpuState& p = ppu_;
    p.openBus = v;
    switch (reg) {
        case 0: {
            const bool wasNmi = (p.ctrl & 0x80) != 0;
            p.ctrl = v;
            p.t = static_cast<u16>((p.t & 0xF3FF) | ((v & 0x03) << 10));
            if (!wasNmi && (v & 0x80) && (p.status & 0x80)) cpu_.nmiPending = true;
            break;
        }
        case 1: p.mask = v; break;
        case 3: p.oamAddr = v; break;
        case 4: p.oam[p.oamAddr++] = v; break;
        case 5:
            if (!p.w) {
                p.t = static_cast<u16>((p.t & 0xFFE0) | (v >> 3));
                p.fineX = v & 7;
            } else {
                p.t = static_cast<u16>((p.t & 0x8C1F) | ((v & 0x07) << 12) | ((v & 0xF8) << 2));
            }
            p.w = !p.w;
            break;
        case 6:
            if (!p.w) {
                p.t = static_cast<u16>((p.t & 0x00FF) | ((v & 0x3F) << 8));
            } else {
                p.t = static_cast<u16>((p.t & 0xFF00) | v);
                p.v = p.t;
            }
            p.w = !p.w;
            break;
        case 7:
            noteDataAccess();
            ppuWrite(p.v, v);
            p.v = static_cast<u16>((p.v + ((p.ctrl & 0x04) ? 32 : 1)) & 0x7FFF);
            break;
        default: break;
    }
}

void Nes::incrementY() {
    PpuState& p = ppu_;
    if ((p.v & 0x7000) != 0x7000) {
        p.v = static_cast<u16>(p.v + 0x1000);
        return;
    }
    p.v &= static_cast<u16>(~0x7000);
    int y = (p.v & 0x03E0) >> 5;
    if (y == 29) {
        y = 0;
        p.v ^= 0x0800;
    } else if (y == 31) {
        y = 0;
    } else {
        ++y;
    }
    p.v = static_cast<u16>((p.v & ~0x03E0) | (y << 5));
}

void Nes::ppuTick(int dots) {
    PpuState& p = ppu_;
    for (int i = 0; i < dots; ++i) {
        const int line = p.scanline, dot = p.dot;
        const bool visible = line < 240;
        const bool pre = line == 261;

        if (renderingEnabled() && (visible || pre)) {
            if (dot == 1 && visible) p.lineV = p.v;
            if (dot == 256) {
                if (visible) renderScanline(line);
                incrementY();
            } else if (dot == 257) {
                p.v = static_cast<u16>((p.v & ~0x041F) | (p.t & 0x041F));
            } else if (pre && dot >= 280 && dot <= 304) {
                p.v = static_cast<u16>((p.v & ~0x7BE0) | (p.t & 0x7BE0));
            }
        } else if (visible && dot == 256) {
            // Rendering off: backdrop colour (or the palette entry v points at).
            const u16 a = p.v & 0x3FFF;
            const u8 col = a >= 0x3F00 ? p.palette[paletteIndex(a)] : p.palette[0];
            std::fill_n(p.frameBuffer.begin() + line * kWidth, kWidth, col);
        }

        if (line == 241 && dot == 1) {
            p.status |= 0x80;
            if (p.ctrl & 0x80) cpu_.nmiPending = true;
            frameDone_ = true;
        } else if (pre && dot == 1) {
            p.status &= 0x1F;  // clear vblank, sprite-0 hit, overflow
        }

        if (++p.dot > 340) {
            p.dot = 0;
            if (++p.scanline > 261) {
                p.scanline = 0;
                ++p.frame;
            }
        }
    }
}

void Nes::renderScanline(int line) {
    PpuState& p = ppu_;
    u8* out = &p.frameBuffer[static_cast<std::size_t>(line) * kWidth];
    const bool showBg = (p.mask & 0x08) != 0, showSpr = (p.mask & 0x10) != 0;
    const bool clipBg = !(p.mask & 0x02), clipSpr = !(p.mask & 0x04);
    const u8 grey = (p.mask & 0x01) ? 0x30 : 0x3F;

    // ---- background ----
    std::array<u8, 256> bgPix{};  // 2-bit pixel value (0 = transparent)
    std::array<u8, 256> bgPal{};
    if (showBg) {
        u16 v = p.lineV;
        const int fineY = (v >> 12) & 7;
        const u16 bgTable = (p.ctrl & 0x10) ? 0x1000 : 0;
        int fx = p.fineX;
        int x = 0;
        while (x < 256) {
            const u16 ntAddr = static_cast<u16>(0x2000 | (v & 0x0FFF));
            const u8 tile = p.vram[ntIndex(ntAddr)];
            const u16 atAddr = static_cast<u16>(0x23C0 | (v & 0x0C00) | ((v >> 4) & 0x38) | ((v >> 2) & 0x07));
            const u8 at = p.vram[ntIndex(atAddr)];
            const int shift = ((v >> 4) & 0x04) | (v & 0x02);
            const u8 pal = static_cast<u8>((at >> shift) & 3);
            const u16 pat = static_cast<u16>(bgTable + tile * 16 + fineY);
            const u8 lo = p.chr[pat], hi = p.chr[pat + 8];
            for (; fx < 8 && x < 256; ++fx, ++x) {
                const int bit = 7 - fx;
                bgPix[static_cast<std::size_t>(x)] = static_cast<u8>(((lo >> bit) & 1) | (((hi >> bit) & 1) << 1));
                bgPal[static_cast<std::size_t>(x)] = pal;
            }
            fx = 0;
            // coarse X increment with horizontal nametable wrap
            if ((v & 0x001F) == 31) {
                v &= static_cast<u16>(~0x001F);
                v ^= 0x0400;
            } else {
                ++v;
            }
        }
        if (clipBg) std::fill_n(bgPix.begin(), 8, u8{0});
    }

    // ---- sprites ----
    std::array<u8, 256> spPix{}, spAttr{};
    std::array<bool, 256> spZero{};
    if (showSpr) {
        const int h = (p.ctrl & 0x20) ? 16 : 8;
        int found = 0;
        for (int n = 0; n < 64; ++n) {
            const int sy = p.oam[static_cast<std::size_t>(n * 4)];
            const int row = line - 1 - sy;
            if (row < 0 || row >= h) continue;
            if (found == 8) {
                p.status |= 0x20;  // overflow (simplified)
                break;
            }
            ++found;
            const u8 tile = p.oam[static_cast<std::size_t>(n * 4 + 1)];
            const u8 attr = p.oam[static_cast<std::size_t>(n * 4 + 2)];
            const int sx = p.oam[static_cast<std::size_t>(n * 4 + 3)];
            int r = (attr & 0x80) ? (h - 1 - row) : row;
            u16 addr;
            if (h == 16) {
                addr = static_cast<u16>(((tile & 1) ? 0x1000 : 0) + (tile & 0xFE) * 16);
                if (r >= 8) {
                    addr = static_cast<u16>(addr + 16);
                    r -= 8;
                }
            } else {
                addr = static_cast<u16>(((p.ctrl & 0x08) ? 0x1000 : 0) + tile * 16);
            }
            const u8 lo = p.chr[static_cast<u16>(addr + r)], hi = p.chr[static_cast<u16>(addr + r + 8)];
            for (int i = 0; i < 8; ++i) {
                const int x = sx + i;
                if (x > 255) break;
                const int bit = (attr & 0x40) ? i : 7 - i;
                const u8 pix = static_cast<u8>(((lo >> bit) & 1) | (((hi >> bit) & 1) << 1));
                if (!pix || spPix[static_cast<std::size_t>(x)]) continue;  // lower OAM index wins
                if (clipSpr && x < 8) continue;
                spPix[static_cast<std::size_t>(x)] = pix;
                spAttr[static_cast<std::size_t>(x)] = attr;
                spZero[static_cast<std::size_t>(x)] = (n == 0);
            }
        }
    }

    // ---- composite ----
    for (int x = 0; x < 256; ++x) {
        const auto i = static_cast<std::size_t>(x);
        const u8 b = bgPix[i], s = spPix[i];
        if (s && b && spZero[i] && x != 255 && showBg) p.status |= 0x40;
        u8 col;
        if (s && (!b || !(spAttr[i] & 0x20)))
            col = p.palette[static_cast<std::size_t>(0x10 + ((spAttr[i] & 3) << 2) + s)];
        else if (b)
            col = p.palette[static_cast<std::size_t>((bgPal[i] << 2) + b)];
        else
            col = p.palette[0];
        out[x] = static_cast<u8>(col & grey);
    }
}

}  // namespace sol::emu
