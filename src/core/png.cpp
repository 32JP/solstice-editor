#include "core/png.hpp"

#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace sol {

namespace {

std::uint32_t crc32(const std::uint8_t* data, std::size_t n, std::uint32_t crc = 0) {
    static const auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    crc = ~crc;
    for (std::size_t i = 0; i < n; ++i) crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

void put32(std::vector<std::uint8_t>& v, std::uint32_t x) {
    v.push_back(static_cast<std::uint8_t>(x >> 24));
    v.push_back(static_cast<std::uint8_t>(x >> 16));
    v.push_back(static_cast<std::uint8_t>(x >> 8));
    v.push_back(static_cast<std::uint8_t>(x));
}

void chunk(std::vector<std::uint8_t>& out, const char* type, const std::uint8_t* data, std::size_t size) {
    put32(out, static_cast<std::uint32_t>(size));
    const std::size_t start = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data, data + size);
    put32(out, crc32(out.data() + start, out.size() - start));
}

// Deflate (RFC 1951): LZ77 with hash chains, one block with the fixed Huffman codes.
class BitWriter {
public:
    explicit BitWriter(std::vector<std::uint8_t>& out) : out_(out) {}
    void bits(std::uint32_t value, int count) {  // LSB first
        acc_ |= static_cast<std::uint64_t>(value) << n_;
        n_ += count;
        while (n_ >= 8) {
            out_.push_back(static_cast<std::uint8_t>(acc_));
            acc_ >>= 8;
            n_ -= 8;
        }
    }
    void code(std::uint32_t value, int count) {  // Huffman codes go MSB first
        std::uint32_t r = 0;
        for (int i = 0; i < count; ++i) r |= ((value >> i) & 1u) << (count - 1 - i);
        bits(r, count);
    }
    void flush() {
        if (n_ > 0) out_.push_back(static_cast<std::uint8_t>(acc_));
        acc_ = 0;
        n_ = 0;
    }

private:
    std::vector<std::uint8_t>& out_;
    std::uint64_t acc_ = 0;
    int n_ = 0;
};

void literal(BitWriter& w, int v) {
    if (v < 144) w.code(static_cast<std::uint32_t>(0x30 + v), 8);
    else if (v < 256) w.code(static_cast<std::uint32_t>(0x190 + v - 144), 9);
    else if (v < 280) w.code(static_cast<std::uint32_t>(v - 256), 7);
    else w.code(static_cast<std::uint32_t>(0xC0 + v - 280), 8);
}

void match(BitWriter& w, int length, int distance) {
    static const int kLenBase[] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const int kLenExtra[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const int kDistBase[] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769,
                                    1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const int kDistExtra[] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    int l = 28;
    while (kLenBase[l] > length) --l;
    literal(w, 257 + l);
    if (kLenExtra[l]) w.bits(static_cast<std::uint32_t>(length - kLenBase[l]), kLenExtra[l]);
    int d = 29;
    while (kDistBase[d] > distance) --d;
    w.code(static_cast<std::uint32_t>(d), 5);
    if (kDistExtra[d]) w.bits(static_cast<std::uint32_t>(distance - kDistBase[d]), kDistExtra[d]);
}

std::vector<std::uint8_t> zlibCompress(const std::vector<std::uint8_t>& in) {
    constexpr int kWindow = 32768, kHashBits = 16, kMaxChain = 24, kMinMatch = 3, kMaxMatch = 258;
    std::vector<std::uint8_t> out = {0x78, 0x01};
    BitWriter w(out);
    w.bits(1, 1);  // final block
    w.bits(1, 2);  // fixed Huffman codes
    const std::size_t n = in.size();
    std::vector<std::int64_t> head(std::size_t{1} << kHashBits, -1);
    std::vector<std::int64_t> prev(kWindow, -1);
    auto hash = [&](std::size_t i) {
        const std::uint32_t v = static_cast<std::uint32_t>(in[i]) | static_cast<std::uint32_t>(in[i + 1]) << 8 |
                                static_cast<std::uint32_t>(in[i + 2]) << 16;
        return (v * 2654435761u) >> (32 - kHashBits);
    };
    auto insert = [&](std::size_t i) {
        if (i + kMinMatch > n) return;
        const std::uint32_t h = hash(i);
        prev[i % kWindow] = head[h];
        head[h] = static_cast<std::int64_t>(i);
    };
    std::size_t i = 0;
    while (i < n) {
        int bestLen = 0, bestDist = 0;
        if (i + kMinMatch <= n) {
            const std::size_t limit = std::min<std::size_t>(kMaxMatch, n - i);
            std::int64_t c = head[hash(i)];
            for (int chain = 0; c >= 0 && chain < kMaxChain; ++chain) {
                const std::size_t cand = static_cast<std::size_t>(c);
                if (i - cand > static_cast<std::size_t>(kWindow - 1)) break;
                if (in[cand + static_cast<std::size_t>(bestLen)] == in[i + static_cast<std::size_t>(bestLen)] || bestLen == 0) {
                    std::size_t len = 0;
                    while (len < limit && in[cand + len] == in[i + len]) ++len;
                    if (static_cast<int>(len) > bestLen) {
                        bestLen = static_cast<int>(len);
                        bestDist = static_cast<int>(i - cand);
                        if (len == limit) break;
                    }
                }
                const std::int64_t next = prev[cand % kWindow];
                if (next >= c) break;  // the slot was reused by a newer position
                c = next;
            }
        }
        if (bestLen >= kMinMatch) {
            match(w, bestLen, bestDist);
            for (int k = 0; k < bestLen; ++k) insert(i + static_cast<std::size_t>(k));
            i += static_cast<std::size_t>(bestLen);
        } else {
            literal(w, in[i]);
            insert(i);
            ++i;
        }
    }
    literal(w, 256);  // end of block
    w.flush();
    std::uint32_t a = 1, b = 0;
    for (std::size_t k = 0; k < n;) {  // Adler-32, in pieces short enough not to overflow
        const std::size_t end = std::min(n, k + 5552);
        for (; k < end; ++k) {
            a += in[k];
            b += a;
        }
        a %= 65521;
        b %= 65521;
    }
    put32(out, (b << 16) | a);
    return out;
}

int paeth(int a, int b, int c) {
    const int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

}  // namespace

bool writePng(const std::string& path, int width, int height, const std::vector<std::uint32_t>& pixels) {
    if (width <= 0 || height <= 0 || pixels.size() < static_cast<std::size_t>(width) * static_cast<std::size_t>(height)) return false;
    bool opaque = true;
    for (std::uint32_t p : pixels) opaque &= (p >> 24) == 0xFF;
    const std::size_t bpp = opaque ? 3 : 4, stride = static_cast<std::size_t>(width) * bpp;
    // Each row with the filter that leaves the smallest differences (the usual heuristic).
    std::vector<std::uint8_t> raw;
    raw.reserve(static_cast<std::size_t>(height) * (1 + stride));
    std::vector<std::uint8_t> row(stride), above(stride, 0), best(stride), trial(stride);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const std::uint32_t p = pixels[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)];
            std::uint8_t* d = &row[static_cast<std::size_t>(x) * bpp];
            d[0] = static_cast<std::uint8_t>(p >> 16);
            d[1] = static_cast<std::uint8_t>(p >> 8);
            d[2] = static_cast<std::uint8_t>(p);
            if (bpp == 4) d[3] = static_cast<std::uint8_t>(p >> 24);
        }
        long bestScore = -1;
        int bestFilter = 0;
        for (int f : {0, 1, 2, 4}) {
            long score = 0;
            for (std::size_t i = 0; i < stride; ++i) {
                const int a = i >= bpp ? row[i - bpp] : 0, b = above[i], c = i >= bpp ? above[i - bpp] : 0;
                const int pred = f == 0 ? 0 : f == 1 ? a : f == 2 ? b : paeth(a, b, c);
                trial[i] = static_cast<std::uint8_t>(row[i] - pred);
                score += trial[i] < 128 ? trial[i] : 256 - trial[i];
            }
            if (bestScore < 0 || score < bestScore) {
                bestScore = score;
                bestFilter = f;
                best.swap(trial);
            }
        }
        raw.push_back(static_cast<std::uint8_t>(bestFilter));
        raw.insert(raw.end(), best.begin(), best.end());
        above.swap(row);
    }
    const std::vector<std::uint8_t> z = zlibCompress(raw);

    std::vector<std::uint8_t> out = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    std::vector<std::uint8_t> ihdr;
    put32(ihdr, static_cast<std::uint32_t>(width));
    put32(ihdr, static_cast<std::uint32_t>(height));
    ihdr.insert(ihdr.end(), {8, static_cast<std::uint8_t>(opaque ? 2 : 6), 0, 0, 0});
    chunk(out, "IHDR", ihdr.data(), ihdr.size());
    constexpr std::size_t kChunk = 1 << 20;
    for (std::size_t pos = 0; pos < z.size(); pos += kChunk) chunk(out, "IDAT", z.data() + pos, std::min(kChunk, z.size() - pos));
    chunk(out, "IEND", nullptr, 0);
    std::ofstream f(std::filesystem::u8path(path), std::ios::binary);
    f.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
    return static_cast<bool>(f);
}

}  // namespace sol
