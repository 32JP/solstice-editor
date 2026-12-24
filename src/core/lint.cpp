#include "core/lint.hpp"

#include "core/climber_routes.hpp"
#include "core/objects.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace sol {

namespace {

std::string fmt(const char* f, int a, int b = 0, int c = 0, int d = 0) {
    char buf[200];
    std::snprintf(buf, sizeof buf, f, a, b, c, d);
    return buf;
}

// The side you arrive through when taking an exit on `side`.
ExitSide opposite(ExitSide side) {
    switch (side) {
        case ExitSide::NW: return ExitSide::SE;
        case ExitSide::SE: return ExitSide::NW;
        case ExitSide::NE: return ExitSide::SW;
        case ExitSide::SW: return ExitSide::NE;
        case ExitSide::Hole: return ExitSide::Ceiling;
        case ExitSide::Ceiling: return ExitSide::Hole;
    }
    return side;
}

}  // namespace

std::vector<LintIssue> lintRoom(const RoomBank& bank, int roomId, const Rom* rom) {
    using L = LintIssue::Level;
    std::vector<LintIssue> out;
    const Room& r = bank.room(roomId);
    // Nobody plays in the cut-scene rooms: only what changes how they look matters there.
    const bool played = !isCutsceneRoom(roomId);
    const int teleporterRoomsMax = static_cast<int>(bank.teleporters.capacity);
    if (const int n = static_cast<int>(teleporterRooms(bank).size()); played && teleporterCount(r) && n > teleporterRoomsMax)
        out.push_back({L::Warning, fmt("%d rooms have a teleporter, but the table can link only %d.", n, teleporterRoomsMax)});

    if (r.size >= kRoomSizeCount) out.push_back({L::Error, fmt("Room size $%02X is outside the size table.", r.size)});
    const RoomDims d = roomDims(r.size);
    // The size table's first value runs along the high nibble, the second along the low nibble.
    auto outside = [&](u8 xy) { return (xy & 0x0F) >= d.y || (xy >> 4) >= d.x; };
    for (std::size_t i = 0; i < r.blocks.size(); ++i)
        if (outside(r.blocks[i].xy))
            out.push_back({L::Warning, fmt("Block %d is outside the %dx%d floor.", static_cast<int>(i + 1), d.x, d.y)});
    for (std::size_t i = 0; i < r.specials.size(); ++i)
        if (outside(r.specials[i].xy))
            out.push_back({L::Warning, fmt("Special block %d is outside the %dx%d floor.", static_cast<int>(i + 1), d.x, d.y)});
    for (std::size_t i = 0; i < r.blocks.size(); ++i)
        if (played && r.blocks[i].z > kMaxBlockZ && r.blocks[i].z < kVisualBlockZ)
            out.push_back({L::Warning, fmt("Block %d is above Z %d: it has no collision.", static_cast<int>(i + 1), kMaxBlockZ)});
    for (std::size_t i = 0; i < r.specials.size(); ++i)
        if (played && r.specials[i].z > kMaxSpecialZ)
            out.push_back({L::Warning, fmt("Special block %d is above Z %d: it acts as a solid block.", static_cast<int>(i + 1), kMaxSpecialZ)});
    for (std::size_t i = 0; i < r.specials.size(); ++i)
        if ((r.specials[i].type & kSpecialObjectPriority) && !specialAllowsObjectPriority(r.specials[i].type))
            out.push_back({L::Error, fmt("Special block %d: object priority ($40) on a disappearing or appearing block; the game "
                                         "does not recognise the block (it acts solid, and a disappearing one breaks the blocks after it).",
                                         static_cast<int>(i + 1))});
    if (played)
        for (const std::string& p : specialLimitProblems(r)) out.push_back({L::Error, p});
    for (ExitSide side : {ExitSide::NW, ExitSide::NE, ExitSide::SE, ExitSide::SW}) {
        const Exit& e = r.exits[static_cast<std::size_t>(side)];
        if (!e.present) continue;
        if (played && (e.position >> 3) > kMaxExitZ)
            out.push_back({L::Warning, std::string(exitSideName(side)) + fmt(" exit is above Z %d: Shadax cannot reach it.", kMaxExitZ)});
        if ((e.position & 7) > exitAlongMax(r.size, side))
            out.push_back({L::Warning, std::string(exitSideName(side)) +
                                           fmt(" exit is outside the room (along %d, max %d).", e.position & 7, exitAlongMax(r.size, side))});
    }
    if (r.sprites.size() > 3)
        out.push_back({L::Error, fmt("%d objects; the game has slots for 3.", static_cast<int>(r.sprites.size()))});
    if (rom && bank.routes.loaded && played)
        for (std::size_t i = 0; i < r.sprites.size(); ++i) {
            // The game looks for the entry without stopping at the end of the route.
            const ObjectInfo info = objectInfo(*rom, r.sprites[i].id, bank.objectEdits);
            if (info.move != ObjMove::Climber || info.route < 0 || info.route >= kRouteCount) continue;
            const int dir = (r.sprites[i].dirZ >> 4) & 3;
            const auto& route = bank.routes.route(info.route);
            if (std::any_of(route.begin(), route.end(), [&](const RouteEntry& e) { return e.dir == dir; })) continue;
            static const char* const kDirs[4] = {"SE", "SW", "NW", "NE"};
            out.push_back({L::Error, fmt("Object %d: climber route $%02X has no ", static_cast<int>(i + 1), info.route) +
                                         (route.empty() ? std::string("entries") : std::string(kDirs[dir]) + " entry to start with") +
                                         ": the climber goes astray and can freeze the game."});
        }
    if (const int n = played ? teleporterCount(r) : 0; n > 1)
        out.push_back({L::Warning, fmt("%d teleporters in this room: the game sends all of them to the same place.", n)});
    else if (n == 1 && bank.teleporters.loaded && teleporterPairOf(bank, bank.teleporters, roomId) < 0)
        out.push_back({L::Info, "The teleporter is not in the teleporter table: it does nothing."});
    for (const auto& a : teleporterArrivals(bank, bank.teleporters, roomId)) {
        const TeleporterEntry& e = bank.teleporters.entries[static_cast<std::size_t>(a.entry)];
        const std::string by = fmt(" (by teleporter from $%02X).", a.from);
        if (a.movable && (e.x < 8 || e.y < 8 || e.x >= 16 * roomDims(r.size).x || e.y >= 16 * roomDims(r.size).y))
            out.push_back({L::Error, "Shadax arrives outside the room" + by});
        std::string what;
        if (rom && arrivalConflicts(*rom, r, e, &what)) out.push_back({L::Error, "Shadax arrives inside " + what + by});
        if (!a.movable) continue;
        int top = -1;
        bool spikes = false;
        auto under = [&](u8 xy, int z, bool deadly) {
            if (std::abs((xy >> 4) * 16 + 12 - e.x) >= 12 || std::abs((xy & 0x0F) * 16 + 12 - e.y) >= 12 || 16 + 8 * z > e.z || z < top) return;
            spikes = deadly;
            top = z;
        };
        for (const auto& b : r.blocks)
            if (b.z <= kMaxBlockZ) under(b.xy, b.z, false);
        for (const auto& b : r.specials) under(b.xy, b.z, (b.type & 7) == kSpecialSpikes);
        if (spikes) out.push_back({L::Warning, "Shadax arrives above large spikes" + by});
    }
    int manual = 0;
    for (const auto& b : r.blocks) manual += b.isAuto() ? 0 : 1;
    const int autoBlocks = static_cast<int>(r.blocks.size()) - manual;
    if (autoBlocks > 16)
        out.push_back({L::Info, fmt("%d blocks use automatic tiles; many auto blocks can run out of CHR tiles. "
                                    "Check the render for garbled graphics.", autoBlocks)});

    for (int s = 0; s < kExitSideCount; ++s) {
        const Exit& e = r.exits[static_cast<std::size_t>(s)];
        if (!e.present || !played) continue;
        const auto side = static_cast<ExitSide>(s);
        if (e.destination == 0xFE) continue;  // final cut-scene
        if (e.destination >= RoomBankLayout::kRoomCount) {
            out.push_back({L::Error, std::string(exitSideName(side)) + fmt(" exit leads to room $%02X, which does not exist.", e.destination)});
            continue;
        }
        const Room& dest = bank.room(e.destination);
        const Exit& back = dest.exits[static_cast<std::size_t>(opposite(side))];
        if (!back.present || back.destination != roomId)
            out.push_back({L::Info, std::string(exitSideName(side)) +
                                        fmt(" exit to $%02X has no matching exit back (one-way).", e.destination)});
    }

    // Objects: usable IDs, unique items and credits.
    for (std::size_t i = 0; i < r.sprites.size(); ++i) {
        const u8 id = r.sprites[i].id;
        if (!objectPlaceable(id))
            out.push_back({L::Warning, fmt("Object %d uses ID $%02X, which crashes or glitches the game.", static_cast<int>(i + 1), id)});
        const bool credit = id >= 0xEB && id <= 0xF2;
        const bool item = (id >= 0xC0 && id <= 0xD0) || (id >= 0xD5 && id <= 0xDA) || (id >= 0xDB && id <= 0xEA);
        if (!credit && !item) continue;
        std::vector<int> others;
        std::vector<bool> seen(bank.rooms.size(), false);
        for (int other = 0; other < RoomBankLayout::kRoomCount; ++other) {
            const auto idx = static_cast<std::size_t>(bank.idToRoom[static_cast<std::size_t>(other)]);
            if (seen[idx]) continue;
            seen[idx] = true;
            const Room& o = bank.rooms[idx];
            for (std::size_t k = 0; k < o.sprites.size(); ++k)
                if (o.sprites[k].id == id && !(idx == static_cast<std::size_t>(bank.idToRoom[static_cast<std::size_t>(roomId)]) && k == i)) {
                    others.push_back(other);
                    break;
                }
        }
        if (others.empty()) continue;
        std::string list;
        for (int o : others) list += fmt(" $%02X", o);
        if (credit)
            out.push_back({L::Error, fmt("Credit %d is placed more than once (also in", id - 0xEB + 1) + list +
                                         "); each credit must exist once, its checkpoint is not updated."});
        else
            out.push_back({L::Info, fmt("Object %d ($%02X) is also placed in", static_cast<int>(i + 1), id) + list +
                                        ": collecting one removes the others."});
    }

    if (bank.usedBytes() > bank.capacity)
        out.push_back({L::Error, fmt("Room data is %d bytes over the space available in bank 3.",
                                     static_cast<int>(bank.usedBytes() - bank.capacity))});
    return out;
}

}  // namespace sol
