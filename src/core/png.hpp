#pragma once
// Small PNG writer: RGB8 when every pixel is opaque, else RGBA8; filtered rows, deflate with fixed Huffman codes.
#include <cstdint>
#include <string>
#include <vector>

namespace sol {

// pixels: 0xAARRGGBB, row-major.
bool writePng(const std::string& path, int width, int height, const std::vector<std::uint32_t>& pixels);

}  // namespace sol
