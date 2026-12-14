#pragma once
// iNES ROM access for Solstice (mapper 7 / AxROM, CHR-RAM): the original 128 KB (4 x 32 KB PRG banks) or the
// expanded 256 KB (8 banks; core/expand.hpp).
#include <cstdint>
#include <string>
#include <vector>

namespace sol {

using u8 = std::uint8_t;
using u16 = std::uint16_t;

class Rom {
public:
    static constexpr std::size_t kHeaderSize = 16;
    static constexpr std::size_t kBankSize = 0x8000;
    static constexpr int kBankCount = 4;          // the original game
    static constexpr int kExpandedBankCount = 8;  // the expanded 256 KB ROM
    static constexpr int kRoomBank = 3;  // "bank_FF" in the disassembly

    // PRG banks in this ROM (4 or 8; 4 before anything is loaded).
    int bankCount() const {
        return data_.size() >= kHeaderSize + kExpandedBankCount * kBankSize ? kExpandedBankCount : kBankCount;
    }
    bool expanded() const { return bankCount() == kExpandedBankCount; }

    bool load(const std::string& path, std::string* error = nullptr);
    bool save(const std::string& path, std::string* error = nullptr) const;

    // CPU-space access ($8000-$FFFF) within a given 32 KB PRG bank.
    u8 read(int bank, u16 addr) const { return data_[offset(bank, addr)]; }
    void write(int bank, u16 addr, u8 v) { data_[offset(bank, addr)] = v; }
    u16 read16(int bank, u16 addr) const {
        return static_cast<u16>(read(bank, addr) | (read(bank, static_cast<u16>(addr + 1)) << 8));
    }

    // An address below $8000 (a pointer read from a ROM whose code is not the original game's) wraps into
    // the bank instead of reading outside it; a bank number wraps like the mapper's bank bits do.
    std::size_t offset(int bank, u16 addr) const {
        return kHeaderSize + static_cast<std::size_t>(bank & (bankCount() - 1)) * kBankSize + (addr & 0x7FFFu);
    }

    const std::vector<u8>& bytes() const { return data_; }
    std::vector<u8>& bytes() { return data_; }

private:
    std::vector<u8> data_;
};

}  // namespace sol
