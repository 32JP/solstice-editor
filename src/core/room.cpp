#include "core/room.hpp"

#include <algorithm>
#include <bitset>
#include <cstdio>

namespace sol {

namespace {

constexpr ExitSide kExitOrder[kExitSideCount] = {ExitSide::Hole, ExitSide::Ceiling, ExitSide::NW,
                                                 ExitSide::NE,   ExitSide::SE,      ExitSide::SW};

bool isVertical(ExitSide s) { return s == ExitSide::Hole || s == ExitSide::Ceiling; }

class Reader {
public:
    Reader(const Rom& rom, int bank, u16 addr) : rom_(rom), bank_(bank), addr_(addr) {}
    bool next(u8& out) {
        if (addr_ < 0x8000u || addr_ > 0xFFFFu) return false;
        out = rom_.read(bank_, static_cast<u16>(addr_));
        ++addr_;
        return true;
    }
    template <std::size_t N>
    bool next(std::array<u8, N>& out) {
        for (auto& b : out)
            if (!next(b)) return false;
        return true;
    }
    u16 addr() const { return static_cast<u16>(addr_); }

private:
    const Rom& rom_;
    int bank_;
    unsigned addr_;
};

std::string hex(unsigned v, int w = 4) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "$%0*X", w, v);
    return buf;
}

}  // namespace

const char* exitSideName(ExitSide s) {
    switch (s) {
        case ExitSide::Hole: return "hole";
        case ExitSide::Ceiling: return "ceiling";
        case ExitSide::NW: return "NW";
        case ExitSide::NE: return "NE";
        case ExitSide::SE: return "SE";
        case ExitSide::SW: return "SW";
    }
    return "?";
}

u8 Room::exitMask() const {
    u8 m = static_cast<u8>(exitMaskExtra & 0xC0);
    for (int i = 0; i < kExitSideCount; ++i)
        if (exits[i].present) m |= exitBit(static_cast<ExitSide>(i));
    return m;
}

std::size_t Room::encodedSize() const {
    std::size_t n = 4 + 1 + sprites.size() * 5 + 4 + 9 + 1;
    for (const auto& e : exits) n += e.present ? 2 : 0;
    n += 1;
    for (const auto& b : blocks) n += b.isAuto() ? 4 : 16;
    n += 1;
    for (const auto& s : specials) n += s.hasExtraTiles() ? 40 : 16;
    return n;
}

std::size_t specialBlockOffset(const Room& room, std::size_t index) {
    std::size_t n = 4 + 1 + room.sprites.size() * 5 + 4 + 9 + 1;
    for (const auto& e : room.exits) n += e.present ? 2 : 0;
    n += 1;
    for (const auto& b : room.blocks) n += b.isAuto() ? 4 : 16;
    n += 1;
    for (std::size_t i = 0; i < index && i < room.specials.size(); ++i) n += specialBlockSize(room.specials[i]);
    return n;
}

RoomDims roomDims(u8 size) {
    // Mirrors "List of possible values for room stuff.txt" / tbl_C12C.
    static constexpr RoomDims kDims[kRoomSizeCount] = {
        {7, 7}, {7, 6}, {6, 7}, {7, 5}, {5, 7}, {7, 4}, {4, 7}, {7, 3}, {3, 7}, {6, 6}, {6, 5}, {5, 6}, {6, 4},
        {4, 6}, {6, 3}, {3, 6}, {5, 5}, {5, 4}, {4, 5}, {5, 3}, {3, 5}, {4, 4}, {4, 3}, {3, 4}, {3, 3},
    };
    return size < kRoomSizeCount ? kDims[size] : RoomDims{7, 7};
}

