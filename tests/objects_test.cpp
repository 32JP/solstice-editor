// Tests for objects: catalog, screen placement, credit checkpoints, duplicate checks.
#include <cstdio>
#include <string>

#include "app/document.hpp"
#include "app/iso.hpp"
#include "core/credits.hpp"
#include "core/lint.hpp"
#include "core/climber_routes.hpp"
#include "core/objects.hpp"
#include "core/teleporters.hpp"
#include "core/triggers.hpp"
#include "render/room_renderer.hpp"

using namespace sol;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

static std::vector<u8> prgOf(const Rom& base, const RoomBank& bank) {
    Rom b = base;
    std::string e;
    encodeRoomBank(bank, b, &e);
    return {b.bytes().begin() + Rom::kHeaderSize, b.bytes().end()};
}

static bool contains(const std::vector<LintIssue>& issues, const char* text) {
    for (const auto& i : issues)
        if (i.text.find(text) != std::string::npos) return true;
    return false;
}

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    std::string err;
    Document doc;
    CHECK(doc.open(argv[1], &err));
    const Rom& rom = doc.baseRom();

    // --- catalog ---------------------------------------------------------------------------
    int placeable = 0;
    for (int i = 0; i < 256; ++i) placeable += objectPlaceable(static_cast<u8>(i)) ? 1 : 0;
    CHECK(placeable == 121);
    CHECK(!objectPlaceable(0x00) && !objectPlaceable(0x42) && !objectPlaceable(0x85) && !objectPlaceable(0xF3));
    CHECK(objectPlaceable(0x09) && objectPlaceable(0x26) && objectPlaceable(0xCE));  // "(unused)" ones work
    CHECK(objectInfo(rom, 0x18).zBottom == 0x20 && objectInfo(rom, 0x19).zBottom == 0x30);  // not duplicates
    CHECK(objectInfo(rom, 0x1C).move == ObjMove::Climber && objectInfo(rom, 0x1C).route == 0);
    CHECK(objectInfo(rom, 0x3F).route == 0x0F);
    CHECK(objectInfo(rom, 0x0F).label == "!" && objectInfo(rom, 0x04).label == "?");
    CHECK(objectInfo(rom, 0xD7).label == "Staff 3" && objectInfo(rom, 0xD2).label == "Key TR");
    CHECK(objectInfo(rom, 0x2B).label == "Det 2" && objectInfo(rom, 0xEE).creditIndex == 3);
    const auto route = climberRoute(rom, 0x0E);
    CHECK(route.size() == 4 && route[0].dir == 0 && route[0].value == 76);

    // --- screen placement matches the game's sprites ------------------------------------------
    RoomRenderer renderer;
    CHECK(renderer.init(rom.bytes(), &err));
    IsoProjection iso;
    iso.load(rom);
    {
        RoomBank bank = doc.bank();
        bank.dropRawChunks();
        for (int room : {0x11, 0x18, 0x00}) {
            for (u8 xy : {0x00, 0x24, 0x42}) {
                RoomBank t = bank;
                t.room(room).sprites.clear();
                Sprite s;
                s.id = 0xD5;  // static staff piece
                s.xy = xy;
                s.dirZ = 0x02;
                s.palette = {0x16, 0x0F};
                t.room(room).sprites.push_back(s);
                const RoomRender r = renderer.render(room, prgOf(rom, t));
                int minX = 999, minY = 999;
                for (int k = 0; k < 64; ++k) {
                    const u8* e = &r.ppu.oam[static_cast<std::size_t>(k * 4)];
                    if (e[0] >= 0xEF || (e[2] & 3) != 1) continue;  // object palette slot 1
                    minX = std::min(minX, static_cast<int>(e[3]));
                    minY = std::min(minY, e[0] + 1);
                }
                const Vec2 o = iso.objectBoxOrigin(t.room(room).size, xy & 0x0F, xy >> 4, 2);
                CHECK(r.ok && static_cast<int>(o.x) == minX && static_cast<int>(o.y) == minY);
            }
        }
    }

    // --- credit checkpoints follow the credits ------------------------------------------------
    {
        Document d;
        CHECK(d.open(argv[1], &err));
        CHECK(syncCreditTable(d.bank()) == 0);  // the original table matches the placed credits
        // Move credit 1 from room $0D to room $11, on the floor and then on top of a block.
        d.beginChange();
        Sprite credit = d.bank().room(0x0D).sprites[0];
        CHECK(credit.id == 0xEB);
        d.bank().room(0x0D).sprites.clear();
        Room& r11 = d.bank().room(0x11);
        r11.sprites.clear();
        r11.blocks.clear();
        r11.specials.clear();
        credit.xy = 0x24;
        credit.dirZ = 0x07;
        r11.sprites.push_back(credit);
        CHECK(d.rebuild(&err, nullptr));
        CreditCheckpoint c = readCreditTable(d.builtRom())[0];
        CHECK(c.room == 0x11 && c.x == 2 * 8 + 12 && c.y == 4 * 8 + 12 && c.z == 0x18);
        NormalBlock b;
        b.xy = 0x12;  // block cell under nibbles lo 4, hi 2
        b.z = 2;
        r11.blocks.push_back(b);
        CHECK(d.rebuild(&err, nullptr));
        c = readCreditTable(d.builtRom())[0];
        CHECK(c.z == 0x18 + 8 * 3);
        // Other credits are untouched.
        CHECK(readCreditTable(d.builtRom())[1] == readCreditTable(rom)[1]);

        // A second copy of credit 1 is an error and the checkpoint is left alone.
        d.bank().room(0x12).sprites.push_back(credit);
        CHECK(contains(lintRoom(d.bank(), 0x11), "Credit 1 is placed more than once"));
        // Duplicate items are only a note; Hat 3 in $36/$3E/$3F is the original mechanic.
        CHECK(contains(lintRoom(d.bank(), 0x36), "also placed in"));
    }

    // --- direction arrows, boots, support level ----------------------------------------------
    CHECK(objectInfo(rom, 0x0C).showDirection && objectInfo(rom, 0x1C).showDirection);
    for (int id : {0x07, 0x08, 0x13, 0x14, 0x19, 0x1B, 0x2B, 0x80, 0x84, 0xC2, 0xD0, 0xD1, 0xD7, 0xE0, 0xEB})
        CHECK(!objectInfo(rom, static_cast<u8>(id)).showDirection);
    CHECK(objectInfo(rom, 0xD0).unique == ObjUnique::Item);
    {
        Room r;
        NormalBlock b;
        b.xy = 0x12;
        b.z = 2;
        r.blocks.push_back(b);
        CHECK(supportLevelBelow(r, 0x24, 7) == 3);  // on top of the block
        CHECK(supportLevelBelow(r, 0x24, 2) == 0);  // below the block: the floor
        CHECK(supportLevelBelow(r, 0x66, 7) == 0);
    }

    // --- objects the game hides on entry -------------------------------------------------------
    {
        RoomRenderer rr;
        CHECK(rr.init(rom.bytes(), &err));
        rr.setShowHiddenObjects(true);
        const std::vector<u8> prg(rom.bytes().begin() + Rom::kHeaderSize, rom.bytes().end());
        struct Want {
            int room;
            unsigned mask;
        };
        // Editor view: objects that change state. tbl_9DD3_object_rules: $0C key D1 -> objects 1+2; $E4/$46/$FA the
        // detonator (object 2; object 1 is the triggered detonator, never drawn); $E0 all.
        for (const Want w : {Want{0x0C, 0x3}, Want{0xE4, 0x2}, Want{0x46, 0x2}, Want{0xFA, 0x2}, Want{0x11, 0x0}}) {
            const RoomRender r = rr.render(w.room, prg);
            std::printf("room $%02X: hidden mask %X, all-objects image %s\n", w.room, r.hiddenObjects,
                        r.allObjectsImage.empty() ? "no" : "yes");
            CHECK(r.ok && r.hiddenObjects == w.mask && r.allObjectsImage.empty() == (w.mask == 0));
            if (!r.allObjectsImage.empty()) CHECK(r.allObjectsImage != r.image);
        }
        const RoomRender e0 = rr.render(0xE0, prg);
        const unsigned all = (1u << doc.bank().room(0xE0).sprites.size()) - 1;
        std::printf("room $E0: hidden mask %X of %X\n", e0.hiddenObjects, all);
        CHECK(e0.hiddenObjects == all);
        CHECK(RoomRenderer::roomMayHideObjects(prg, 0x0C) && !RoomRenderer::roomMayHideObjects(prg, 0x11));
        // The game's own state on entry: the triggered detonator is the hidden one.
        RoomRenderer game;
        CHECK(game.init(rom.bytes(), &err));
        CHECK(game.render(0xE4, prg).hiddenObjects == 0x1 && game.render(0x0C, prg).hiddenObjects == 0x3);
    }

    // --- world map labels ------------------------------------------------------------------------
    for (auto [id, label] : std::initializer_list<std::pair<int, const char*>>{
             {0xC0, "H1"}, {0xCE, "H15"}, {0xCF, "H16"}, {0xD0, "MB"}, {0xD1, "K1"}, {0xD4, "K4"}, {0xD5, "S1"}, {0xDA, "S6"},
             {0xDB, "Y1"}, {0xDC, "B1"}, {0xE3, "B5"}, {0xE0, "P1"}, {0xE9, "P3"}, {0xDD, "G1"}, {0xE7, "G2"}, {0xEA, "Y6"},
             {0xEB, "C1"}, {0xF2, "C8"}, {0x29, "D1"}, {0x2A, ""}, {0x2D, "D3"}, {0x80, ""}, {0x14, ""}})
        CHECK(objectMapLabel(static_cast<u8>(id)) == label);

    // --- teleporters (tbl_9564_teleporter_pairs): pairs send you to the other room --------------------------------
    {
        CHECK(readTeleporterTable(rom).size() == 6);
        const auto b2 = teleporterDestination(readTeleporterTable(rom), 0xB2), c3 = teleporterDestination(readTeleporterTable(rom), 0xC3);
        CHECK(b2 && b2->room == 0xC3 && b2->x == 0x4E && b2->y == 0x0C && b2->z == 0x10);
        CHECK(c3 && c3->room == 0xB2 && c3->x == 0x1C);
        CHECK(teleporterDestination(readTeleporterTable(rom), 0x7B)->room == 0x7C && teleporterDestination(readTeleporterTable(rom), 0xEE)->room == 0xED);
        CHECK(!teleporterDestination(readTeleporterTable(rom), 0x11));
    }

    // --- climber routes (bank 3 $E648/$E65A, pool $E66C-$E6E3) ---------------------------------
    {
        const ClimberRoutes routes = readClimberRoutes(rom);
        CHECK(routes.loaded && routes.bytesUsed() == kRoutePoolSize);  // the original pool is full
        CHECK(routes.sharedWith(0x05).size() == 2 && routes.sharedWith(0x0E).size() == 2);
        CHECK(routes.route(0x01).size() == 8 && routes.route(0x01)[0] == (RouteEntry{1, 0x33 * 4 % 128}));
        // Writing packs back byte for byte.
        Rom w = rom;
        std::string e2;
        CHECK(writeClimberRoutes(w, routes, &e2));
        CHECK(w.bytes() == rom.bytes());
        // An edit to a shared route changes both route numbers; removing entries frees space.
        ClimberRoutes edited = routes;
        edited.route(0x05)[0].value = 0x20;
        CHECK(edited.route(0x07)[0].value == 0x20);
        edited.route(0x00).resize(4);
        CHECK(edited.bytesUsed() == kRoutePoolSize - 14);
        CHECK(writeClimberRoutes(w, edited, &e2) && readClimberRoutes(w) == edited);
        ClimberRoutes tooBig = routes;
        tooBig.route(0x00).push_back({0, 8});
        Rom untouched = rom;
        CHECK(!writeClimberRoutes(untouched, tooBig, &e2) && untouched.bytes() == rom.bytes());

        // Every climber follows its route in its original room without walking into a wall.
        struct Use {
            int room;
            u8 id;
        };
        for (const Use u : {Use{0x8A, 0x1C}, Use{0xAC, 0x1D}, Use{0xBF, 0x20}, Use{0xF7, 0x3E}, Use{0xDD, 0x40}}) {
            const Room& room = doc.bank().room(u.room);
            for (const Sprite& s : room.sprites) {
                if (s.id != u.id) continue;
                const RoomDims dims = iso.dims(room.size);
                const RouteSimulation sim = simulateClimberRoute(routes.route(objectInfo(rom, s.id).route), (s.dirZ >> 4) & 3,
                                                                 objectGameX(s.xy), objectGameY(s.xy), dims.x * 16 - 4,
                                                                 dims.y * 16 - 4);
                std::printf("room $%02X climber $%02X: start %d, %zu legs, %s\n", u.room, u.id, sim.start,
                            sim.segments.size(), sim.stuck ? "stuck" : (sim.closed ? "loops" : "open"));
                CHECK(sim.start >= 0 && !sim.stuck && sim.closed);
            }
        }
    }

    // --- keys, detonators, staff pieces (bank 0 tbl_9D42_exit_rules, tbl_9DD3_object_rules, sub_9CE4_check_hidden_exit, sub_9D6F_hide_objects) ------------
    {
        const TriggerTables t = readTriggerTables(rom);
        CHECK(t.loaded && t.exits.size() == 11 && t.objects.size() == 9);
        CHECK(t.staff5Room == 0xE0 && t.staff6Room == 0xF3 && t.staff6Exit == kExitBitNW);
        CHECK(t.objects[3] == (TriggerRule{0x0C, 0xD1, 0x00, 0x03}));
        CHECK(conditionalObjects(t, 0x0C) == 3 && conditionalObjects(t, 0xE0) == 7 && conditionalObjects(t, 0x11) == 0);
        CHECK(conditionalExits(t, 0xD2) == kExitBitNE && conditionalExits(t, 0xF3) == kExitBitNW);
        CHECK(describeObjectTriggers(rom, t, 0x0C, 0).at(0) == "Hidden until Key $D1 (" + objectInfo(rom, 0xD1).label + ") is collected");
        CHECK(describeObjectTriggers(rom, t, 0xD2, 1).at(0) == "Hidden after Detonator #1 ($29) is triggered");
        CHECK(describeExitTriggers(rom, t, 0xF3, kExitBitNW).at(0) == "Hidden until all 6 staff pieces are collected");
        // Writing back is byte exact; edits land in the ROM and the game uses them.
        Rom w = rom;
        CHECK(writeTriggerTables(w, t, &err) && w.bytes() == rom.bytes());
        TriggerTables e = t;
        e.staff5Room = 0x11;
        e.objects.erase(e.objects.begin() + 3);  // $0C key rule
        CHECK(writeTriggerTables(w, e, &err) && readTriggerTables(w) == e);
        const std::vector<u8> wprg(w.bytes().begin() + Rom::kHeaderSize, w.bytes().end());
        RoomRenderer g;
        CHECK(g.init(rom.bytes(), &err));
        CHECK(g.render(0x11, wprg).hiddenObjects == (1u << doc.bank().room(0x11).sprites.size()) - 1);
        CHECK(g.render(0x0C, wprg).hiddenObjects == 0 && g.render(0xE0, wprg).hiddenObjects == 0);
        TriggerTables tooMany = t;
        tooMany.objects.push_back({0x11, 0xD1, 0, 1});
        Rom untouched = rom;
        CHECK(!writeTriggerTables(untouched, tooMany, &err) && untouched.bytes() == rom.bytes());

        // Rules follow objects that are removed or reordered.
        Sprite a, b, c;
        a.id = 0x80, b.id = 0x81, c.id = 0x0C;
        CHECK((objectIndexMapping({a, b, c}, {a, c}) == std::vector<int>{0, -1, 1}));
        CHECK((objectIndexMapping({a, b, c}, {b, a, c}) == std::vector<int>{1, 0, 2}));
        CHECK((objectIndexMapping({a, b}, {a, b, c}) == std::vector<int>{0, 1}));
        TriggerTables r = t;
        remapObjectRules(r, {0x0C}, {1, -1});  // $0C rule had objects 1+2: object 2 removed, object 1 now 2
        CHECK(r.objects[3].mask == 0x02);
        remapObjectRules(r, {0x0C}, {-1, -1});
        CHECK(r.objects.size() == 8);  // no objects left: rule removed

        // Detonator pairs: added before the detonator with the two original rules, moved and removed with it.
        TriggerTables p = t;
        p.objects.clear();
        Room room;
        Sprite det;
        det.id = 0x2B;
        det.xy = 0x24;
        det.dirZ = 0x12;
        room.sprites = {a, det};
        CHECK(syncDetonatorPairs(room, p, {0x11}).empty());
        CHECK(room.sprites.size() == 3 && room.sprites[1].id == 0x2C && room.sprites[2].id == 0x2B &&
              room.sprites[1].xy == 0x24 && room.sprites[1].dirZ == 0x12);
        CHECK(p.objects.size() == 2 && p.objects[0] == (TriggerRule{0x11, 0xFF, 0x00, 0x02}) &&
              p.objects[1] == (TriggerRule{0x11, 0xFF, 0xFF, 0x04}));
        room.sprites[2].xy = 0x46;
        syncDetonatorPairs(room, p, {0x11});
        CHECK(room.sprites[1].xy == 0x46);
        const std::vector<Sprite> before = room.sprites;
        room.sprites.erase(room.sprites.begin() + 2);  // the user removes the detonator
        remapObjectRules(p, {0x11}, objectIndexMapping(before, room.sprites));
        syncDetonatorPairs(room, p, {0x11});
        CHECK(room.sprites.size() == 1 && room.sprites[0].id == 0x80 && p.objects.empty());
        // The original detonator rooms are already in order.
        for (int id : {0xE4, 0x46, 0xFA}) {
            Room orig = doc.bank().room(id);
            TriggerTables q = t;
            CHECK(syncDetonatorPairs(orig, q, {id}).empty() && orig == doc.bank().room(id) && q == t);
        }
    }

    // Room-size limits: the bits the editor shows are the ones the game draws.
    {
        Rom limRom;
        std::string e;
        CHECK(limRom.load(argv[1], &e));
        RoomBank lim;
        CHECK(decodeRoomBank(limRom, lim, &e));
        for (int id = 0; id < RoomBankLayout::kRoomCount; ++id) {
            const Room& r = lim.room(id);
            for (const auto& b : r.blocks) CHECK(b.z <= kMaxBlockZ || b.z >= kVisualBlockZ);
            for (const auto& b : r.specials) CHECK(b.z <= kMaxSpecialZ);
            for (ExitSide s : {ExitSide::NW, ExitSide::NE, ExitSide::SE, ExitSide::SW}) {
                const Exit& x = r.exits[static_cast<std::size_t>(s)];
                if (x.present) CHECK((x.position >> 3) <= kMaxExitZ && (x.position & 7) <= exitAlongMax(r.size, s));
            }
            CHECK(isOriginalE5Floor(r) == (id == 0xE5));
            if (r.primaryFloor != r.secondaryFloor) CHECK(hasHiddenFloorBits(r) == (id == 0xE5));
        }
        RoomRenderer rr;
        CHECK(rr.init(limRom.bytes(), &e));
        lim.dropRawChunks();
        Room& room = lim.room(0x10);
        room.blocks.clear();
        room.specials.clear();
        room.sprites.clear();
        for (auto& x : room.exits) x.present = false;
        room.nwWallGraphics = room.neWallGraphics = 0;
        room.primaryFloor = 0x00;
        room.secondaryFloor = 0x02;
        auto shot = [&] {
            Rom edited = limRom;
            CHECK(encodeRoomBank(lim, edited, &e));
            const std::vector<u8> prg(edited.bytes().begin() + Rom::kHeaderSize, edited.bytes().end());
            return rr.render(0x10, prg).background;
        };
        for (u8 size : {u8{0x00}, u8{0x08}, u8{0x13}, u8{0x18}}) {
            room.size = size;
            room.nwWallPattern = room.neWallPattern = 0;
            room.secondaryRows = {};
            const auto base = shot();
            for (int c = 0; c < 8; ++c) {
                room.nwWallPattern = static_cast<u8>(0x80 >> c);
                CHECK((shot() != base) == (c < wallBitCount(size, false)));
                room.nwWallPattern = 0;
                room.neWallPattern = static_cast<u8>(0x80 >> c);
                CHECK((shot() != base) == (c < wallBitCount(size, true)));
                room.neWallPattern = 0;
                for (int row = 0; row < 7; ++row) {
                    room.secondaryRows[static_cast<std::size_t>(row)] = static_cast<u8>(0x80 >> c);
                    const bool drawn = shot() != base;
                    if (floorBitEditable(size, row, c)) CHECK(drawn);
                    if (row >= roomDims(size).y || c >= roomDims(size).x) CHECK(!drawn);
                    room.secondaryRows[static_cast<std::size_t>(row)] = 0;
                }
            }
        }
    }

    // Objects inside blocks (the editor refuses edits that add one).
    {
        int rooms = 0, pairs = 0;
        std::string first;
        for (int id = 0; id < RoomBankLayout::kRoomCount; ++id) {
            std::string what;
            if (const int n = objectBlockOverlaps(rom, doc.bank().room(id), &what)) {
                ++rooms, pairs += n;
                if (first.empty()) first = "room " + std::to_string(id) + ": " + what;
            }
        }
        std::printf("objects inside blocks in the original rooms: %d pairs in %d rooms%s%s\n", pairs, rooms, first.empty() ? "" : ", first ",
                    first.c_str());
        Room r = blankRoom();
        NormalBlock b;
        b.xy = 0x11;  // block X 1, Y 1
        b.z = 0;
        b.tileMode = 0x80;
        r.blocks.push_back(b);
        Sprite s{0x0E, 0x22, 0x00, {}};  // a troll on the same cell (objects use half-block steps)
        r.sprites.push_back(s);
        CHECK(objectBlockOverlaps(rom, r) == 1);
        r.sprites[0].dirZ = 0x01;  // standing on it
        CHECK(objectBlockOverlaps(rom, r) == 0);
        r.sprites[0].dirZ = 0x00;
        r.sprites[0].xy = 0x23;  // halfway to the next cell: still touching it
        CHECK(objectBlockOverlaps(rom, r) == 1);
        r.sprites[0].xy = 0x24;  // the next cell
        CHECK(objectBlockOverlaps(rom, r) == 0);
        r.blocks[0].z = kMaxBlockZ + 1;  // no collision up there
        r.sprites[0].xy = 0x22;
        r.sprites[0].dirZ = static_cast<u8>(kMaxBlockZ + 1);
        CHECK(objectBlockOverlaps(rom, r) == 0);
        SpecialBlock sp;
        sp.xy = 0x11;
        sp.z = 0;
        r.specials.push_back(sp);
        r.sprites[0].dirZ = 0x00;
        CHECK(objectBlockOverlaps(rom, r) == 1);
    }

    if (failures == 0) std::printf("OK: object tests passed\n");
    return failures ? 1 : 0;
}
