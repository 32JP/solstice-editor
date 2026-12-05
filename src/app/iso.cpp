#include "app/iso.hpp"

#include "core/layout.hpp"

namespace sol {

void IsoProjection::load(const Rom& rom) {
    for (int s = 0; s < kRoomSizeCount; ++s) {
        colBase_[static_cast<std::size_t>(s)] = rom.read(0, static_cast<u16>(addrOf(0, 0xC0FA) + s));
        rowBase_[static_cast<std::size_t>(s)] = rom.read(0, static_cast<u16>(addrOf(0, 0xC113) + s));
        const u16 e = static_cast<u16>(addrOf(0, 0xC12C) + s * 4);
        dims_[static_cast<std::size_t>(s)] = {rom.read(0, static_cast<u16>(e + 2)), rom.read(0, static_cast<u16>(e + 3))};
    }
}

RoomDims IsoProjection::dims(u8 size) const { return size < kRoomSizeCount ? dims_[size] : RoomDims{7, 7}; }

Vec2 IsoProjection::blockOrigin(u8 size, float lo, float hi, float z) const {
    const std::size_t s = size < kRoomSizeCount ? size : 0;
    const float col = 2.0f * (lo - hi) + static_cast<float>(colBase_[s]);
    const float row = lo + hi + static_cast<float>(rowBase_[s]) - z + 4.0f;
    return {col * 8.0f, row * 8.0f};
}

Vec2 IsoProjection::cellAt(u8 size, Vec2 p, float z) const {
    const std::size_t s = size < kRoomSizeCount ? size : 0;
    // Top-face centre of (lo, hi, z) is (8*(2(lo-hi)+C) + 16, 8*(lo+hi+R-z+4) + 8).
    const float u = (p.x - 16.0f) / 16.0f - static_cast<float>(colBase_[s]) / 2.0f;              // lo - hi
    const float v = (p.y - 8.0f) / 8.0f - static_cast<float>(rowBase_[s]) + z - 4.0f;            // lo + hi
    return {(u + v) / 2.0f, (v - u) / 2.0f};
}

std::array<Vec2, 6> IsoProjection::blockHexagon(u8 size, float lo, float hi, float z) const {
    const Vec2 o = blockOrigin(size, lo, hi, z);
    return {{{o.x + 16, o.y}, {o.x + 32, o.y + 8}, {o.x + 32, o.y + 16}, {o.x + 16, o.y + 24}, {o.x, o.y + 16}, {o.x, o.y + 8}}};
}

std::array<Vec2, 4> IsoProjection::cellDiamond(u8 size, float lo, float hi, float z) const {
    const Vec2 o = blockOrigin(size, lo, hi, z);
    return {{{o.x + 16, o.y}, {o.x + 32, o.y + 8}, {o.x + 16, o.y + 16}, {o.x, o.y + 8}}};
}

Vec2 IsoProjection::objectBoxOrigin(u8 size, float lo, float hi, float z) const {
    const std::size_t s = size < kRoomSizeCount ? size : 0;
    return {8.0f * colBase_[s] + 9.0f + 8.0f * (lo - hi), 8.0f * rowBase_[s] + 28.0f + 4.0f * (lo + hi) - 8.0f * z};
}

Vec2 IsoProjection::objectFoot(u8 size, float lo, float hi, float gameZ) const {
    // gameZ = z*8 + 8, and the box bottom (top + 32) is where the object stands.
    const Vec2 o = objectBoxOrigin(size, lo, hi, (gameZ - 8.0f) / 8.0f);
    return {o.x + 8.0f, o.y + 32.0f};
}

Vec2 IsoProjection::objectCellAt(u8 size, Vec2 p, float z) const {
    const std::size_t s = size < kRoomSizeCount ? size : 0;
    const float u = (p.x - (8.0f * colBase_[s] + 17.0f)) / 8.0f;               // lo - hi
    const float v = (p.y - (8.0f * rowBase_[s] + 44.0f) + 8.0f * z) / 4.0f;     // lo + hi
    return {(u + v) / 2.0f, (v - u) / 2.0f};
}

bool pointInPolygon(const Vec2* pts, int n, Vec2 p) {
    bool inside = false;
    for (int i = 0, j = n - 1; i < n; j = i++) {
        const Vec2 a = pts[i], b = pts[j];
        if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x) inside = !inside;
    }
    return inside;
}

}  // namespace sol