std::optional<Room> decodeRoom(const Rom& rom, int bank, u16 addr, u16* end, std::string* error) {
    Reader r(rom, bank, addr);
    Room room;
    auto fail = [&](const char* what) -> std::optional<Room> {
        if (error) *error = std::string("room at ") + hex(addr) + ": ran out of bank reading " + what;
        return std::nullopt;
    };

    if (!r.next(room.palette) || !r.next(room.size)) return fail("header");

    u8 count = 0;
    if (!r.next(count)) return fail("sprite count");
    if (count > 8) {
        if (error) *error = "room at " + hex(addr) + ": implausible sprite count " + hex(count, 2);
        return std::nullopt;
    }
    room.sprites.resize(count);
    for (auto& s : room.sprites)
        if (!r.next(s.id) || !r.next(s.xy) || !r.next(s.dirZ) || !r.next(s.palette)) return fail("sprites");

    if (!r.next(room.nwWallPattern) || !r.next(room.neWallPattern) || !r.next(room.nwWallGraphics) ||
        !r.next(room.neWallGraphics))
        return fail("walls");
    if (!r.next(room.secondaryFloor) || !r.next(room.primaryFloor) || !r.next(room.secondaryRows))
        return fail("floor");

    u8 mask = 0;
    if (!r.next(mask)) return fail("exit mask");
    room.exitMaskExtra = static_cast<u8>(mask & 0xC0);
    for (ExitSide side : kExitOrder) {
        if (!(mask & exitBit(side))) continue;
        Exit& e = room.exits[static_cast<int>(side)];
        e.present = true;
        bool ok = isVertical(side) ? (r.next(e.destination) && r.next(e.position))
                                   : (r.next(e.position) && r.next(e.destination));
        if (!ok) return fail("exits");
    }

    if (!r.next(count)) return fail("block count");
    room.blocks.resize(count);
    for (auto& b : room.blocks) {
        if (!r.next(b.graphics) || !r.next(b.xy) || !r.next(b.z) || !r.next(b.tileMode)) return fail("blocks");
        if (!b.isAuto() && !r.next(b.tiles)) return fail("block tiles");
    }

    if (!r.next(count)) return fail("special block count");
    room.specials.resize(count);
    for (auto& s : room.specials) {
        if (!r.next(s.graphics) || !r.next(s.xy) || !r.next(s.z) || !r.next(s.type) || !r.next(s.tiles))
            return fail("special blocks");
        if (s.hasExtraTiles() && (!r.next(s.priority) || !r.next(s.before))) return fail("disappearing block");
        s.objectsOverAfter = s.hasExtraTiles() && std::all_of(s.priority.begin(), s.priority.end(), [](u8 v) { return v == 0; });
    }

    if (end) *end = r.addr();
    return room;
}

std::vector<u8> encodeRoom(const Room& room) {
    std::vector<u8> out;
    out.reserve(room.encodedSize());
    auto put = [&](u8 v) { out.push_back(v); };
    auto putArr = [&](const auto& a) { out.insert(out.end(), a.begin(), a.end()); };

    putArr(room.palette);
    put(room.size);
    put(static_cast<u8>(room.sprites.size()));
    for (const auto& s : room.sprites) {
        put(s.id);
        put(s.xy);
        put(s.dirZ);
        putArr(s.palette);
    }
    put(room.nwWallPattern);
    put(room.neWallPattern);
    put(room.nwWallGraphics);
    put(room.neWallGraphics);
    put(room.secondaryFloor);
    put(room.primaryFloor);
    putArr(room.secondaryRows);
    put(room.exitMask());
    for (ExitSide side : kExitOrder) {
        const Exit& e = room.exits[static_cast<int>(side)];
        if (!e.present) continue;
        if (isVertical(side)) {
            put(e.destination);
            put(e.position);
        } else {
            put(e.position);
            put(e.destination);
        }
    }
    put(static_cast<u8>(room.blocks.size()));
    for (const auto& b : room.blocks) {
        put(b.graphics);
        put(b.xy);
        put(b.z);
        put(b.tileMode);
        if (!b.isAuto()) putArr(b.tiles);
    }
    put(static_cast<u8>(room.specials.size()));
    for (const auto& s : room.specials) {
        put(s.graphics);
        put(s.xy);
        put(s.z);
        put(s.type);
        putArr(s.tiles);
        if (s.hasExtraTiles()) {
            putArr(s.objectsOverAfter ? BlockTiles{} : s.priority);
            putArr(s.before);
        }
    }
    return out;
}

