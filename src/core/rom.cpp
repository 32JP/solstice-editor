#include "core/rom.hpp"

#include <fstream>
#include <iterator>

namespace sol {

bool Rom::load(const std::string& path, std::string* error) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        if (error) *error = "cannot open " + path;
        return false;
    }
    std::vector<u8> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    const bool sized = d.size() == kHeaderSize + kBankSize * kBankCount || d.size() == kHeaderSize + kBankSize * kExpandedBankCount;
    if (!sized || d[0] != 'N' || d[1] != 'E' || d[2] != 'S' || d[3] != 0x1A) {
        if (error) *error = "not a 128 KB or 256 KB iNES Solstice ROM: " + path;
        return false;
    }
    if (static_cast<std::size_t>(d[4]) * 0x4000 != d.size() - kHeaderSize) {
        if (error) *error = "the iNES header's PRG size (" + std::to_string(d[4] * 16) + " KB) does not match the file: " + path;
        return false;
    }
    const int mapper = (d[6] >> 4) | (d[7] & 0xF0);
    if (mapper != 7) {
        if (error) *error = "unexpected mapper " + std::to_string(mapper) + " (expected 7)";
        return false;
    }
    data_ = std::move(d);
    return true;
}

bool Rom::save(const std::string& path, std::string* error) const {
    std::ofstream f(path, std::ios::binary);
    if (!f) {
        if (error) *error = "cannot write " + path;
        return false;
    }
    f.write(reinterpret_cast<const char*>(data_.data()), static_cast<std::streamsize>(data_.size()));
    return static_cast<bool>(f);
}

}  // namespace sol
