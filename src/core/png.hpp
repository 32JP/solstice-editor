#pragma once
// Minimal PNG writer (RGBA8, stored/uncompressed deflate). Good enough for debug output.
#include <cstdint>
#include <string>
#include <vector>

namespace sol {

// pixels: 0xAARRGGBB, row-major.
bool writePng(const std::string& path, int width, int height, const std::vector<std::uint32_t>& pixels);

}  // namespace sol
