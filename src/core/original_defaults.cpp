#include "core/original_defaults.hpp"

namespace sol {

#include "core/original_defaults.inc"

std::array<u8, 2> defaultObjectPalette(u8 id) {
    for (const auto& e : kObjectPalettes)
        if (e[0] == id) return {e[1], e[2]};
    return {0x16, 0x0F};
}

u8 defaultSpecialBlockGraphics(u8 type) { return kSpecialGraphics[type & 7]; }

}  // namespace sol
