// Tools > Edit objects (core/object_edits.hpp): the original values, an unchanged ROM stays the same, edits read back
// and can be undone, and the game uses them: spike balls turn at the new heights, items give and show what they were
// changed to, climbers look different and still walk the same way.
//   object_edits_test <rom> <work folder>
#include <algorithm>
#include <array>
#include <cstdio>
#include <string>

#include "app/document.hpp"
#include "app/iso.hpp"
#include "core/object_edits.hpp"
#include "core/objects.hpp"
#include "core/patches.hpp"
#include "emu/nes.hpp"
#include "render/room_renderer.hpp"

using namespace sol;
using sol::emu::u32;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

namespace {

constexpr int kRoom = 0x01;  // any room: replaced by an empty one

std::vector<u8> prgOf(const Rom& r) { return {r.bytes().begin() + Rom::kHeaderSize, r.bytes().end()}; }

ItemKind& itemOf(ObjectEdits& e, u8 id) { return e.items[static_cast<std::size_t>(itemIndex(id))]; }
ZRange& rangeOf(ObjectEdits& e, u8 id) { return e.ranges[static_cast<std::size_t>(moverIndex(id))]; }
ClimberLook& lookOf(ObjectEdits& e, u8 id) { return e.climbers[static_cast<std::size_t>(climberIndex(id))]; }

// `base` with the edits and one object in an otherwise empty room.
Rom build(const Document& doc, const ObjectEdits& e, u8 id, u8 xy = 0x55, u8 dirZ = 0x00) {
    RoomBank b = doc.bank();
    b.objectEdits = e;
    Room& r = b.room(kRoom);
    r = blankRoom();
    r.size = 0x00;  // the biggest
    if (id) r.sprites.push_back(Sprite{id, xy, dirZ, {0x28, 0x18}});
    Rom rom = doc.baseRom();
    std::string err;
    if (!encodeRoomBank(b, rom, &err)) {
        std::fprintf(stderr, "build: %s\n", err.c_str());
        ++failures;
    }
    return rom;
}

struct Pickup {
    bool shown = false;
    int lives = 0;                // gained
    std::array<int, 4> potions{}; // green, yellow, purple, blue
    std::vector<u32> screen;      // the big picture
    u32 busy = 0;                 // PPU data accesses while rendering during it
};

// Shadax stands on the object, B picks it up; the picture screen once it has faded in.
Pickup pickUp(const Rom& rom) {
    Pickup p;
    static emu::Nes atEntry;  // started once, when the game enters its first room
    static bool ready = false;
    if (!ready) {
        std::string err;
        if (!atEntry.load(rom.bytes(), &err)) return p;
        atEntry.setBreakpoint(0, RoomRenderer::kRoomEntryPc);
        for (int f = 0; f < 4000 && !atEntry.breakpointHit(); ++f) {
            atEntry.setButtons(f % 40 < 4 ? emu::kStart : 0);
            atEntry.runFrame();
        }
        if (!atEntry.breakpointHit()) return p;
        atEntry.clearBreakpoint();
        ready = true;
    }
    emu::Nes nes = atEntry;
    nes.prg() = prgOf(rom);
    nes.resume();
    nes.poke(RoomRenderer::kCurrentRoomAddr, kRoom);
    nes.poke(0x07A2, 0);  // not a title screen demo
    nes.poke(0x07B6, 0);
    nes.setButtons(0);
    for (int f = 0; f < 60; ++f) nes.runFrame();
    for (int i = 0; i < 4; ++i) nes.poke(static_cast<u16>(0x784 + i), 1);
    // On top of the object (slot 1).
    nes.poke(0x2D, nes.ram()[0x2E]);
    nes.poke(0x31, nes.ram()[0x32]);
    nes.poke(0x35, static_cast<u8>(nes.ram()[0x36] + 8 + 4));
    for (int f = 0; f < 30; ++f) nes.runFrame();
    const int lives = nes.ram()[0x789];
    const u32 busy = nes.ppu().busyAccesses;
    for (int f = 0; f < 30 && nes.ram()[0x78A] == 0; ++f) {
        nes.setButtons(f % 6 < 3 ? emu::kB : 0);
        nes.runFrame();
    }
    nes.setButtons(0);
    p.shown = nes.ram()[0x78A] != 0;
    for (int f = 0; f < 70; ++f) nes.runFrame();
    nes.frameToRgba(p.screen);
    p.lives = nes.ram()[0x789] - lives;
    for (int i = 0; i < 4; ++i) p.potions[static_cast<std::size_t>(i)] = nes.ram()[static_cast<std::size_t>(0x784 + i)];
    p.busy = nes.ppu().busyAccesses - busy;
    return p;
}

int differing(const std::vector<u32>& a, const std::vector<u32>& b) {
    if (a.size() != b.size()) return -1;
    int n = 0;
    for (std::size_t i = 0; i < a.size(); ++i) n += a[i] != b[i];
    return n;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    std::string err, notice;
    Document doc;
    if (!doc.open(argv[1], &err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    const Rom& rom = doc.baseRom();
    const ObjectEdits o = doc.bank().objectEdits;

    // --- the original ----------------------------------------------------------------------------
    CHECK(o.rangesOk && o.itemsOk && o.climbersOk && o.mixOk && !o.mixesItems());
    {
        ObjectEdits table = originalObjectEdits();  // the constants in the source are what the ROM has
        table.rangesOk = table.itemsOk = table.climbersOk = table.mixOk = true;
        CHECK(o == table);
        Rom same = rom;
        CHECK(writeObjectEdits(same, o, &err) && same.bytes() == rom.bytes());
    }
    for (int i = 0; i < kMoverCount; ++i) CHECK(moverIndex(kMoverIds[static_cast<std::size_t>(i)]) == i);
    for (int i = 0; i < kItemCount; ++i) CHECK(itemIndex(itemId(i)) == i);
    for (int i = 0; i < kClimberCount; ++i) CHECK(climberIndex(climberId(i)) == i);
    CHECK(isSpikeBall(0x14) && isSpikeBall(0x19) && !isSpikeBall(0x16) && !isSpikeBall(0x08) && !isSpikeBall(0x13));

    // --- names and labels ------------------------------------------------------------------------
    {
        CHECK(objectName(0x14, o) == "Moving spike ball (2.5 blocks, 16-36 Z-pos)" && objectName(0xDB, o) == "Yellow potion");
        ObjectEdits e = o;
        rangeOf(e, 0x14) = {20, 48};
        rangeOf(e, 0x17) = {16, 24};
        itemOf(e, 0xDB) = ItemKind::Blue;
        itemOf(e, 0xDC) = ItemKind::Hat;
        itemOf(e, 0xC3) = ItemKind::Green;
        lookOf(e, 0x1C) = ClimberLook::Ghost;
        CHECK(objectName(0x14, e) == "Moving spike ball (3.5 blocks, 20-48 Z-pos)");
        CHECK(objectName(0x17, e) == "Moving spike ball (1 block, 16-24 Z-pos)");
        CHECK(objectName(0x15, e) == objectName(0x15));
        CHECK(objectName(0xDB, e) == "Blue potion" && objectName(0xDC, e) == "Hat 18" && objectName(0xC3, e) == "Green potion");
        CHECK(objectName(0x1C, e) == "(Room specif) Wall climber Ghost" && objectName(0x1F, e) == "(Room specif) Wall climber Troll");
        const ObjectInfo ball = objectInfo(rom, 0x14, e);
        CHECK(ball.zBottom == 20 && ball.zTop == 48 && objectInfo(rom, 0x08, e).zTop == 0x40);
        CHECK(objectInfo(rom, 0xDB, e).label == "Potion B" && objectInfo(rom, 0xC3, e).label == "Potion G" && objectInfo(rom, 0xDC, e).label == "Hat 18");
        CHECK(objectMapLabel(0xDB, e) == "B1" && objectMapLabel(0xDE, e) == "B2" && objectMapLabel(0xDC, e) == "H18");
        CHECK(objectMapLabel(0xDD, e) == "G1" && objectMapLabel(0xC3, e) == "G3" && objectMapLabel(0xC4, e) == "H5");
    }

    // --- written, read back, saved, undone -------------------------------------------------------
    const std::string saved = std::string(argv[2]) + "/object_edits.nes";
    {
        Document d;
        CHECK(d.open(argv[1], &err) && d.rebuild(&err, &notice));
        const std::vector<u8> before = d.builtRom().bytes();
        d.beginChange();
        ObjectEdits e = o;
        rangeOf(e, 0x19) = {8, 128};
        for (int i = 0; i < kItemCount; ++i)  // no purple potion is left: its text and colours must survive
            e.items[static_cast<std::size_t>(i)] = static_cast<ItemKind>(i % 5 == 2 ? 4 : i % 5);
        for (int i = 0; i < kClimberCount; ++i) e.climbers[static_cast<std::size_t>(i)] = static_cast<ClimberLook>((i + 1) % 4);
        d.bank().objectEdits = e;
        CHECK(d.saveRom(saved, &err));
        CHECK(patchState(d.builtRom(), itemPictureTilesPatch()) == PatchState::Applied);
        CHECK(d.undo() && d.rebuild(&err, &notice) && d.builtRom().bytes() == before);

        Document again;
        CHECK(again.open(saved, &err));
        CHECK(again.bank().objectEdits == e);
        CHECK(again.bank().texts.bigText == d.bank().texts.bigText && again.bank().texts.bigPals == d.bank().texts.bigPals);
        CHECK(again.rebuild(&err, &notice) && again.builtRom().bytes() == again.baseRom().bytes());
        // JSON: into the original ROM.
        const std::string json = std::string(argv[2]) + "/object_edits.json";
        CHECK(again.exportJson(json, &err));
        CHECK(d.importJson(json, &err) && d.bank().objectEdits == e);
        CHECK(d.rebuild(&err, &notice) && d.builtRom().bytes() == again.builtRom().bytes());
        // Everything back to the original: the original ROM, byte for byte, without the game fix.
        again.beginChange();
        again.bank().objectEdits = o;
        CHECK(again.rebuild(&err, &notice) && again.builtRom().bytes() == before);
    }
    {
        Rom r = rom;
        ObjectEdits bad = o;
        rangeOf(bad, 0x14) = {40, 40};
        CHECK(!writeObjectEdits(r, bad, &err) && r.bytes() == rom.bytes());
        rangeOf(bad, 0x14) = {4, 40};
        CHECK(!writeObjectEdits(r, bad, &err) && r.bytes() == rom.bytes());
    }

    RoomRenderer rr;
    if (!rr.init(rom.bytes(), &err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }

    // --- spike balls turn at the new heights ------------------------------------------------------
    for (auto [id, r] : std::initializer_list<std::pair<int, ZRange>>{
             {0x14, {16, 36}}, {0x14, {20, 48}}, {0x15, {8, 64}}, {0x17, {40, 44}}, {0x18, {8, 128}}, {0x19, {100, 128}}}) {
        ObjectEdits e = o;
        rangeOf(e, static_cast<u8>(id)) = r;
        const Rom b = build(doc, e, static_cast<u8>(id));
        int lo = 999, hi = -1, frames = 0;
        bool arrived = false;
        for (const auto& f : rr.traceObjects(kRoom, prgOf(b), 1200)) {
            const auto& ball = f[1];
            if (!ball.active || ball.id != id) break;
            ++frames;
            arrived = arrived || ball.z == r.top;
            if (!arrived) continue;  // on its way up from the floor
            lo = std::min(lo, ball.z), hi = std::max(hi, ball.z);
        }
        std::printf("spike ball $%02X, range %d-%d: moves between %d and %d (%d frames)\n", id, r.bottom, r.top, lo, hi, frames);
        CHECK(frames == 1200);
        CHECK(hi == r.top && lo == r.bottom - 1);  // the game turns it one pixel below the bottom
    }

    // --- items: what they give and the big picture ------------------------------------------------
    {
        std::array<Pickup, kItemKinds> original;
        const std::array<u8, kItemKinds> example = {0xDD, 0xDB, 0xE0, 0xDC, 0xC0};
        for (std::size_t k = 0; k < example.size(); ++k) {
            original[k] = pickUp(build(doc, o, example[k]));
            CHECK(original[k].shown);
            for (std::size_t j = 0; j < k; ++j) CHECK(differing(original[k].screen, original[j].screen) > 50);  // not a black screen
        }
        for (u8 id : {0xDB, 0xC0, 0xCF, 0xDD, 0xEA})
            for (int k = 0; k < kItemKinds; ++k) {
                ObjectEdits e = o;
                itemOf(e, id) = static_cast<ItemKind>(k);
                const Pickup p = pickUp(build(doc, e, id));
                const int diff = differing(p.screen, original[static_cast<std::size_t>(k)].screen);
                std::printf("$%02X as %-13s: lives +%d, potions %d %d %d %d, picture differs in %d pixels\n", id, itemKindName(static_cast<ItemKind>(k)),
                            p.lives, p.potions[0], p.potions[1], p.potions[2], p.potions[3], diff);
                CHECK(p.shown && diff == 0 && p.busy == original[static_cast<std::size_t>(k)].busy);
                CHECK(p.lives == (k == 4 ? 1 : 0));
                for (int i = 0; i < 4; ++i) CHECK(p.potions[static_cast<std::size_t>(i)] == (i == k ? 4 : 1));
            }
        // The game fix leaves the other pictures alone: every item with it on.
        ObjectEdits mixed = o;
        itemOf(mixed, 0xC5) = ItemKind::Blue;
        for (u8 id : {0xC1, 0xD0, 0xD1, 0xD5, 0xDB, 0xEB}) {
            const Pickup a = pickUp(build(doc, o, id)), b = pickUp(build(doc, mixed, id));
            CHECK(a.shown && b.shown && differing(a.screen, b.screen) == 0);
        }
    }

    // --- pictures in the room, and climbers -------------------------------------------------------
    IsoProjection iso;
    iso.load(rom);
    RoomRenderer hidden;
    hidden.init(rom.bytes(), &err);
    hidden.setHidePlayer(true);
    {
        // The picture drawn where the room projection says is what the game shows.
        auto matches = [&](const ObjectEdits& e, u8 id, u8 dirZ) {
            const Rom b = build(doc, e, id, 0x55, dirZ);
            const RoomRender with = hidden.render(kRoom, prgOf(b));
            const RoomRender without = hidden.render(kRoom, prgOf(build(doc, e, 0x00, 0x55, dirZ)));
            const ObjectPicture px = objectPicture(b, objectFirstFrame(b, id, e));
            const Vec2 at = iso.objectBoxOrigin(0x00, 5, 5, dirZ & 15);
            int wrong = 0;
            for (int y = 0; y < kObjectPicH; ++y)
                for (int x = 0; x < kObjectPicW; ++x) {
                    const std::size_t i = static_cast<std::size_t>((static_cast<int>(at.y) + y) * 256 + static_cast<int>(at.x) + x);
                    const u8 v = px[static_cast<std::size_t>(y * kObjectPicW + x)];
                    const u32 c = emu::Nes::colorRgba(v == 1 ? 0x28 : v == 2 ? 0x18 : 0x0F);
                    wrong += with.image[i] != (v ? c : without.image[i]);
                }
            std::printf("object $%02X: %d pixels differ from its picture\n", id, wrong);
            return wrong == 0;
        };
        for (u8 id : {0x13, 0xC0, 0xDB, 0xE0, 0x80}) CHECK(matches(o, id, 0x02));
        CHECK(matches(o, 0x08, 0x02));
        for (int k = 0; k < kClimberLooks; ++k) {
            ObjectEdits e = o;
            lookOf(e, 0x1C) = static_cast<ClimberLook>(k);
            CHECK(matches(e, 0x1C, 0x00));
        }
    }
    // Every look walks the original's way, in the room the climber is used in.
    for (auto [id, room] : std::initializer_list<std::pair<int, int>>{{0x1C, 0x8A}, {0x40, 0xDD}, {0x20, 0xBF}}) {
        const auto path = rr.traceObjects(room, prgOf(rom), 600);
        for (int k = 0; k < kClimberLooks; ++k) {
            RoomBank b = doc.bank();
            lookOf(b.objectEdits, static_cast<u8>(id)) = static_cast<ClimberLook>(k);
            Rom r = rom;
            CHECK(encodeRoomBank(b, r, &err));
            CHECK(rr.traceObjects(room, prgOf(r), 600) == path);
        }
        std::printf("climber $%02X, room $%02X: %zu frames\n", id, room, path.size());
        CHECK(path.size() > 100);
    }

    std::printf(failures ? "%d check(s) failed\n" : "object edits: all checks passed\n", failures);
    return failures ? 1 : 0;
}
