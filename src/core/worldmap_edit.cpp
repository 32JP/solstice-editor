#include "core/worldmap_edit.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <deque>

#include "core/triggers.hpp"

namespace sol {

namespace {

constexpr ExitSide kSides[] = {ExitSide::NW, ExitSide::NE, ExitSide::SE, ExitSide::SW};

Exit& exitOf(Room& r, ExitSide s) { return r.exits[static_cast<std::size_t>(s)]; }
const Exit& exitOf(const Room& r, ExitSide s) { return r.exits[static_cast<std::size_t>(s)]; }
bool alongLo(ExitSide s) { return s == ExitSide::NE || s == ExitSide::SW; }  // the wall runs along lo

int target(const RoomBank& bank, const Exit& e) {
    return e.present && e.destination < RoomBankLayout::kRoomCount ? mapRoomId(bank, e.destination) : -1;
}

Room& changed(RoomChanges& c, const RoomBank& bank, int id) { return c.emplace(id, bank.room(id)).first->second; }

// Start of the hole on the map, along its wall.
int holeStart(const WorldMapRoom& m, const Room& r, ExitSide s) {
    const MapRect e = mapExitRect(r, s);
    return alongLo(s) ? m.lo + e.lo : m.hi + e.hi;
}

void setHoleStart(const WorldMapRoom& m, Room& r, ExitSide s, int start) {
    const int along = alongLo(s) ? (start - m.lo - 2) / 2 : (m.hi + m.lenHi - 4 - start) / 2;
    Exit& e = exitOf(r, s);
    e.position = static_cast<u8>((e.position & ~7u) | static_cast<unsigned>(std::clamp(along, 0, exitAlongMax(r.size, s))));
}

// Whether b lies right behind wall `s` of a, and the positions an exit between them can start at (never
// the first or last block of either wall).
bool adjacent(const WorldMapRoom& a, ExitSide s, const WorldMapRoom& b) {
    switch (s) {
        case ExitSide::NW: return b.lo + b.lenLo + 2 == a.lo;
        case ExitSide::SE: return a.lo + a.lenLo + 2 == b.lo;
        case ExitSide::NE: return b.hi + b.lenHi + 2 == a.hi;
        default: return a.hi + a.lenHi + 2 == b.hi;
    }
}

void sharedWall(const WorldMapRoom& a, const WorldMapRoom& b, ExitSide s, int& first, int& last) {
    const bool l = alongLo(s);
    first = std::max(l ? a.lo : a.hi, l ? b.lo : b.hi) + 2;
    last = std::min(l ? a.lo + a.lenLo : a.hi + a.lenHi, l ? b.lo + b.lenLo : b.hi + b.lenHi) - 4;
}

std::string idText(int id) {
    char b[8];
    std::snprintf(b, sizeof b, "$%02X", id);
    return b;
}

bool isPlaceholder(const Room& r) { return r == blankRoom(); }

void setLens(const RoomBank& bank, WorldMapRoom& m) {
    const RoomDims d = roomDims(bank.room(m.id).size);
    m.lenLo = 2 * d.y;
    m.lenHi = 2 * d.x;
}

WorldMapRoom behind(const RoomBank& bank, const WorldMapRoom& from, ExitSide s, int to) {
    const ExitSide back = oppositeSide(s);
    WorldMapRoom m;
    m.id = to;
    setLens(bank, m);
    m.lo = s == ExitSide::SE ? from.lo + from.lenLo + 2 : s == ExitSide::NW ? from.lo - 2 - m.lenLo : 0;
    m.hi = s == ExitSide::SW ? from.hi + from.lenHi + 2 : s == ExitSide::NE ? from.hi - 2 - m.lenHi : 0;
    const int d = holeStart(from, bank.room(from.id), s) - holeStart(m, bank.room(to), back);
    (alongLo(s) ? m.lo : m.hi) += d;
    return m;
}

}  // namespace

ExitSide oppositeSide(ExitSide s) {
    switch (s) {
        case ExitSide::NW: return ExitSide::SE;
        case ExitSide::SE: return ExitSide::NW;
        case ExitSide::NE: return ExitSide::SW;
        default: return ExitSide::NE;
    }
}

void applyRoomChanges(RoomBank& bank, const RoomChanges& changes) {
    for (const auto& c : changes) bank.room(c.first) = c.second;
}

bool mutualExit(const RoomBank& bank, int id, ExitSide side, int* other) {
    const int to = target(bank, exitOf(bank.room(id), side));
    if (to < 0 || to == id) return false;
    if (target(bank, exitOf(bank.room(to), oppositeSide(side))) != id) return false;
    if (other) *other = to;
    return true;
}

// --- MapLayout -----------------------------------------------------------------------------------

void MapLayout::start(const RoomBank& bank, int root) {
    rooms_ = buildWorldMap(bank, root).rooms;
    removed_.clear();
}

const WorldMapRoom* MapLayout::find(int id) const {
    for (const auto& r : rooms_)
        if (r.id == id) return &r;
    return nullptr;
}

void MapLayout::place(const WorldMapRoom& m) {
    removed_.erase(std::remove_if(removed_.begin(), removed_.end(), [&](const auto& r) { return r.id == m.id; }), removed_.end());
    for (auto& r : rooms_)
        if (r.id == m.id) {
            r = m;
            return;
        }
    rooms_.push_back(m);
}

void MapLayout::remove(int id) {
    for (auto it = rooms_.begin(); it != rooms_.end(); ++it)
        if (it->id == id) {
            removed_.push_back(*it);
            rooms_.erase(it);
            return;
        }
}

std::vector<int> MapLayout::group(const RoomBank& bank, int id) const {
    std::vector<int> ids{id};
    for (std::size_t i = 0; i < ids.size(); ++i)
        for (ExitSide s : kSides) {
            int to = -1;
            if (mutualExit(bank, ids[i], s, &to) && find(to) && std::find(ids.begin(), ids.end(), to) == ids.end()) ids.push_back(to);
        }
    return ids;
}

std::vector<int> MapLayout::mainGroup(const RoomBank& bank, int prefer) const {
    std::vector<int> best;
    if (find(prefer)) best = group(bank, prefer);
    std::vector<int> seen = best;
    for (const auto& r : rooms_) {
        if (std::find(seen.begin(), seen.end(), r.id) != seen.end()) continue;
        const std::vector<int> g = group(bank, r.id);
        seen.insert(seen.end(), g.begin(), g.end());
        if (g.size() > best.size()) best = g;
    }
    return best;
}

void MapLayout::sync(const RoomBank& bank, int root) {
    // A removed room is back (undo), or a room is a removed one again (redo).
    for (std::size_t i = 0; i < removed_.size();) {
        if (isPlaceholder(bank.room(removed_[i].id))) {
            const int id = removed_[i].id;
            rooms_.erase(std::remove_if(rooms_.begin(), rooms_.end(), [&](const auto& r) { return r.id == id; }), rooms_.end());
        } else if (!find(removed_[i].id)) {
            rooms_.push_back(removed_[i]);
        }
        ++i;
    }
    std::vector<WorldMapRoom> out;
    auto have = [&](const std::vector<WorldMapRoom>& v, int id) {
        return std::find_if(v.begin(), v.end(), [&](const auto& r) { return r.id == id; });
    };
    auto layGroup = [&](const WorldMapRoom& first) {
        std::vector<WorldMapRoom> g{first};
        setLens(bank, g[0]);
        for (std::size_t i = 0; i < g.size(); ++i)
            for (ExitSide s : kSides) {
                int to = -1;
                if (!mutualExit(bank, g[i].id, s, &to) || have(g, to) != g.end()) continue;
                const WorldMapRoom from = g[i];
                g.push_back(behind(bank, from, s, to));
            }
        // Where most of its rooms are now; on a tie the opened room decides.
        std::map<std::pair<int, int>, int> votes;
        for (const auto& r : g)
            if (const WorldMapRoom* o = find(r.id)) votes[{o->lo - r.lo, o->hi - r.hi}] += r.id == root ? 3 : 2;
        std::pair<int, int> best{0, 0};
        int n = 0;
        for (const auto& v : votes)
            if (v.second > n) n = v.second, best = v.first;
        for (auto& r : g) {
            r.lo += best.first;
            r.hi += best.second;
            out.push_back(r);
        }
    };
    for (const auto& r : rooms_)
        if (have(out, r.id) == out.end()) layGroup(r);
    // Rooms one-way exits lead to.
    for (std::size_t i = 0; i < out.size(); ++i)
        for (ExitSide s : kSides) {
            const int to = target(bank, exitOf(bank.room(out[i].id), s));
            if (to < 0 || have(out, to) != out.end()) continue;
            const WorldMapRoom from = out[i];
            layGroup(behind(bank, from, s, to));
        }
    rooms_ = std::move(out);
}

// --- Placing -------------------------------------------------------------------------------------

bool mapRoomsOverlap(const WorldMapRoom& a, const WorldMapRoom& b) {
    return a.lo < b.lo + b.lenLo + 2 && b.lo < a.lo + a.lenLo + 2 && a.hi < b.hi + b.lenHi + 2 && b.hi < a.hi + a.lenHi + 2;
}

bool mapOverlapsAny(const std::vector<WorldMapRoom>& rooms, const WorldMapRoom& m, const std::vector<int>& ignore) {
    return std::any_of(rooms.begin(), rooms.end(), [&](const auto& r) {
        return r.id != m.id && std::find(ignore.begin(), ignore.end(), r.id) == ignore.end() && mapRoomsOverlap(r, m);
    });
}

std::optional<RoomChanges> mapPlaceRoom(const RoomBank& bank, const std::vector<WorldMapRoom>& rooms, const WorldMapRoom& t) {
    if (mapOverlapsAny(rooms, t)) return std::nullopt;
    RoomChanges c;
    Room& r = changed(c, bank, t.id);
    r.size = roomSizeFor(t.lenLo / 2, t.lenHi / 2);
    for (ExitSide s : kSides) {
        Exit& e = exitOf(r, s);
        if (!e.present) continue;
        int to = -1;
        const bool linked = mutualExit(bank, t.id, s, &to);
        const auto n = std::find_if(rooms.begin(), rooms.end(), [&](const auto& x) { return x.id == to; });
        if (!linked || n == rooms.end()) {
            e.position = static_cast<u8>((e.position & ~7u) | static_cast<unsigned>(std::min(e.position & 7, exitAlongMax(r.size, s))));
            continue;
        }
        int first = 0, last = 0;
        sharedWall(t, *n, s, first, last);
        if (!adjacent(t, s, *n) || first > last) return std::nullopt;
        // The opening stays where it is on the map as long as it can.
        const int start = std::clamp(holeStart(*n, bank.room(to), oppositeSide(s)), first, last);
        setHoleStart(t, r, s, start);
        setHoleStart(*n, changed(c, bank, to), oppositeSide(s), start);
    }
    return c;
}

WorldMapRoom mapMoveRoom(const RoomBank& bank, const std::vector<WorldMapRoom>& rooms, const WorldMapRoom& wanted, RoomChanges* changes) {
    const auto it = std::find_if(rooms.begin(), rooms.end(), [&](const auto& x) { return x.id == wanted.id; });
    if (it == rooms.end()) return wanted;
    const WorldMapRoom from = *it;
    WorldMapRoom best = from;
    auto dist = [&](const WorldMapRoom& m) { return std::abs(m.lo - wanted.lo) + std::abs(m.hi - wanted.hi); };
    if (changes) changes->clear();
    // A linked room only has a few places to go: at most 5 blocks along one axis.
    for (int dl = -12; dl <= 12; dl += 2)
        for (int dh = -12; dh <= 12; dh += 2) {
            WorldMapRoom m = from;
            m.lo += dl;
            m.hi += dh;
            if (dist(m) >= dist(best)) continue;
            if (const auto c = mapPlaceRoom(bank, rooms, m)) {
                best = m;
                if (changes) *changes = *c;
            }
        }
    return best;
}

WorldMapRoom mapResizeRoom(const RoomBank& bank, const std::vector<WorldMapRoom>& rooms, int id, ExitSide side, int wall, RoomChanges* changes) {
    const auto it = std::find_if(rooms.begin(), rooms.end(), [&](const auto& x) { return x.id == id; });
    if (it == rooms.end()) return {};
    const WorldMapRoom from = *it;
    WorldMapRoom best = from;
    if (changes) changes->clear();
    int bestDist = 1 << 20;
    for (int len = 6; len <= 14; len += 2) {
        WorldMapRoom m = from;
        int edge = 0;
        switch (side) {
            case ExitSide::NW: m.lo = from.lo + from.lenLo - len, m.lenLo = len, edge = m.lo; break;
            case ExitSide::SE: m.lenLo = len, edge = m.lo + len; break;
            case ExitSide::NE: m.hi = from.hi + from.lenHi - len, m.lenHi = len, edge = m.hi; break;
            default: m.lenHi = len, edge = m.hi + len; break;
        }
        const bool same = m.lenLo == from.lenLo && m.lenHi == from.lenHi;
        const int d = std::abs(edge - wall);
        if (d > bestDist || (d == bestDist && !same)) continue;
        const auto c = same ? std::optional<RoomChanges>(RoomChanges{}) : mapPlaceRoom(bank, rooms, m);
        if (!c) continue;
        best = m;
        bestDist = d;
        if (changes) *changes = *c;
    }
    return best;
}

// --- Exits ---------------------------------------------------------------------------------------

std::optional<RoomChanges> mapMoveExit(const RoomBank& bank, const std::vector<WorldMapRoom>& rooms, int id, ExitSide side, int start) {
    auto at = [&](int i) { return std::find_if(rooms.begin(), rooms.end(), [&](const auto& x) { return x.id == i; }); };
    const auto m = at(id);
    if (m == rooms.end()) return std::nullopt;
    RoomChanges c;
    int to = -1, first = 0, last = 0;
    if (!mutualExit(bank, id, side, &to)) {
        sharedWall(*m, *m, side, first, last);
        setHoleStart(*m, changed(c, bank, id), side, std::clamp(start, first, last));
        return c;
    }
    const auto n = at(to);
    if (n == rooms.end()) return std::nullopt;
    sharedWall(*m, *n, side, first, last);
    if (!adjacent(*m, side, *n) || first > last) return std::nullopt;
    start = std::clamp(start, first, last);
    setHoleStart(*m, changed(c, bank, id), side, start);
    setHoleStart(*n, changed(c, bank, to), oppositeSide(side), start);
    return c;
}

RoomChanges mapRemoveExit(const RoomBank& bank, int id, ExitSide side) {
    RoomChanges c;
    int to = -1;
    if (mutualExit(bank, id, side, &to)) exitOf(changed(c, bank, to), oppositeSide(side)) = Exit{};
    exitOf(changed(c, bank, id), side) = Exit{};
    return c;
}

RoomChanges mapRemoveAllExits(const RoomBank& bank, int id) {
    RoomChanges c;
    for (int i = 0; i < RoomBankLayout::kRoomCount; ++i) {
        if (i != id && mapRoomId(bank, i) != i) continue;
        const Room& r = bank.room(i);
        for (std::size_t s = 0; s < r.exits.size(); ++s)
            if (r.exits[s].present && (i == id || target(bank, r.exits[s]) == id)) changed(c, bank, i).exits[s] = Exit{};
    }
    return c;
}

void mapRemoveRoom(RoomBank& bank, int id) {
    applyRoomChanges(bank, mapRemoveAllExits(bank, id));
    removeTeleporterPairsOf(bank, bank.teleporters, id);
    bank.room(id) = blankRoom();
    for (int a : bank.aliasesOf(id)) {
        TriggerTables& t = bank.triggers;
        for (auto* rules : {&t.exits, &t.objects})
            rules->erase(std::remove_if(rules->begin(), rules->end(), [&](const TriggerRule& x) { return x.room == a; }), rules->end());
        if (t.staff5Room == a) t.staff5Room = kNoRoom;
        if (t.staff6Room == a) t.staff6Room = kNoRoom;
    }
}

std::vector<MapLink> mapLinks(const RoomBank& bank, const std::vector<WorldMapRoom>& rooms, int id, ExitSide side) {
    std::vector<MapLink> out;
    const auto m = std::find_if(rooms.begin(), rooms.end(), [&](const auto& x) { return x.id == id; });
    if (m == rooms.end()) return out;
    for (const auto& n : rooms) {
        if (n.id == id || !adjacent(*m, side, n)) continue;
        MapLink l;
        l.id = n.id;
        sharedWall(*m, n, side, l.first, l.last);
        // Only rooms that really share some wall, corners not counted.
        if (l.last + 2 <= l.first - 2) continue;
        int to = -1;
        const Exit &a = exitOf(bank.room(id), side), &b = exitOf(bank.room(n.id), oppositeSide(side));
        auto wallTaken = [](int r, ExitSide s, const Exit& e) {
            return std::string("the ") + exitSideName(s) + " wall of room " + idText(r) + " already has an exit (to " + idText(e.destination) + ")";
        };
        if (mutualExit(bank, id, side, &to) && to == n.id) l.problem = "already linked";
        else if (a.present) l.problem = wallTaken(id, side, a);
        else if (b.present) l.problem = wallTaken(n.id, oppositeSide(side), b);
        else if (l.first > l.last) l.problem = "not enough room: exits can't be at the ends of a wall";
        out.push_back(l);
    }
    return out;
}

RoomChanges mapLinkRooms(const RoomBank& bank, const std::vector<WorldMapRoom>& rooms, int id, ExitSide side, const MapLink& link, int start) {
    RoomChanges c;
    start = std::clamp(start, link.first, link.last);
    for (const auto& m : rooms) {
        if (m.id != id && m.id != link.id) continue;
        const ExitSide s = m.id == id ? side : oppositeSide(side);
        Room& r = changed(c, bank, m.id);
        exitOf(r, s) = Exit{true, 0, static_cast<u8>(m.id == id ? link.id : id)};
        setHoleStart(m, r, s, start);
    }
    return c;
}

// --- Rooms ---------------------------------------------------------------------------------------

std::vector<MapCandidate> mapCandidates(const RoomBank& bank, const std::vector<WorldMapRoom>& shown) {
    std::vector<bool> linked(RoomBankLayout::kRoomCount, false), vertical(RoomBankLayout::kRoomCount, false);
    for (int i = 0; i < RoomBankLayout::kRoomCount; ++i) {
        if (mapRoomId(bank, i) != i) continue;
        const Room& r = bank.room(i);
        for (std::size_t s = 0; s < r.exits.size(); ++s) {
            if (!r.exits[s].present) continue;
            auto& v = static_cast<ExitSide>(s) == ExitSide::Hole || static_cast<ExitSide>(s) == ExitSide::Ceiling ? vertical : linked;
            v[static_cast<std::size_t>(i)] = true;
            if (const int to = target(bank, r.exits[s]); to >= 0) v[static_cast<std::size_t>(to)] = true;
        }
    }
    std::vector<MapCandidate> out;
    for (int i = 0; i < RoomBankLayout::kRoomCount; ++i) {
        const auto k = static_cast<std::size_t>(i);
        if (mapRoomId(bank, i) != i || linked[k]) continue;
        if (std::any_of(shown.begin(), shown.end(), [&](const auto& m) { return m.id == i; })) continue;
        out.push_back({i, isPlaceholder(bank.room(i)) && !vertical[k], vertical[k]});
    }
    return out;
}

ResizeLoss mapResizeContents(RoomBank& bank, int id, u8 newSize, int dLo, int dHi) {
    ResizeLoss loss;
    Room& r = bank.room(id);
    const std::vector<int> ids = bank.aliasesOf(id);
    const RoomDims d = roomDims(newSize), was = roomDims(r.size);
    r.size = newSize;
    // Returns false when it ends up outside; `unit` = nibbles per block. Things that were outside already
    // (nothing the game shows) stay as long as they fit a byte.
    auto shift = [&](u8& xy, int unit) {
        const int lo0 = xy & 0x0F, hi0 = xy >> 4, lo = lo0 + dLo * unit, hi = hi0 + dHi * unit;
        const bool wasIn = lo0 <= unit * (was.y - 1) && hi0 <= unit * (was.x - 1);
        const bool in = lo >= 0 && hi >= 0 && lo <= unit * (d.y - 1) && hi <= unit * (d.x - 1);
        if (!in && (wasIn || lo < 0 || hi < 0 || lo > 15 || hi > 15)) return false;
        xy = static_cast<u8>(hi << 4 | lo);
        return true;
    };
    auto& bl = r.blocks;
    for (std::size_t i = bl.size(); i-- > 0;)
        if (!shift(bl[i].xy, 1)) bl.erase(bl.begin() + static_cast<std::ptrdiff_t>(i)), ++loss.blocks;
    auto& sp = r.specials;
    const int teleporters = teleporterCount(r);
    for (std::size_t i = sp.size(); i-- > 0;)
        if (!shift(sp[i].xy, 1)) sp.erase(sp.begin() + static_cast<std::ptrdiff_t>(i)), ++loss.specials;
    if (teleporters && !teleporterCount(r)) removeTeleporterPairsOf(bank, bank.teleporters, id);
    if (bank.teleporters.loaded && !teleporterCount(r))  // where one-way teleporters lead
        for (std::size_t i = bank.teleporters.entries.size(); i-- > 0;) {
            auto& e = bank.teleporters.entries[i];
            if (std::find(ids.begin(), ids.end(), e.room) == ids.end()) continue;
            const int x = e.x + 16 * dHi, y = e.y + 16 * dLo;
            if (x >= 8 && y >= 8 && x < 16 * d.x && y < 16 * d.y) {
                e.x = static_cast<u8>(x);
                e.y = static_cast<u8>(y);
            } else {
                ++loss.arrivals;
                removeTeleporterPair(bank.teleporters, static_cast<int>(i / 2));
                i = i / 2 * 2;
            }
        }
    std::vector<int> map(r.sprites.size(), -1);
    std::vector<Sprite> kept;
    for (std::size_t i = 0; i < r.sprites.size(); ++i) {
        Sprite s = r.sprites[i];
        if (!shift(s.xy, 2)) {
            loss.objects += !isTriggeredDetonator(s.id);  // belongs to its detonator
            continue;
        }
        map[i] = static_cast<int>(kept.size());
        kept.push_back(s);
    }
    r.sprites = std::move(kept);
    if (bank.triggers.loaded) {
        remapObjectRules(bank.triggers, ids, map);
        syncDetonatorPairs(r, bank.triggers, ids);
    }
    // Secondary floor tiles.
    if (dLo || dHi) {
        std::array<u8, 7> rows{};
        for (int i = 0; i < 7; ++i) {
            if (i + dLo < 0 || i + dLo >= 7) continue;
            const unsigned b = r.secondaryRows[static_cast<std::size_t>(i)];
            rows[static_cast<std::size_t>(i + dLo)] = static_cast<u8>(dHi >= 0 ? b >> dHi : b << -dHi);
        }
        // A floor that uses one kind of tile has all bits set; keep that.
        if (r.primaryFloor != r.secondaryFloor) r.secondaryRows = rows;
        // Teleporters arrive at game coordinates (16 per block).
        if (bank.teleporters.loaded && teleporterCount(r))
            for (auto& e : bank.teleporters.entries)
                if (std::find(ids.begin(), ids.end(), e.room) != ids.end()) {
                    e.x = static_cast<u8>(std::clamp(e.x + 16 * dHi, 12, 16 * d.x - 4));
                    e.y = static_cast<u8>(std::clamp(e.y + 16 * dLo, 12, 16 * d.y - 4));
                }
    }
    syncTeleporterTable(bank, bank.teleporters);
    if (r.primaryFloor != r.secondaryFloor) clearHiddenFloorBits(r);
    return loss;
}

u8 roomSizeFor(int blocksLo, int blocksHi) {
    for (u8 s = 0; s < kRoomSizeCount; ++s) {
        const RoomDims d = roomDims(s);
        if (d.y == blocksLo && d.x == blocksHi) return s;
    }
    return 0x18;
}

}  // namespace sol
