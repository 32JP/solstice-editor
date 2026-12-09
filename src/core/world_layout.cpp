#include "core/world_layout.hpp"

#include <algorithm>
#include <array>
#include <deque>
#include <map>
#include <tuple>

namespace sol {

namespace {

int destinationOf(const RoomBank& bank, const Room& r, ExitSide s) {
    const Exit& e = r.exits[static_cast<std::size_t>(s)];
    return e.present && e.destination < RoomBankLayout::kRoomCount ? mapRoomId(bank, e.destination) : -1;
}

constexpr int kTugLimit = 8;

constexpr ExitSide kSides[] = {ExitSide::NW, ExitSide::NE, ExitSide::SE, ExitSide::SW};

using FloorTouch = std::function<bool(const WorldMapRoom& a, const WorldMapRoom& b)>;

std::array<int, 2> middle(const WorldMapRoom& m) {  // on screen, from the floor's origin
    return {4 * (2 * m.lo + m.lenLo - 2 * m.hi - m.lenHi), 2 * (2 * m.lo + m.lenLo + 2 * m.hi + m.lenHi)};
}

// Pulls the rooms of one floor apart. Each room hangs from the room it was reached from (breadth first, the way
// the minimap places them) across the wall between them, which gets `gap` extra half blocks. While two rooms
// touch, the wall on the path between them that pushes them apart best (the one that moves the fewest rooms)
// gets wider.
void spread(const RoomBank& bank, std::vector<WorldMapRoom>& rooms, int gap, const FloorTouch& touch) {
    struct Node {
        int parent = -1;
        bool wall = false;             // else: not reached through a link of this floor, fixed to the first room
        std::array<int, 2> dir{0, 0};  // half blocks per step (lo, hi)
        int amount = 0;                // extra half blocks
        int subtree = 1;
        std::array<int, 2> shift{0, 0};
    };
    const std::size_t n = rooms.size();
    if (n == 0) return;
    const std::vector<WorldMapRoom> original = rooms;
    std::vector<Node> nodes(n);
    std::vector<int> at(RoomBankLayout::kRoomCount, -1);
    for (std::size_t i = 0; i < n; ++i) at[static_cast<std::size_t>(rooms[i].id)] = static_cast<int>(i);
    std::vector<bool> done(n, false);
    done[0] = true;
    std::vector<int> order{0};
    for (std::size_t q = 0; q < order.size(); ++q) {
        const int i = order[q];
        for (ExitSide s : kSides) {
            const int to = destinationOf(bank, bank.room(rooms[static_cast<std::size_t>(i)].id), s);
            if (to < 0 || at[static_cast<std::size_t>(to)] < 0) continue;
            const int k = at[static_cast<std::size_t>(to)];
            if (done[static_cast<std::size_t>(k)]) continue;
            done[static_cast<std::size_t>(k)] = true;
            Node& nd = nodes[static_cast<std::size_t>(k)];
            nd.parent = i;
            nd.wall = true;
            nd.dir = {s == ExitSide::SE ? 1 : s == ExitSide::NW ? -1 : 0, s == ExitSide::SW ? 1 : s == ExitSide::NE ? -1 : 0};
            nd.amount = gap;
            order.push_back(k);
        }
    }
    // Rooms only reached through other floors' links (or one-way exits into this one) stay with the first room.
    for (std::size_t k = 1; k < n; ++k)
        if (!done[k]) {
            nodes[k].parent = 0;
            order.push_back(static_cast<int>(k));
        }
    for (std::size_t q = order.size(); q-- > 0;) {
        const Node& nd = nodes[static_cast<std::size_t>(order[q])];
        if (nd.parent >= 0) nodes[static_cast<std::size_t>(nd.parent)].subtree += nd.subtree;
    }
    auto place = [&] {
        for (int q : order) {
            Node& nd = nodes[static_cast<std::size_t>(q)];
            if (nd.parent >= 0) {
                const auto& p = nodes[static_cast<std::size_t>(nd.parent)].shift;
                nd.shift = {p[0] + nd.dir[0] * nd.amount, p[1] + nd.dir[1] * nd.amount};
            }
            rooms[static_cast<std::size_t>(q)].lo = original[static_cast<std::size_t>(q)].lo + nd.shift[0];
            rooms[static_cast<std::size_t>(q)].hi = original[static_cast<std::size_t>(q)].hi + nd.shift[1];
        }
    };
    struct Checked {
        bool valid = false, touch = false;
        std::array<int, 2> d{0, 0};
    };
    std::vector<Checked> checked(n * n);
    std::map<std::tuple<std::size_t, std::size_t, int>, int> used;  // per pair of rooms and wall: widenings
    for (int round = 0; round < 20000; ++round) {
        place();
        // A pair is checked again only when the distance between them changed.
        std::size_t a = n, b = n;
        for (std::size_t i = 0; i < n && a == n; ++i)
            for (std::size_t k = i + 1; k < n; ++k) {
                Checked& c = checked[i * n + k];
                const std::array<int, 2> d{rooms[k].lo - rooms[i].lo, rooms[k].hi - rooms[i].hi};
                if (!c.valid || c.d != d) {
                    c.valid = true;
                    c.d = d;
                    c.touch = touch(rooms[i], rooms[k]);
                }
                if (c.touch) {
                    a = i, b = k;
                    break;
                }
            }
        if (a == n) break;
        // The walls on the tree path between them: widening one moves its side of the path along its direction.
        std::vector<int> upA, upB;
        for (int x = static_cast<int>(a); x >= 0; x = nodes[static_cast<std::size_t>(x)].parent) upA.push_back(x);
        for (int x = static_cast<int>(b); x >= 0; x = nodes[static_cast<std::size_t>(x)].parent) upB.push_back(x);
        while (!upA.empty() && !upB.empty() && upA.back() == upB.back()) upA.pop_back(), upB.pop_back();
        const auto ca = middle(rooms[a]), cb = middle(rooms[b]);
        // In floor directions (lo, hi), 16 per half block: x = 8 (lo - hi), y = 4 (lo + hi).
        const long ax = cb[0] - ca[0], ay = cb[1] - ca[1];
        const std::array<long, 2> apart{ax + 2 * ay, 2 * ay - ax};
        int best = -1, bestRank = 0, bestSize = 0;
        long bestScore = 0;
        auto consider = [&](int x, int sign) {  // sign: how b moves relative to a when wall x widens
            const Node& nd = nodes[static_cast<std::size_t>(x)];
            if (!nd.wall) return;
            const long score = sign * (nd.dir[0] * apart[0] + nd.dir[1] * apart[1]);
            int rank = score <= 0 ? 0 : 1;  // pushing them together: only if nothing else can
            // Widened for this pair often already (and undone by another widening): the last choice.
            const auto u = used.find({a, b, x});
            if (u != used.end() && u->second >= kTugLimit) rank -= 2;
            bool better = best < 0 || rank > bestRank;
            if (!better && rank == bestRank)
                better = rank > 0 ? nd.subtree < bestSize || (nd.subtree == bestSize && score > bestScore) : score > bestScore;
            if (better) {
                best = x;
                bestRank = rank;
                bestScore = score;
                bestSize = nd.subtree;
            }
        };
        for (int x : upA) consider(x, -1);
        for (int x : upB) consider(x, 1);
        if (best < 0) break;  // nothing to widen
        ++used[{a, b, best}];
        nodes[static_cast<std::size_t>(best)].amount += 2;
    }
    place();
}

bool rectsTouch(const WorldMapRoom& a, const WorldMapRoom& b) {
    // Walls included: one half block on every side.
    return a.lo < b.lo + b.lenLo + 2 && b.lo < a.lo + a.lenLo + 2 && a.hi < b.hi + b.lenHi + 2 && b.hi < a.hi + a.lenHi + 2;
}

// Rooms drawn apart: the screen box of the floor diamond with walls (a room picture is at most 64 px taller).
bool boxesTouch(const WorldMapRoom& a, std::array<int, 2> oa, const WorldMapRoom& b, std::array<int, 2> ob) {
    auto box = [](const WorldMapRoom& m, std::array<int, 2> o) {
        return std::array<int, 4>{o[0] + 8 * (m.lo - m.hi - m.lenHi) - 8, o[1] + 4 * (m.lo + m.hi) - 64,
                                  o[0] + 8 * (m.lo + m.lenLo - m.hi) + 8, o[1] + 4 * (m.lo + m.lenLo + m.hi + m.lenHi) + 8};
    };
    const auto p = box(a, oa), q = box(b, ob);
    return p[0] < q[2] && q[0] < p[2] && p[1] < q[3] && q[1] < p[3];
}

FloorTouch floorTouch(const RoomsTouch& touch) {
    if (touch) return [touch](const WorldMapRoom& a, const WorldMapRoom& b) { return touch(a, {0, 0}, b, {0, 0}); };
    return rectsTouch;
}

}  // namespace

const WorldMapRoom* WorldLayout::find(int id) const {
    if (id < 0 || id >= static_cast<int>(floorOf.size()) || floorOf[static_cast<std::size_t>(id)] < 0) return nullptr;
    for (const auto& m : floors[static_cast<std::size_t>(floorOf[static_cast<std::size_t>(id)])].rooms)
        if (m.id == id) return &m;
    return nullptr;
}

std::vector<int> WorldStack::rooms() const {
    std::vector<int> out;
    for (const auto& p : parts)
        for (const auto& m : p.rooms) out.push_back(m.id);
    return out;
}

bool isPlaceholderRoom(const Room& r) { return r == blankRoom(); }

WorldLayout buildWorldLayout(const RoomBank& bank, int gap, const RoomsTouch& touch) {
    constexpr int kCount = RoomBankLayout::kRoomCount;
    WorldLayout out;
    std::vector<int> floorOf(kCount, -1);  // by map ID
    std::vector<bool> skip(kCount, false);
    for (int id = 0; id < kCount; ++id) skip[static_cast<std::size_t>(id)] = isPlaceholderRoom(bank.room(id));
    auto addFloor = [&](int root, int parent, int group) {
        const int index = static_cast<int>(out.floors.size());
        WorldFloor f;
        f.root = root;
        f.parent = parent;
        f.group = group;
        for (const auto& m : buildWorldMap(bank, root).rooms) {
            if (floorOf[static_cast<std::size_t>(m.id)] >= 0 || skip[static_cast<std::size_t>(m.id)]) continue;  // on an earlier floor
            floorOf[static_cast<std::size_t>(m.id)] = index;
            f.rooms.push_back(m);
        }
        out.floors.push_back(std::move(f));
        return index;
    };
    auto linked = [&](int a, int b) {
        return std::any_of(out.vertical.begin(), out.vertical.end(), [&](const WorldVerticalLink& l) {
            return (l.below == a && l.above == b) || (l.below == b && l.above == a);
        });
    };
    for (int start = 0; start < kCount; ++start) {
        const int root = mapRoomId(bank, start);
        if (floorOf[static_cast<std::size_t>(root)] >= 0 || skip[static_cast<std::size_t>(root)]) continue;
        const int group = out.groups++;
        std::deque<int> todo{addFloor(root, -1, group)};
        while (!todo.empty()) {
            const int f = todo.front();
            todo.pop_front();
            // Rooms are added while the list is read: index, not iterators.
            for (std::size_t i = 0; i < out.floors[static_cast<std::size_t>(f)].rooms.size(); ++i) {
                const int id = out.floors[static_cast<std::size_t>(f)].rooms[i].id;
                for (ExitSide s : {ExitSide::Hole, ExitSide::Ceiling}) {
                    const int to = destinationOf(bank, bank.room(id), s);
                    if (to < 0 || skip[static_cast<std::size_t>(to)] || floorOf[static_cast<std::size_t>(to)] == f) continue;
                    if (floorOf[static_cast<std::size_t>(to)] < 0) todo.push_back(addFloor(to, f, group));
                    if (!linked(id, to)) out.vertical.push_back(s == ExitSide::Ceiling ? WorldVerticalLink{id, to} : WorldVerticalLink{to, id});
                }
            }
        }
    }
    const FloorTouch ft = floorTouch(touch);
    for (auto& f : out.floors) spread(bank, f.rooms, gap, ft);
    out.floorOf.assign(kCount, -1);
    for (int id = 0; id < kCount; ++id) out.floorOf[static_cast<std::size_t>(id)] = floorOf[static_cast<std::size_t>(mapRoomId(bank, id))];
    return out;
}

std::vector<WorldStack> buildWorldStacks(const RoomBank& bank, const WorldLayout& layout, int gap, const RoomsTouch& touch) {
    constexpr int kCount = RoomBankLayout::kRoomCount;
    auto shown = [&](int id) { return id >= 0 && layout.floorOf[static_cast<std::size_t>(id)] >= 0; };
    // Hole/ceiling links between rooms: +1 to the room above.
    std::vector<std::vector<std::pair<int, int>>> vert(kCount);
    for (int id = 0; id < kCount; ++id) {
        if (mapRoomId(bank, id) != id || !shown(id)) continue;
        for (ExitSide s : {ExitSide::Hole, ExitSide::Ceiling}) {
            const int to = destinationOf(bank, bank.room(id), s);
            if (!shown(to) || to == id) continue;
            const int up = s == ExitSide::Ceiling ? 1 : -1;
            vert[static_cast<std::size_t>(id)].push_back({to, up});
            vert[static_cast<std::size_t>(to)].push_back({id, -up});
        }
    }
    const FloorTouch ft = floorTouch(touch);
    const RoomsTouch apart = touch ? touch : RoomsTouch(boxesTouch);
    std::vector<WorldStack> out;
    std::vector<bool> taken(kCount, false);
    for (int start = 0; start < kCount; ++start) {
        if (taken[static_cast<std::size_t>(start)] || vert[static_cast<std::size_t>(start)].empty()) continue;
        std::vector<int> group{start};
        taken[static_cast<std::size_t>(start)] = true;
        for (std::size_t q = 0; q < group.size(); ++q)
            for (const auto& [to, up] : vert[static_cast<std::size_t>(group[q])])
                if (!taken[static_cast<std::size_t>(to)]) {
                    taken[static_cast<std::size_t>(to)] = true;
                    group.push_back(to);
                }
        if (group.size() < 3) continue;  // two rooms over each other: not a tower
        std::vector<bool> inGroup(kCount, false);
        for (int r : group) inGroup[static_cast<std::size_t>(r)] = true;
        auto floorSize = [&](int id) { return layout.floors[static_cast<std::size_t>(layout.floorOf[static_cast<std::size_t>(id)])].rooms.size(); };
        WorldStack st;
        st.owner = group[0];
        for (int r : group)
            if (floorSize(r) > floorSize(st.owner) || (floorSize(r) == floorSize(st.owner) && r < st.owner)) st.owner = r;
        // From the owner: each room's level and the room it is stacked on.
        std::vector<int> order{st.owner}, from(kCount, -1), level(kCount, 0);
        std::vector<bool> seen(kCount, false);
        seen[static_cast<std::size_t>(st.owner)] = true;
        for (std::size_t q = 0; q < order.size(); ++q)
            for (const auto& [to, up] : vert[static_cast<std::size_t>(order[q])])
                if (!seen[static_cast<std::size_t>(to)]) {
                    seen[static_cast<std::size_t>(to)] = true;
                    from[static_cast<std::size_t>(to)] = order[q];
                    level[static_cast<std::size_t>(to)] = level[static_cast<std::size_t>(order[q])] + up;
                    order.push_back(to);
                }
        st.shaft = std::all_of(order.begin() + 1, order.end(), [&](int r) { return level[static_cast<std::size_t>(r)] < 0; });
        std::vector<int> partOf(kCount, -1);
        for (int r : order) {
            // The room and its side rooms that lead only back to it.
            const WorldMap wm = buildWorldMap(bank, r);
            WorldFloor p;
            p.root = r;
            p.rooms.push_back(*wm.find(r));
            for (ExitSide s : kSides) {
                const int x = destinationOf(bank, bank.room(r), s);
                if (!shown(x) || x == r || inGroup[static_cast<std::size_t>(x)] || !wm.find(x)) continue;
                if (std::any_of(p.rooms.begin(), p.rooms.end(), [&](const WorldMapRoom& m) { return m.id == x; })) continue;
                int back = 0;
                bool only = true;
                for (const Exit& e : bank.room(x).exits) {
                    if (!e.present) continue;
                    if (e.destination < kCount && mapRoomId(bank, e.destination) == r) ++back;
                    else only = false;
                }
                if (only && back > 0) p.rooms.push_back(*wm.find(x));
            }
            spread(bank, p.rooms, gap, ft);
            partOf[static_cast<std::size_t>(r)] = static_cast<int>(st.parts.size());
            st.parts.push_back(std::move(p));
            // Right over or under the room it is linked to, as close as nothing touches.
            std::array<int, 2> off{0, 0};
            if (const int f = from[static_cast<std::size_t>(r)]; f >= 0) {
                const int pf = partOf[static_cast<std::size_t>(f)];
                const WorldMapRoom& a = st.parts[static_cast<std::size_t>(pf)].rooms[0];
                const WorldMapRoom& b = st.parts.back().rooms[0];
                const auto ma = middle(a), mb = middle(b);
                const int dir = level[static_cast<std::size_t>(r)] > level[static_cast<std::size_t>(f)] ? -1 : 1;  // up the screen
                const auto& po = st.offset[static_cast<std::size_t>(pf)];
                off = {po[0] + ma[0] - mb[0], po[1] + ma[1] - mb[1] + dir * 2 * (a.lenLo + a.lenHi + b.lenLo + b.lenHi)};
                for (int step = 0; step < 4000; ++step) {
                    bool hit = false;
                    for (std::size_t k = 0; k + 1 < st.parts.size() && !hit; ++k)
                        for (const auto& m : st.parts[k].rooms)
                            for (const auto& o : st.parts.back().rooms)
                                if (apart(m, st.offset[k], o, off)) {
                                    hit = true;
                                    break;
                                }
                    if (!hit) break;
                    off[1] += dir * 8;
                }
            }
            st.offset.push_back(off);
        }
        out.push_back(std::move(st));
    }
    return out;
}

}  // namespace sol
