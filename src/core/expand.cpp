#include "core/expand.hpp"

#include <algorithm>

namespace sol {

bool expandRom(Rom& rom, std::string* error) {
    if (rom.expanded()) {
        if (error) *error = "the ROM is already 256 KB";
        return false;
    }
    if (rom.bytes().size() != Rom::kHeaderSize + Rom::kBankCount * Rom::kBankSize) {
        if (error) *error = "not a 128 KB ROM";
        return false;
    }
    std::vector<u8> d = rom.bytes();
    d.resize(Rom::kHeaderSize + Rom::kExpandedBankCount * Rom::kBankSize, 0xFF);
    d[4] = static_cast<u8>(Rom::kExpandedBankCount * Rom::kBankSize / 0x4000);
    const std::size_t shared = kExpandedFreeEnd - 0x8000u, sharedSize = Rom::kBankSize - shared;
    const auto block = d.begin() + static_cast<long>(Rom::kHeaderSize + Rom::kRoomBank * Rom::kBankSize + shared);
    for (int b = Rom::kBankCount; b < Rom::kExpandedBankCount; ++b) {
        const std::size_t at = Rom::kHeaderSize + static_cast<std::size_t>(b) * Rom::kBankSize + shared;
        std::copy(block, block + static_cast<long>(sharedSize), d.begin() + static_cast<long>(at));
        d[at + (0xFFF9 - kExpandedFreeEnd)] = static_cast<u8>(b);  // each bank's own number, as in banks 0-3
    }
    rom.bytes() = std::move(d);
    return true;
}

}  // namespace sol
