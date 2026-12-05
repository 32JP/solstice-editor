// World map layout: the original game's rooms fit together without gaps or overlaps, and broken
// links are reported.
#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "app/document.hpp"
#include "core/worldmap_edit.hpp"

using namespace sol;

static int failures = 0;
#define CHECK(c) \
    do { \
        if (!(c)) { \
            std::printf("FAILED line %d: %s\n", __LINE__, #c); \
            ++failures; \
        } \
    } while (0)

static int at(const MapLayout& l, int id, bool lo) {
    const WorldMapRoom* m = l.find(id);
    return m ? (lo ? m->lo : m->hi) : -9999;
}

static int linkProblems(const RoomBank& b, const MapLayout& l) {
    int n = 0;
    for (const auto& p : findMapProblems(b, l.rooms())) n += p.kind != WorldMapProblem::Kind::NoWayBack;
    return n;
}

// Editing on the map.
static void editTests(const RoomBank& original) {
    MapLayout start;
    start.start(original, 0);
    const auto& rooms = start.rooms();
    {
        MapLayout l = start;
        l.sync(original, 0);
        CHECK(l.rooms().size() == rooms.size());
        for (const auto& m : rooms) CHECK(at(l, m.id, true) == m.lo && at(l, m.id, false) == m.hi);
        CHECK(l.mainGroup(original, 0).size() == rooms.size());
    }
    // Sliding rooms, resizing them and moving exits never breaks the map.
    int moved = 0, resized = 0, exits = 0, kept = 0;
    for (const auto& m : rooms) {
        for (int k = 0; k < 4; ++k) {
            WorldMapRoom want = m;
            (k < 2 ? want.lo : want.hi) += k % 2 ? 10 : -10;
            RoomBank b = original;
            MapLayout l = start;
            RoomChanges c;
            const WorldMapRoom got = mapMoveRoom(b, rooms, want, &c);
            if (got.lo != m.lo || got.hi != m.hi) {
                ++moved;
                applyRoomChanges(b, c);
                l.place(got);
                l.sync(b, 0);
                CHECK(linkProblems(b, l) == 0);
                for (const auto& r : rooms)  // nothing else moved
                    CHECK(r.id == m.id || (at(l, r.id, true) == r.lo && at(l, r.id, false) == r.hi));
                CHECK(at(l, m.id, true) == got.lo && at(l, m.id, false) == got.hi);
                l.sync(original, 0);  // undo
                CHECK(at(l, m.id, true) == m.lo && at(l, m.id, false) == m.hi && linkProblems(original, l) == 0);
            } else ++kept;
            const ExitSide s = k == 0 ? ExitSide::NW : k == 1 ? ExitSide::NE : k == 2 ? ExitSide::SE : ExitSide::SW;
            for (int by : {-4, 4}) {
                b = original;
                l = start;
                const int wall = (s == ExitSide::NW ? m.lo : s == ExitSide::SE ? m.lo + m.lenLo : s == ExitSide::NE ? m.hi : m.hi + m.lenHi) + by;
                const WorldMapRoom g = mapResizeRoom(b, rooms, m.id, s, wall, &c);
                if (g.lenLo == m.lenLo && g.lenHi == m.lenHi) continue;
                ++resized;
                CHECK(!original.room(m.id).exits[static_cast<std::size_t>(s)].present);  // a linked wall stays
                mapResizeContents(b, m.id, roomSizeFor(g.lenLo / 2, g.lenHi / 2), (m.lo - g.lo) / 2, (m.hi - g.hi) / 2);
                for (const auto& x : c)
                    if (x.first != m.id) b.room(x.first) = x.second;
                    else b.room(m.id).exits = x.second.exits;
                l.place(g);
                l.sync(b, 0);
                CHECK(linkProblems(b, l) == 0);
                CHECK(at(l, m.id, true) == g.lo && at(l, m.id, false) == g.hi);
            }
            int to = -1;
            if (mutualExit(original, m.id, s, &to)) {
                for (int where : {-1000, 1000}) {
                    b = original;
                    l = start;
                    const auto e = mapMoveExit(b, rooms, m.id, s, where);
                    CHECK(e.has_value());
                    if (!e) continue;
                    applyRoomChanges(b, *e);
                    l.sync(b, 0);
                    CHECK(linkProblems(b, l) == 0);
                    exits += b.room(m.id) != original.room(m.id);
                }
                // Removing and linking again.
                b = original;
                applyRoomChanges(b, mapRemoveExit(b, m.id, s));
                CHECK(!b.room(to).exits[static_cast<std::size_t>(oppositeSide(s))].present);
                l = start;
                l.sync(b, 0);
                CHECK(l.rooms().size() == rooms.size());  // strays stay
                CHECK(at(l, to, true) == at(start, to, true) && at(l, to, false) == at(start, to, false));
                bool linked = false;
                for (const auto& k2 : mapLinks(b, l.rooms(), m.id, s))
                    if (k2.id == to && k2.problem.empty()) {
                        applyRoomChanges(b, mapLinkRooms(b, l.rooms(), m.id, s, k2, k2.first));
                        linked = true;
                    }
                CHECK(linked);
                l.sync(b, 0);
                CHECK(linkProblems(b, l) == 0 && l.mainGroup(b, 0).size() == rooms.size());
            }
        }
    }
    std::printf("moves %d (kept in place %d), resizes %d, exit moves %d\n", moved, kept, resized, exits);
    CHECK(moved > 0 && resized > 0 && exits > 0 && kept > 0);

    // Removing a room: placeholder, nothing leads to it, off the map; undo brings it back in place.
    {
        RoomBank b = original;
        MapLayout l = start;
        mapRemoveRoom(b, 1);
        l.remove(1);
        l.sync(b, 0);
        CHECK(b.room(1) == blankRoom() && !l.find(1) && l.rooms().size() == rooms.size() - 1);
        for (const auto& r : b.rooms)
            for (const auto& e : r.exits) CHECK(!e.present || e.destination != 1);
        const auto cand = mapCandidates(b, l.rooms());
        CHECK(std::any_of(cand.begin(), cand.end(), [](const auto& c) { return c.id == 1 && c.placeholder; }));
        l.sync(original, 0);
        CHECK(at(l, 1, true) == at(start, 1, true) && l.rooms().size() == rooms.size());
        l.sync(b, 0);  // redo
        CHECK(!l.find(1));
        // Shared data ($A2 is $00): exits to either ID go.
        mapRemoveRoom(b, 0);
        for (const auto& r : b.rooms)
            for (const auto& e : r.exits) CHECK(!e.present || (e.destination != 0 && e.destination != 0xA2));
        // The rules of a removed room go with it.
        const int ruled = original.triggers.exits.front().room;
        mapRemoveRoom(b, mapRoomId(b, ruled));
        for (const auto& t : b.triggers.exits) CHECK(t.room != ruled);
    }
    // All exits removed: the rest of the room stays, and the room stays on the map.
    {
        RoomBank b = original;
        MapLayout l = start;
        applyRoomChanges(b, mapRemoveAllExits(b, 1));
        l.sync(b, 0);
        Room r = original.room(1);
        r.exits = {};
        CHECK(b.room(1) == r && l.find(1) && l.group(b, 1).size() == 1);
    }
    // Contents of a resized room keep their place.
    {
        RoomBank b = original;
        Room r = blankRoom();
        r.size = roomSizeFor(4, 5);
        NormalBlock n;
        n.xy = 0x21;  // Y 2 (hi), X 1 (lo)
        r.blocks = {n, n};
        r.blocks[1].xy = 0x00;
        Sprite s;
        s.id = 0xD1;
        s.xy = 0x42;
        r.sprites = {s};
        b.room(1) = r;
        ResizeLoss loss = mapResizeContents(b, 1, roomSizeFor(6, 5), 2, 0);
        CHECK(!loss.any() && b.room(1).blocks[0].xy == 0x23 && b.room(1).sprites[0].xy == 0x46);
        loss = mapResizeContents(b, 1, roomSizeFor(3, 4), -3, -1);
        CHECK(loss.blocks == 1 && loss.objects == 0 && b.room(1).blocks[0].xy == 0x10 && b.room(1).sprites[0].xy == 0x20);
    }
    for (int lo = 3; lo <= 7; ++lo)
        for (int hi = 3; hi <= 7; ++hi) CHECK(roomDims(roomSizeFor(lo, hi)).y == lo && roomDims(roomSizeFor(lo, hi)).x == hi);
}

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    Document doc;
    std::string err;
    if (!doc.open(argv[1], &err)) {
        std::printf("%s\n", err.c_str());
        return 1;
    }
    const RoomBank original = doc.bank();
    using Kind = WorldMapProblem::Kind;
    auto count = [](const WorldMap& m, Kind k) {
        int n = 0;
        for (const auto& p : m.problems) n += p.kind == k;
        return n;
    };

    // Every room, seen from itself: same neighbours, no problems.
    std::vector<bool> seen(RoomBankLayout::kRoomCount, false);
    int maps = 0, largest = 0;
    for (int id = 0; id < RoomBankLayout::kRoomCount; ++id) {
        const WorldMap m = buildWorldMap(original, id);
        for (const auto& p : m.problems) std::printf("$%02X: %s\n", id, p.text.c_str());
        CHECK(m.problems.empty());
        if (!seen[static_cast<std::size_t>(mapRoomId(original, id))]) {
            ++maps;
            largest = std::max(largest, static_cast<int>(m.rooms.size()));
            for (const auto& r : m.rooms) seen[static_cast<std::size_t>(r.id)] = true;
        }
    }
    std::printf("%d separate maps, the largest has %d rooms\n", maps, largest);
    CHECK(maps == 31);
    CHECK(mapRoomId(original, 0xA2) == 0x00);

    // Room $00 (5 x 3): NE exit to $01, NW to $02, one block apart and exits facing each other.
    const WorldMap m0 = buildWorldMap(original, 0);
    for (ExitSide s : {ExitSide::NW, ExitSide::NE, ExitSide::SW}) {
        const Room& r = original.room(0);
        const int to = r.exits[static_cast<std::size_t>(s)].destination;
        const WorldMapRoom* n = m0.find(to);
        CHECK(n != nullptr);
        if (!n) continue;
        const ExitSide back = s == ExitSide::NW ? ExitSide::SE : s == ExitSide::NE ? ExitSide::SW : ExitSide::NE;
        const MapRect a = mapExitRect(r, s), b = mapExitRect(original.room(to), back);
        CHECK(std::abs(a.lo - (n->lo + b.lo)) + std::abs(a.hi - (n->hi + b.hi)) == 1);
    }

    // A moved exit or a resized room breaks loops; a removed exit leaves a one-way link. Every time, two
    // rooms in a loop: find one whose change is noticed.
    int noticed = 0, resized = 0;
    for (const auto& r : m0.rooms) {
        RoomBank b = original;
        Exit& e = b.room(r.id).exits[static_cast<std::size_t>(ExitSide::NE)];
        if (e.present) {
            e.position ^= 1;
            const WorldMap m = buildWorldMap(b, 0);
            noticed += count(m, Kind::Misaligned) + count(m, Kind::Overlap) > 0;
        }
        b = original;
        b.room(r.id).size = b.room(r.id).size == 0x18 ? 0x00 : 0x18;
        const WorldMap m = buildWorldMap(b, 0);
        resized += count(m, Kind::Misaligned) + count(m, Kind::Overlap) > 0;
    }
    std::printf("moved exits noticed %d, resized rooms noticed %d of %d\n", noticed, resized, static_cast<int>(m0.rooms.size()));
    CHECK(noticed > 0 && resized > 0);
    {
        RoomBank b = original;
        b.room(1).exits[static_cast<std::size_t>(ExitSide::SW)].present = false;
        CHECK(count(buildWorldMap(b, 0), Kind::NoWayBack) == 1);
        b.room(0).exits[static_cast<std::size_t>(ExitSide::SE)] = {true, 0, 0};
        CHECK(count(buildWorldMap(b, 0), Kind::NoWayBack) == 2);
    }
    editTests(original);
    // Cleared rooms: nothing connected.
    RoomBank cleared = original;
    cleared.clearAll();
    CHECK(buildWorldMap(cleared, 5).rooms.size() == 1);

    if (!failures) std::printf("OK: world map tests passed\n");
    return failures ? 1 : 0;
}