bool operator==(const Sprite& a, const Sprite& b) {
    return a.id == b.id && a.xy == b.xy && a.dirZ == b.dirZ && a.palette == b.palette;
}
bool operator==(const Exit& a, const Exit& b) {
    return a.present == b.present && (!a.present || (a.position == b.position && a.destination == b.destination));
}
bool operator==(const NormalBlock& a, const NormalBlock& b) {
    return a.graphics == b.graphics && a.xy == b.xy && a.z == b.z && a.tileMode == b.tileMode &&
           (a.isAuto() || a.tiles == b.tiles);
}
bool operator==(const SpecialBlock& a, const SpecialBlock& b) {
    return a.graphics == b.graphics && a.xy == b.xy && a.z == b.z && a.type == b.type && a.tiles == b.tiles &&
           (!a.hasExtraTiles() || (a.priority == b.priority && a.before == b.before && a.objectsOverAfter == b.objectsOverAfter)) &&
           a.lockTiles == b.lockTiles;
}
bool operator==(const Room& a, const Room& b) {
    return a.palette == b.palette && a.size == b.size && a.sprites == b.sprites &&
           a.nwWallPattern == b.nwWallPattern && a.neWallPattern == b.neWallPattern &&
           a.nwWallGraphics == b.nwWallGraphics && a.neWallGraphics == b.neWallGraphics &&
           a.secondaryFloor == b.secondaryFloor && a.primaryFloor == b.primaryFloor &&
           a.secondaryRows == b.secondaryRows && a.exitMaskExtra == b.exitMaskExtra && a.exits == b.exits &&
           a.blocks == b.blocks && a.specials == b.specials;
}

int exitAlongMax(u8 size, ExitSide side) {
    const RoomDims d = roomDims(size);
    const int len = (side == ExitSide::NE || side == ExitSide::SW) ? d.y : d.x;
    return len > 3 ? len - 3 : 0;
}

int wallBitCount(u8 size, bool ne) {
    const RoomDims d = roomDims(size);
    return ne ? d.y : d.x;
}

bool floorBitEditable(u8 size, int row, int col) {
    const RoomDims d = roomDims(size);
    return row > 0 && col > 0 && row < d.y - 1 && col < d.x - 1;
}

u8 floorRowMask(u8 size, int row) {
    u8 m = 0;
    for (int c = 0; c < 8; ++c)
        if (floorBitEditable(size, row, c)) m = static_cast<u8>(m | (0x80 >> c));
    return m;
}

bool hasHiddenFloorBits(const Room& r) {
    for (int row = 0; row < 7; ++row)
        if (r.secondaryRows[static_cast<std::size_t>(row)] & ~floorRowMask(r.size, row)) return true;
    return false;
}

void clearHiddenFloorBits(Room& r) {
    for (int row = 0; row < 7; ++row) {
        u8& b = r.secondaryRows[static_cast<std::size_t>(row)];
        b = static_cast<u8>(b & floorRowMask(r.size, row));
    }
}

bool isOriginalE5Floor(const Room& r) {
    const std::array<u8, 7> rows = {0x04, 0x44, 0x04, 0xFF, 0x00, 0x40, 0x00};
    return r.size == 0x13 && r.secondaryRows == rows;
}

SpecialUsage specialUsage(const Room& r) {
    SpecialUsage u;
    int offset = 1;  // after the count byte
    for (std::size_t i = 0; i < r.specials.size(); ++i) {
        const SpecialBlock& s = r.specials[i];
        const int typeByte = offset + 3;
        if (typeByte > kSpecialScanLastByte && u.firstUnchecked < 0) u.firstUnchecked = static_cast<int>(i);
        u.bytes = typeByte;
        offset += s.hasExtraTiles() ? 40 : 16;
        // The scan compares the whole type byte.
        u.disappearing += s.type == kSpecialDisappearing;
        u.appearing += s.type == kSpecialAppearing;
    }
    return u;
}

