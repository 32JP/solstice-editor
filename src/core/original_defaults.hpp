#pragma once
// What the original game uses, so new objects and blocks get sensible values even when the
// opened ROM's rooms have been cleared. Data: original_defaults.inc (from the original room data).
#include <array>

#include "core/rom.hpp"

namespace sol {
std::array<u8, 2> defaultObjectPalette(u8 id);  // colours of the object's first placement
u8 defaultSpecialBlockGraphics(u8 type);        // most used graphics for this behaviour
}  // namespace sol
