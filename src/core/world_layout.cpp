#include "core/world_layout.hpp"

#include <algorithm>
#include <array>
#include <deque>
#include <map>
#include <tuple>

#include "core/worldmap_edit.hpp"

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

// Two linked exits of a floor: the line runs from a's exit to b's. Across: the axis the line crosses the walls
// on (hi for NE/SW exits); `near` is the room that should be on the lower side of it.
struct Link {
    int a = 0, b = 0, near = 0, far = 0;
    bool acrossHi = false;
    int ea = 0, eb = 0;  // each exit's middle along its wall, in quarter blocks from the room's origin
};

std::vector<Link> floorLinks(const RoomBank& bank, const std::vector<WorldMapRoom>& rooms) {
    std::vector<int> at(RoomBankLayout::kRoomCount, -1);
    for (std::size_t i = 0; i < rooms.size(); ++i) at[static_cast<std::size_t>(rooms[i].id)] = static_cast<int>(i);
    std::vector<Link> out;
    for (std::size_t i = 0; i < rooms.size(); ++i) {
        const Room& ra = bank.room(rooms[i].id);
        for (ExitSide s : kSides) {
            const int to = destinationOf(bank, ra, s);
            if (to < 0 || at[static_cast<std::size_t>(to)] < 0 || to == rooms[i].id) continue;
            const Room& rb = bank.room(to);
            const ExitSide back = oppositeSide(s);
            const bool mutual = destinationOf(bank, rb, back) == rooms[i].id;
            if (mutual && (s == ExitSide::SE || s == ExitSide::SW)) continue;  // counted from the other room
            Link l;
            l.a = static_cast<int>(i);
            l.b = at[static_cast<std::size_t>(to)];
            l.acrossHi = s == ExitSide::NE || s == ExitSide::SW;
            const bool aFirst = s == ExitSide::SE || s == ExitSide::SW;  // b lies further along the axis
            l.near = aFirst ? l.a : l.b;
            l.far = aFirst ? l.b : l.a;
            const MapRect xa = mapExitRect(ra, s), xb = mapExitRect(rb, back);
            l.ea = l.acrossHi ? 2 * xa.lo + xa.lenLo : 2 * xa.hi + xa.lenHi;
            l.eb = l.acrossHi ? 2 * xb.lo + xb.lenLo : 2 * xb.hi + xb.lenHi;
            out.push_back(l);
        }
    }
    return out;
}

constexpr long kWrongSide = 16;  // per half block that a room is closer than the gap (or on the wrong side)
constexpr long kOffLine = 2;     // per quarter block that two linked exits are off line

// How bad a link is with its rooms at the given places: long walls (more so the longer they are), rooms closer
// than the gap or on the wrong side of each other, and exits off line (a bent line).
long linkCost(const Link& l, const WorldMapRoom& a, const WorldMapRoom& b, int gap) {
    const WorldMapRoom& nr = l.near == l.a ? a : b;
    const WorldMapRoom& fr = l.far == l.a ? a : b;
    const long len = l.acrossHi ? fr.hi - (nr.hi + nr.lenHi) : fr.lo - (nr.lo + nr.lenLo);
    const long want = 2 + gap;
    const long off = l.acrossHi ? 2 * a.lo + l.ea - 2 * b.lo - l.eb : 2 * a.hi + l.ea - 2 * b.hi - l.eb;
    const long extra = len - want;
    return (extra < 0 ? -extra * kWrongSide : extra + extra * extra / 16) + kOffLine * std::abs(off);
}

