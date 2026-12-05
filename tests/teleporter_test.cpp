// What the game's teleporter code ($950A, tbl_9564_teleporter_pairs) really does, played in the emulator.
// Results are written up in _misc/documentation/teleporters.txt.
#include <cstdio>
#include <string>

#include "app/document.hpp"
#include "core/worldmap_edit.hpp"
#include "render/room_renderer.hpp"

using namespace sol;

static int failures = 0;
#define CHECK(c) \
    do { \
        if (!(c)) { \
            std::printf("FAILED line %d: %s\n", __LINE__, #c); \
            ++failures; \
        } \
    } while (0)

static SpecialBlock teleporter(u8 xy, u8 z = 0) {
    SpecialBlock b;
    b.type = kSpecialTeleporter;
    b.graphics = 0x10;
    b.xy = xy;
    b.z = z;
    return b;
}

static NormalBlock block(u8 xy, u8 z) {
    NormalBlock b;
    b.xy = xy;
    b.z = z;
    return b;
}

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    Document doc;
    std::string err;
    RoomRenderer rr;
    if (!doc.open(argv[1], &err) || !rr.init(doc.baseRom().bytes(), &err)) {
        std::printf("%s\n", err.c_str());
        return 1;
    }
    using Play = RoomRenderer::PlayResult;
    auto show = [](const char* what, const Play& r) {
        std::printf("%-46s stood %3d,%3d,%3d -> room %02X (%d loads) at %3d,%3d,%3d flag %02X\n", what, r.settled.x, r.settled.y, r.settled.z, r.room,
                    r.roomLoads, r.end.x, r.end.y, r.end.z, r.teleportFlag);
    };
    auto at = [](const Play& r, int room, int x, int y, int z) {
        return r.ok && r.room == room && r.end.x == x && r.end.y == y && r.end.z == z && r.teleportFlag == 0;
    };

    // The original pairs, both ways.
    const auto original = doc.bank().teleporters.entries;
    for (std::size_t i = 0; i < original.size(); ++i) {
        const TeleporterEntry &from = original[i], &to = original[i ^ 1];
        const Play r = rr.playRoom(from.room, {}, from.x, from.y, 40, emu::kB, 300);
        show("original", r);
        CHECK(at(r, to.room, to.x, to.y, to.z));
    }

    // Empty 7x7 rooms $01-$04. Teleporter 1 in $01 at block X 1, Y 1.
    auto play = [&](const char* what, std::vector<TeleporterEntry> table, int room, int x, int y, auto edit) {
        RoomBank b = doc.bank();
        b.clearAll();
        for (int id = 1; id <= 4; ++id) {
            b.room(id) = blankRoom();
            b.room(id).size = 0;
        }
        b.room(1).specials = {teleporter(0x11)};
        edit(b);
        b.teleporters.entries = std::move(table);
        Rom out = doc.baseRom();
        std::string e;
        if (!encodeRoomBank(b, out, &e)) {
            std::printf("%s\n", e.c_str());
            ++failures;
            return Play{};
        }
        const std::vector<u8> prg(out.bytes().begin() + Rom::kHeaderSize, out.bytes().end());
        Play r = rr.playRoom(room, prg, x, y, 72, emu::kB, 300);
        show(what, r);
        return r;
    };
    auto same = [](RoomBank&) {};
    const TeleporterEntry one{1, 28, 28, 16};

    // 1. One-way: no teleporter block where he arrives.
    CHECK(at(play("to the floor", {one, {2, 60, 60, 8}}, 1, 28, 28, same), 2, 60, 60, 8));
    CHECK(at(play("onto a normal block", {one, {2, 60, 60, 16}}, 1, 28, 28, [](RoomBank& b) { b.room(2).blocks = {block(0x33, 0)}; }), 2, 60, 60, 16));
    CHECK(at(play("onto a stack of 3", {one, {2, 60, 60, 32}}, 1, 28, 28,
                  [](RoomBank& b) { b.room(2).blocks = {block(0x33, 0), block(0x33, 1), block(0x33, 2)}; }), 2, 60, 60, 32));
    CHECK(at(play("into the air (falls)", {one, {2, 60, 60, 56}}, 1, 28, 28, same), 2, 60, 60, 8));
    play("inside a block", {one, {2, 60, 60, 8}}, 1, 28, 28, [](RoomBank& b) { b.room(2).blocks = {block(0x33, 0), block(0x33, 1), block(0x33, 2)}; });
    {
        const Play r = play("no way back from there", {one, {2, 60, 60, 8}}, 2, 60, 60, same);
        CHECK(r.ok && r.room == 2 && r.roomLoads == 0);
    }
    CHECK(at(play("a teleporter at Z 3 works", {{1, 28, 28, 40}, {2, 60, 60, 8}}, 1, 28, 28, [](RoomBank& b) { b.room(1).specials = {teleporter(0x11, 3)}; }), 2, 60, 60, 8));
    CHECK(at(play("arriving at Z 3", {one, {2, 60, 60, 40}}, 1, 28, 28, [](RoomBank& b) { b.room(2).specials = {teleporter(0x33, 3)}; }), 2, 60, 60, 40));

    // 2. Both ends in one room: the first entry always matches, so every teleporter there leads to the second.
    auto two = [](RoomBank& b) { b.room(1).specials = {teleporter(0x11), teleporter(0x44)}; };
    const std::vector<TeleporterEntry> inRoom = {one, {1, 76, 76, 16}};
    CHECK(at(play("same room, teleporter 1", inRoom, 1, 28, 28, two), 1, 76, 76, 16));
    {
        const Play r = play("same room, teleporter 2 (leads to itself)", inRoom, 1, 76, 76, two);
        CHECK(at(r, 1, 76, 76, 16) && r.roomLoads == 1);
    }

    // 3. Two teleporters in room 1 that should lead to rooms 2 and 3: only the first pair of a room counts.
    auto three = [&](RoomBank& b) {
        two(b);
        b.room(2).specials = {teleporter(0x33)};
        b.room(3).specials = {teleporter(0x22)};
    };
    const std::vector<TeleporterEntry> pairs = {one, {2, 60, 60, 16}, {1, 76, 76, 16}, {3, 44, 44, 16}};
    CHECK(at(play("teleporter 1 (linked to 3 in room 2)", pairs, 1, 28, 28, three), 2, 60, 60, 16));
    CHECK(at(play("teleporter 2 (linked to 4 in room 3)", pairs, 1, 76, 76, three), 2, 60, 60, 16));
    CHECK(at(play("teleporter 3 (room 2)", pairs, 2, 60, 60, three), 1, 28, 28, 16));
    CHECK(at(play("teleporter 4 (room 3)", pairs, 3, 44, 44, three), 1, 76, 76, 16));

    // Three pairs and a room that is in none; an empty table.
    const std::vector<TeleporterEntry> full = {{2, 60, 60, 8}, {3, 60, 60, 8}, {2, 60, 60, 8}, {4, 60, 60, 8}, {3, 60, 60, 8}, {4, 60, 60, 8}};
    {
        const Play r = play("room in no pair, table full", full, 1, 28, 28, same);
        CHECK(r.ok && r.room == 1 && r.roomLoads == 0);
        const Play r2 = play("room in no pair, table empty", {}, 1, 28, 28, same);
        CHECK(r2.ok && r2.room == 1 && r2.roomLoads == 0);
    }

    // --- The editor's side ---------------------------------------------------------------------
    {
        RoomBank b = doc.bank();
        CHECK(teleporterRooms(b) == (std::vector<int>{0x7B, 0x7C, 0xB2, 0xC3, 0xED, 0xEE}));
        CHECK(syncTeleporterTable(b, b.teleporters) == 0);  // the original stays as it is ($C3 is 2 off)
        // A moved block takes its entry along.
        for (auto& s : b.room(0xC3).specials)
            if (isTeleporter(s)) s.xy = 0x32, s.z = 2;
        CHECK(syncTeleporterTable(b, b.teleporters) == 1 && (b.teleporters.entries[1] == TeleporterEntry{0xC3, 60, 44, 32}));
        std::string why;
        CHECK(!linkTeleporters(b, b.teleporters, 0xB2, 0x7B, &why));  // full
        removeTeleporterPair(b.teleporters, 0);
        CHECK(b.teleporters.entries.size() == 4 && teleporterPairOf(b, b.teleporters, 0xC3) < 0);
        CHECK(!linkTeleporters(b, b.teleporters, 0xB2, 0x7B, &why));  // linked already
        CHECK(!linkTeleporters(b, b.teleporters, 0xB2, 0xB2, &why) && !linkTeleporters(b, b.teleporters, 0xB2, 5, &why));
        CHECK(linkTeleporters(b, b.teleporters, 0xB2, 0xC3, &why) && b.teleporters.entries.size() == 6);
        CHECK((b.teleporters.entries[5] == TeleporterEntry{0xC3, 60, 44, 32}));
        // Removing a room or cutting its teleporter off removes the pair.
        RoomBank c = b;
        mapRemoveRoom(c, 0xC3);
        CHECK(c.teleporters.entries.size() == 4);
        c = b;
        for (auto& s : c.room(0xC3).specials)
            if (isTeleporter(s)) s.xy = 0x50;
        mapResizeContents(c, 0xC3, roomSizeFor(3, 3), 0, 0);
        CHECK(c.teleporters.entries.size() == 4);
    }
    // Arrivals and one-way pairs.
    {
        RoomBank b = doc.bank();
        const Rom& rom = doc.baseRom();
        for (int id : {0xB2, 0xC3, 0x7B, 0x7C, 0xED, 0xEE}) {
            const auto a = teleporterArrivals(b, b.teleporters, id);
            CHECK(a.size() == 1 && !a[0].movable && !teleporterOneWay(b, b.teleporters, id));
            CHECK(arrivalConflicts(rom, b, id) == 0);
        }
        b.room(0xB2).specials.clear();
        const auto a = teleporterArrivals(b, b.teleporters, 0xB2);
        CHECK(a.size() == 1 && a[0].from == 0xC3 && a[0].movable);
        CHECK(teleporterOneWay(b, b.teleporters, 0xC3) && teleporterArrivals(b, b.teleporters, 0xC3).empty());
        CHECK(syncTeleporterTable(b, b.teleporters) == 0);
        // Where he arrives moves with the room's walls; outside, the pair goes.
        RoomBank c = b;
        ResizeLoss l = mapResizeContents(c, 0xB2, roomSizeFor(5, 5), 1, 2);
        CHECK(l.arrivals == 0 && (c.teleporters.entries[0] == TeleporterEntry{0xB2, 60, 44, 16}));
        l = mapResizeContents(c, 0xB2, roomSizeFor(3, 3), -3, -2);
        CHECK(l.arrivals == 1 && c.teleporters.entries.size() == 4);
    }
    // What counts as inside Shadax is what the game collides him with.
    {
        for (int z = 0; z < 5; ++z)
            for (int xy : {0x66, 0x67}) {  // an item in the way kills or pushes him (he does not stay put)
                Sprite s;
                s.id = 0xC0;
                s.xy = static_cast<u8>(xy);
                s.dirZ = static_cast<u8>(z);
                auto with = [&](RoomBank& b) { b.room(2).sprites = {s}; };
                const Play r = play("arriving at an item", {one, {2, 60, 60, 8}}, 1, 28, 28, with);
                Room room = blankRoom();
                room.sprites = {s};
                CHECK((arrivalConflicts(doc.baseRom(), room, {2, 60, 60, 8}) > 0) == !at(r, 2, 60, 60, 8));
            }
        Room room = blankRoom();
        auto hit = [&](int z, TeleporterEntry e) {
            room.blocks = {block(0x33, static_cast<u8>(z))};
            return arrivalConflicts(doc.baseRom(), room, e) > 0;
        };
        for (int z = 0; z < 5; ++z) {
            CHECK(hit(z, {2, 60, 60, 8}) == (z < 3) && hit(z, {2, 68, 60, 8}) == (z < 3) && !hit(z, {2, 76, 60, 8}) && !hit(z, {2, 72, 60, 8}));
        }
        CHECK(!hit(0, {2, 60, 60, 16}) && hit(1, {2, 60, 60, 16}) && hit(3, {2, 60, 60, 16}) && !hit(4, {2, 60, 60, 16}));
    }
    // A pair made by the editor works in the game.
    {
        auto tele = [](u8 z) { return teleporter(0x24, z); };
        RoomBank b = doc.bank();
        b.clearAll();
        for (int id : {1, 2}) b.room(id).size = 0;
        b.room(1).specials = {tele(0)};
        b.room(2).specials = {tele(4)};
        std::string why;
        Rom out = doc.baseRom();
        CHECK(linkTeleporters(b, b.teleporters, 1, 2, &why) && encodeRoomBank(b, out, &why));
        const std::vector<u8> prg(out.bytes().begin() + Rom::kHeaderSize, out.bytes().end());
        Play r = rr.playRoom(1, prg, 44, 76, 72, emu::kB, 300);
        show("made by the editor", r);
        CHECK(at(r, 2, 44, 76, 48));
        r = rr.playRoom(2, prg, 44, 76, 72, emu::kB, 300);
        show("and back", r);
        CHECK(at(r, 1, 44, 76, 16));
    }

    if (!failures) std::printf("OK: teleporter tests passed\n");
    return failures ? 1 : 0;
}
