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
    const std::size_t expected = kHeaderSize + kBankSize * kBankCount;
    if (d.size() != expected || d[0] != 'N' || d[1] != 'E' || d[2] != 'S' || d[3] != 0x1A) {
        if (error) *error = "not a 128 KB iNES Solstice ROM: " + path;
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
