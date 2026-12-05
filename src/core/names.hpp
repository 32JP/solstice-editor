#pragma once
// Human-readable names for room data values (from _misc/documentation and bank_val.inc).
#include <cstdint>

#include "core/objects.hpp"  // objectName()

namespace sol {

const char* wallGraphicsName(std::uint8_t value);   // bit 7 ignored
const char* floorGraphicsName(std::uint8_t value);  // bit 7 ignored
const char* blockGraphicsName(std::uint8_t value);
const char* specialTypeName(std::uint8_t type);      // low 3 bits

}  // namespace sol
