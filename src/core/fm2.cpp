#include "core/fm2.hpp"

#include <zlib.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

namespace sol {

namespace {

bool decodeBase64(const std::string& s, std::vector<u8>& out) {
    auto val = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    unsigned acc = 0;
    int bits = 0;
    for (char c : s) {
        if (c == '=' || c == '\r' || c == '\n' || c == ' ') continue;
        const int v = val(c);
        if (v < 0) return false;
        acc = (acc << 6) | static_cast<unsigned>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<u8>(acc >> bits));
        }
    }
    return true;
}

bool decodeHex(const std::string& s, std::vector<u8>& out) {
    if (s.size() % 2) return false;
    for (std::size_t i = 0; i < s.size(); i += 2) {
        unsigned v = 0;
        if (std::sscanf(s.c_str() + i, "%2x", &v) != 1) return false;
        out.push_back(static_cast<u8>(v));
    }
    return true;
}

std::uint32_t le32(const u8* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<std::uint32_t>(p[3]) << 24); }

// FCEUX savestate ("FCSX"): 16-byte header, then (usually zlib-compressed) sections of chunks.
// Section 1 (CPU) holds the 2 KB "RAM" chunk.
bool savestateRam(const std::vector<u8>& st, std::vector<u8>& ram) {
    if (st.size() < 16 || std::memcmp(st.data(), "FCSX", 4) != 0) return false;
    const std::uint32_t total = le32(&st[4]), comp = le32(&st[12]);
    std::vector<u8> data;
    if (comp == 0xFFFFFFFFu) {
        data.assign(st.begin() + 16, st.end());
    } else {
        if (total > (64u << 20)) return false;
        data.resize(total);
        uLongf len = total;
        if (uncompress(data.data(), &len, st.data() + 16, static_cast<uLong>(st.size() - 16)) != Z_OK) return false;
        data.resize(len);
    }
    std::size_t p = 0;
    while (p + 5 <= data.size()) {
        const u8 type = data[p];
        const std::size_t size = le32(&data[p + 1]);
        p += 5;
        const std::size_t end = p + size;
        if (end > data.size()) return false;
        if (type == 1)
            for (std::size_t q = p; q + 8 <= end;) {
                const std::size_t n = le32(&data[q + 4]);
                if (std::memcmp(&data[q], "RAM\0", 4) == 0 && n == 0x800 && q + 8 + n <= end) {
                    ram.assign(data.begin() + static_cast<std::ptrdiff_t>(q + 8), data.begin() + static_cast<std::ptrdiff_t>(q + 8 + n));
                    return true;
                }
                q += 8 + n;
            }
        p = end;
    }
    return false;
}

}  // namespace

bool parseFm2(const std::string& text, Fm2Movie& out, std::string* error) {
    out = Fm2Movie{};
    std::istringstream in(text);
    std::string line;
    bool any = false, gamepad = true;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        if (line[0] == '|') {
            // |commands|port0|port1|port2|  port0 (gamepad): RLDUTSBA, '.' or ' ' = not pressed
            const std::size_t a = line.find('|', 1);
            if (a == std::string::npos) continue;
            if (std::atoi(line.c_str() + 1) & 3) ++out.resets;
            const std::size_t b = line.find('|', a + 1);
            const std::string pad = line.substr(a + 1, b == std::string::npos ? std::string::npos : b - a - 1);
            u8 v = 0;
            for (std::size_t i = 0; i < pad.size() && i < 8; ++i)
                if (pad[i] != '.' && pad[i] != ' ') v = static_cast<u8>(v | (1u << i));
            out.frames.push_back(v);
            any = true;
            continue;
        }
        const std::size_t sp = line.find(' ');
        const std::string key = line.substr(0, sp), value = sp == std::string::npos ? "" : line.substr(sp + 1);
        if (key == "port0" && value != "1") gamepad = false;
        if (key == "romFilename") out.romFilename = value;
        if (key == "savestate" && !value.empty()) {
            out.fromSavestate = true;
            std::vector<u8> st;
            bool ok = false;
            if (value.rfind("base64:", 0) == 0) ok = decodeBase64(value.substr(7), st);
            else if (value.rfind("0x", 0) == 0) ok = decodeHex(value.substr(2), st);
            if (ok) savestateRam(st, out.ram);
        }
    }
    if (!gamepad) {
        if (error) *error = "controller 1 of the movie is not a gamepad";
        return false;
    }
    if (!any) {
        if (error) *error = "no input frames (not an .fm2 movie?)";
        return false;
    }
    return true;
}

bool readFm2(const std::string& path, Fm2Movie& out, std::string* error) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        if (error) *error = "cannot open " + path;
        return false;
    }
    std::ostringstream s;
    s << f.rdbuf();
    return parseFm2(s.str(), out, error);
}

}  // namespace sol
