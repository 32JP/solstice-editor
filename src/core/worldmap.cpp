#include "core/worldmap.hpp"

#include <cstdio>
#include <cstdlib>
#include <deque>

namespace sol {

namespace {

constexpr ExitSide kSides[] = {ExitSide::NW, ExitSide::NE, ExitSide::SE, ExitSide::SW};  // game order

ExitSide opposite(ExitSide s) {
    switch (s) {
        case ExitSide::NW: return ExitSide::SE;
        case ExitSide::SE: return ExitSide::NW;
        case ExitSide::NE: return ExitSide::SW;
        default: return ExitSide::NE;
    }
}

const Exit& exitOf(const Room& r, ExitSide s) { return r.exits[static_cast<std::size_t>(s)]; }

std::string idText(int id) {
    char b[8];
    std::snprintf(b, sizeof b, "$%02X", id);
    return b;
}

// Where the neighbour's floor goes so that its exit `back` meets this room's exit `side`.
WorldMapRoom placed(const WorldMapRoom& from, const Room& fr, ExitSide side, int id, const Room& to, ExitSide back) {
    const MapRect a = mapExitRect(fr, side), b = mapExitRect(to, back);
    WorldMapRoom m;
    m.id = id;
    m.lenLo = 2 * roomDims(to.size).y;
    m.lenHi = 2 * roomDims(to.size).x;
    const int dLo = side == ExitSide::SE ? 1 : side == ExitSide::NW ? -1 : 0;
    const int dHi = side == ExitSide::SW ? 1 : side == ExitSide::NE ? -1 : 0;
    m.lo = from.lo + a.lo + dLo - b.lo;
    m.hi = from.hi + a.hi + dHi - b.hi;
    return m;
}

}  // namespace

const WorldMapRoom* WorldMap::find(int id) const {
    for (const auto& r : rooms)
        if (r.id == id) return &r;
    return nullptr;
}

int mapRoomId(const RoomBank& bank, int id) { return bank.aliasesOf(id).front(); }

MapRect mapExitRect(const Room& r, ExitSide side) {
    const RoomDims d = roomDims(r.size);
    const int along = exitOf(r, side).position & 7;
    switch (side) {
        case ExitSide::NE: return {2 * along + 2, -1, 2, 1};
        case ExitSide::SW: return {2 * along + 2, 2 * d.x, 2, 1};
        // Counted from the SW end of the wall.
        case ExitSide::NW: return {-1, 2 * (d.x - 2 - along), 1, 2};
        case ExitSide::SE: return {2 * d.y, 2 * (d.x - 2 - along), 1, 2};
        default: return {};
    }
}

WorldMap buildWorldMap(const RoomBank& bank, int rootId) {
    WorldMap map;
    map.root = mapRoomId(bank, rootId);
    std::vector<int> canon(RoomBankLayout::kRoomCount);
    for (int i = 0; i < RoomBankLayout::kRoomCount; ++i) canon[static_cast<std::size_t>(i)] = mapRoomId(bank, i);
    std::vector<int> at(RoomBankLayout::kRoomCount, -1);  // index into map.rooms
    auto target = [&](const Room& r, ExitSide s) {
        const Exit& e = exitOf(r, s);
        return e.present && e.destination < RoomBankLayout::kRoomCount ? canon[e.destination] : -1;
    };
    auto add = [&](const WorldMapRoom& m) {
        at[static_cast<std::size_t>(m.id)] = static_cast<int>(map.rooms.size());
        map.rooms.push_back(m);
    };
    auto mutual = [&](int from, ExitSide s, int to) { return target(bank.room(to), opposite(s)) == from; };

    {
        const RoomDims d = roomDims(bank.room(map.root).size);
        add({map.root, 0, 0, 2 * d.y, 2 * d.x});
    }
    // Outwards through exits that lead both ways; only then through one-way ones, whose position is a guess.
    struct Link {
        int from;
        ExitSide side;
        int to;
    };
    std::deque<int> todo{map.root};
    std::deque<Link> oneWay;
    while (!todo.empty() || !oneWay.empty()) {
        if (todo.empty()) {
            const Link l = oneWay.front();
            oneWay.pop_front();
            if (at[static_cast<std::size_t>(l.to)] >= 0) continue;
            const WorldMapRoom from = map.rooms[static_cast<std::size_t>(at[static_cast<std::size_t>(l.from)])];
            // A missing exit counts as one in the corner of the wall.
            add(placed(from, bank.room(l.from), l.side, l.to, bank.room(l.to), opposite(l.side)));
            todo.push_back(l.to);
            continue;
        }
        const int id = todo.front();
        todo.pop_front();
        const WorldMapRoom from = map.rooms[static_cast<std::size_t>(at[static_cast<std::size_t>(id)])];
        const Room& r = bank.room(id);
        for (ExitSide s : kSides) {
            const int to = target(r, s);
            if (to < 0 || to == id) continue;
            if (!mutual(id, s, to)) {
                oneWay.push_back({id, s, to});
            } else if (at[static_cast<std::size_t>(to)] < 0) {
                add(placed(from, r, s, to, bank.room(to), opposite(s)));
                todo.push_back(to);
            }
        }
    }

    map.problems = findMapProblems(bank, map.rooms);
    return map;
}

std::vector<WorldMapProblem> findMapProblems(const RoomBank& bank, const std::vector<WorldMapRoom>& rooms) {
    using Kind = WorldMapProblem::Kind;
    WorldMap map;
    map.rooms = rooms;
    std::vector<int> at(RoomBankLayout::kRoomCount, -1);
    for (std::size_t i = 0; i < rooms.size(); ++i) at[static_cast<std::size_t>(rooms[i].id)] = static_cast<int>(i);
    auto target = [&](const Room& r, ExitSide s) {
        const Exit& e = exitOf(r, s);
        return e.present && e.destination < RoomBankLayout::kRoomCount ? mapRoomId(bank, e.destination) : -1;
    };
    auto mutual = [&](int from, ExitSide s, int to) { return target(bank.room(to), opposite(s)) == from; };
    for (const auto& m : map.rooms) {
        const Room& r = bank.room(m.id);
        for (ExitSide s : kSides) {
            const int to = target(r, s);
            if (to < 0) continue;
            const ExitSide back = opposite(s);
            const std::string name = std::string(exitSideName(s)) + " exit of room " + idText(m.id);
            if (to == m.id) {
                map.problems.push_back({Kind::NoWayBack, m.id, to, name + " leads back to the same room."});
                continue;
            }
            const Room& t = bank.room(to);
            if (!mutual(m.id, s, to)) {
                map.problems.push_back({Kind::NoWayBack, m.id, to,
                                        name + " leads to room " + idText(to) + ", which has no " + exitSideName(back) +
                                            " exit back."});
                continue;
            }
            // The game takes the first of the exits that lead back, whichever wall it is on.
            for (ExitSide f : kSides) {
                if (target(t, f) != m.id) continue;
                if (f != back)
                    map.problems.push_back({Kind::WrongWall, m.id, to,
                                            name + ": room " + idText(to) + " has more than one exit back, so the minimap lines up its " +
                                                exitSideName(f) + " exit instead of the " + exitSideName(back) + " one."});
                break;
            }
            if (s != ExitSide::NW && s != ExitSide::NE) continue;  // each pair of exits once
            if (at[static_cast<std::size_t>(to)] < 0) continue;
            const WorldMapRoom want = placed(m, r, s, to, t, back);
            const WorldMapRoom& is = map.rooms[static_cast<std::size_t>(at[static_cast<std::size_t>(to)])];
            const int dLo = is.lo - want.lo, dHi = is.hi - want.hi;
            if (!dLo && !dHi) continue;
            const bool sideways = s == ExitSide::NE || s == ExitSide::SW;
            const int along = std::abs(sideways ? dLo : dHi), apart = std::abs(sideways ? dHi : dLo);
            std::string by;
            auto blocks = [](int half) { return std::to_string(half / 2) + (half == 2 ? " block" : " blocks"); };
            if (along) by += blocks(along) + " along the wall";
            if (apart) by += std::string(along ? " and " : "") + blocks(apart) + (((sideways ? dHi : dLo) < 0) ? " too far apart" : " too close");
            map.problems.push_back({Kind::Misaligned, m.id, to,
                                    name + " and the " + exitSideName(back) + " exit of room " + idText(to) + " do not meet: off by " + by +
                                        " (room sizes or exit positions of the rooms around do not match)."});
        }
    }
    for (std::size_t i = 0; i < map.rooms.size(); ++i)
        for (std::size_t k = 0; k < i; ++k) {
            const WorldMapRoom &a = map.rooms[k], &b = map.rooms[i];
            // Walls included: one half block on every side.
            if (a.lo < b.lo + b.lenLo + 2 && b.lo < a.lo + a.lenLo + 2 && a.hi < b.hi + b.lenHi + 2 && b.hi < a.hi + a.lenHi + 2)
                map.problems.push_back({Kind::Overlap, a.id, b.id, "Rooms " + idText(a.id) + " and " + idText(b.id) + " overlap."});
        }
    return std::move(map.problems);
}

}  // namespace sol