// Brings linked rooms next to each other after spreading, which pushes a room only along the wall it hangs from
// and so sometimes far away (or leaves it on the wrong side of a room it is also linked to, where links form
// loops that do not fit together). A room alone, or with the rooms hanging from it, moves where that makes the
// links better in all (see linkCost) and touches nothing: next to a room it is linked to (in line with that exit,
// or a little aside or further away), or a little in any direction.
void relax(const RoomBank& bank, std::vector<WorldMapRoom>& rooms, int gap, const FloorTouch& touch) {
    const std::size_t n = rooms.size();
    if (n < 2) return;
    const std::vector<Link> links = floorLinks(bank, rooms);
    if (links.empty()) return;
    // The rooms hanging from each room: breadth first from the first room over the links.
    std::vector<std::vector<int>> next(n);
    for (const Link& l : links) {
        next[static_cast<std::size_t>(l.a)].push_back(l.b);
        next[static_cast<std::size_t>(l.b)].push_back(l.a);
    }
    std::vector<int> parent(n, -1), order{0};
    std::vector<bool> seen(n, false);
    seen[0] = true;
    for (std::size_t q = 0; q < order.size(); ++q)
        for (int k : next[static_cast<std::size_t>(order[q])])
            if (!seen[static_cast<std::size_t>(k)]) {
                seen[static_cast<std::size_t>(k)] = true;
                parent[static_cast<std::size_t>(k)] = order[q];
                order.push_back(k);
            }
    std::vector<std::vector<char>> sets;
    for (std::size_t x = 0; x < n; ++x) {
        std::vector<char> one(n, 0);
        one[x] = 1;
        sets.push_back(one);
    }
    {
        std::vector<std::vector<char>> sub(n, std::vector<char>(n, 0));
        for (std::size_t q = order.size(); q-- > 0;) {
            const auto x = static_cast<std::size_t>(order[q]);
            sub[x][x] = 1;
            if (parent[x] >= 0)
                for (std::size_t k = 0; k < n; ++k)
                    if (sub[x][k]) sub[static_cast<std::size_t>(parent[x])][k] = 1;
        }
        for (std::size_t x = 0; x < n; ++x) {
            const auto size = std::count(sub[x].begin(), sub[x].end(), 1);
            if (parent[x] >= 0 && size > 1 && static_cast<std::size_t>(size) < n) sets.push_back(sub[x]);
        }
    }
    std::vector<std::vector<std::size_t>> crossing(sets.size());
    for (std::size_t s = 0; s < sets.size(); ++s)
        for (std::size_t i = 0; i < links.size(); ++i)
            if (sets[s][static_cast<std::size_t>(links[i].a)] != sets[s][static_cast<std::size_t>(links[i].b)]) crossing[s].push_back(i);
    std::map<std::tuple<std::size_t, std::size_t, int, int>, bool> known;  // touch, per pair and distance
    auto touches = [&](std::size_t i, const WorldMapRoom& a, std::size_t k, const WorldMapRoom& b) {
        const bool swap = i > k;
        const WorldMapRoom& p = swap ? b : a;
        const WorldMapRoom& q = swap ? a : b;
        // Pictures are 256x240 with labels beside them: rooms this far apart on screen never touch.
        const int dlo = q.lo - p.lo, dhi = q.hi - p.hi;
        if (std::abs(8 * (dlo - dhi)) > 700 || std::abs(4 * (dlo + dhi)) > 700) return false;
        const auto key = std::make_tuple(std::min(i, k), std::max(i, k), dlo, dhi);
        const auto it = known.find(key);
        if (it != known.end()) return it->second;
        const bool t = touch(p, q);
        known.emplace(key, t);
        return t;
    };
    struct Candidate {
        long delta;
        std::size_t set;
        int dlo, dhi;
    };
    for (int round = 0; round < 2000; ++round) {
        std::vector<Candidate> cands;
        for (std::size_t s = 0; s < sets.size(); ++s) {
            const std::vector<char>& in = sets[s];
            if (crossing[s].empty()) continue;
            long base = 0;
            for (std::size_t i : crossing[s])
                base += linkCost(links[i], rooms[static_cast<std::size_t>(links[i].a)], rooms[static_cast<std::size_t>(links[i].b)], gap);
            auto tryShift = [&](int dlo, int dhi) {
                if (!dlo && !dhi) return;
                long c = 0;
                for (std::size_t i : crossing[s]) {
                    WorldMapRoom a = rooms[static_cast<std::size_t>(links[i].a)], b = rooms[static_cast<std::size_t>(links[i].b)];
                    WorldMapRoom& m = in[static_cast<std::size_t>(links[i].a)] ? a : b;
                    m.lo += dlo;
                    m.hi += dhi;
                    c += linkCost(links[i], a, b, gap);
                }
                if (c < base) cands.push_back({c - base, s, dlo, dhi});
            };
            for (int dlo = -2; dlo <= 2; ++dlo)
                for (int dhi = -2; dhi <= 2; ++dhi) tryShift(dlo, dhi);
            // Next to a room it is linked to.
            for (std::size_t i : crossing[s]) {
                const Link& l = links[i];
                const bool aIn = in[static_cast<std::size_t>(l.a)];
                const WorldMapRoom& x = rooms[static_cast<std::size_t>(aIn ? l.a : l.b)];
                const WorldMapRoom& y = rooms[static_cast<std::size_t>(aIn ? l.b : l.a)];
                const bool xFar = (aIn ? l.a : l.b) == l.far;
                const int ex = aIn ? l.ea : l.eb, ey = aIn ? l.eb : l.ea;
                const int xAcross = l.acrossHi ? x.hi : x.lo, yAcross = l.acrossHi ? y.hi : y.lo;
                const int xLen = l.acrossHi ? x.lenHi : x.lenLo, yLen = l.acrossHi ? y.lenHi : y.lenLo;
                const int xAlong = l.acrossHi ? x.lo : x.hi, yAlong = l.acrossHi ? y.lo : y.hi;
                const int alongTo = (2 * yAlong + ey - ex) / 2;  // in line (rounded)
                for (int further = 0; further <= 16; further += 2) {
                    const int acrossTo = xFar ? yAcross + yLen + 2 + gap + further : yAcross - xLen - 2 - gap - further;
                    for (int aside = -6; aside <= 6; ++aside) {
                        const int dAcross = acrossTo - xAcross, dAlong = alongTo + aside - xAlong;
                        if (l.acrossHi) tryShift(dAlong, dAcross);
                        else tryShift(dAcross, dAlong);
                    }
                }
            }
        }
        if (cands.empty()) break;
        std::sort(cands.begin(), cands.end(), [&](const Candidate& p, const Candidate& q) {
            if (p.delta != q.delta) return p.delta < q.delta;
            return std::abs(p.dlo) + std::abs(p.dhi) < std::abs(q.dlo) + std::abs(q.dhi);
        });
        bool moved = false;
        for (std::size_t c = 0; c < cands.size() && c < 1000 && !moved; ++c) {
            const Candidate& cd = cands[c];
            const std::vector<char>& in = sets[cd.set];
            bool ok = true;
            for (std::size_t i = 0; i < n && ok; ++i) {
                if (!in[i]) continue;
                WorldMapRoom a = rooms[i];
                a.lo += cd.dlo;
                a.hi += cd.dhi;
                for (std::size_t k = 0; k < n && ok; ++k)
                    if (!in[k] && touches(i, a, k, rooms[k])) ok = false;
            }
            if (!ok) continue;
            for (std::size_t i = 0; i < n; ++i)
                if (in[i]) rooms[i].lo += cd.dlo, rooms[i].hi += cd.dhi;
            moved = true;
        }
        if (!moved) break;
    }
}

// Pulls the rooms of one floor apart. Each room hangs from the room it was reached from (breadth first, the way
// the minimap places them) across the wall between them, which gets `gap` extra half blocks. While two rooms
// touch, the wall on the path between them that pushes them apart best (the one that moves the fewest rooms)
// gets wider. Then rooms move closer to the rooms they are linked to (see relax).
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
    relax(bank, rooms, gap, touch);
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