std::vector<std::string> specialLimitProblems(const Room& r) {
    std::vector<std::string> out;
    const SpecialUsage u = specialUsage(r);
    char buf[400];
    if (u.disappearing > kMaxDisappearing) {
        std::snprintf(buf, sizeof buf, "%d disappearing blocks: the game keeps track of %d. The 8th and later ones never disappear (they stay solid).",
                      u.disappearing, kMaxDisappearing);
        out.push_back(buf);
    }
    if (u.appearing > kMaxAppearing) {
        std::snprintf(buf, sizeof buf, "%d appearing blocks: only %d work. The green potion stops revealing them at the 8th, so the 9th and later ones never appear.",
                      u.appearing, kMaxAppearing);
        out.push_back(buf);
    }
    if (u.firstUnchecked >= 0) {
        bool better = false;  // would moving the disappearing blocks to the end help?
        {
            Room sorted = r;
            std::stable_partition(sorted.specials.begin(), sorted.specials.end(), [](const SpecialBlock& s) { return !s.hasExtraTiles(); });
            better = specialUsage(sorted).firstUnchecked < 0;
        }
        std::snprintf(buf, sizeof buf,
                      "Special block %d and later ones are never found by the game's check (it reads at most %d bytes of special "
                      "block data: 16 per block, 40 per disappearing block), so they act as plain solid blocks.%s",
                      u.firstUnchecked + 1, kSpecialScanLastByte + 1,
                      better ? " Putting the disappearing blocks last in the list makes them all fit." : "");
        out.push_back(buf);
    }
    return out;
}

std::vector<int> sortSpecialsForSpeed(Room& r) {
    auto rank = [](const SpecialBlock& s) {
        const int t = s.type & 7;
        if (s.hasExtraTiles()) return 5;  // disappearing ($04 exactly): last
        if (t <= kSpecialEscalatorNE) return 0;
        if (t == kSpecialSpikes) return 1;
        if (t == kSpecialTeleporter) return 2;
        if (t == kSpecialAppearing) return 3;
        return 4;
    };
    std::vector<int> order(r.specials.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = static_cast<int>(i);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        return rank(r.specials[static_cast<std::size_t>(a)]) < rank(r.specials[static_cast<std::size_t>(b)]);
    });
    bool same = true;
    for (std::size_t i = 0; i < order.size(); ++i) same &= order[i] == static_cast<int>(i);
    if (same) return {};
    std::vector<SpecialBlock> sorted;
    std::vector<int> newIndex(order.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
        sorted.push_back(r.specials[static_cast<std::size_t>(order[i])]);
        newIndex[static_cast<std::size_t>(order[i])] = static_cast<int>(i);
    }
    r.specials = std::move(sorted);
    return newIndex;
}

int firstLateSpecial(const Room& r, int late) {
    for (std::size_t i = static_cast<std::size_t>(std::max(late, 0)); i < r.specials.size(); ++i) {
        const int t = r.specials[i].type & 7;
        if (!r.specials[i].hasExtraTiles() && (t <= kSpecialEscalatorNE || t == kSpecialSpikes)) return static_cast<int>(i);
    }
    return -1;
}

bool specialFits(const Room& r, int index, u8 type, std::string* why) {
    Room after = r;
    const std::size_t i = static_cast<std::size_t>(std::max(index, 0));
    if (i < after.specials.size()) after.specials.at(i).type = type;
    else after.specials.emplace_back().type = type;
    const SpecialUsage before = specialUsage(r), u = specialUsage(after);
    char buf[300];
    if (type == kSpecialDisappearing && u.disappearing > kMaxDisappearing) {
        std::snprintf(buf, sizeof buf, "A room can have %d disappearing blocks: the game keeps track of no more.", kMaxDisappearing);
    } else if (type == kSpecialAppearing && u.appearing > kMaxAppearing) {
        std::snprintf(buf, sizeof buf, "A room can have %d appearing blocks: the green potion reveals no more.", kMaxAppearing);
    } else if (u.firstUnchecked >= 0 && (before.firstUnchecked < 0 || u.firstUnchecked < before.firstUnchecked)) {
        std::snprintf(buf, sizeof buf,
                      "No room in the special block data: the game reads at most %d bytes of it (16 per block, 40 per "
                      "disappearing block), and blocks past that act as plain solid blocks.",
                      kSpecialScanLastByte + 1);
    } else {
        return true;
    }
    if (why) *why = buf;
    return false;
}

}  // namespace sol
