// Tests for the editing core: undo/redo, space handling, saving, and that a saved ROM
// runs the edited room in the game (fresh boot in the emulator).
#include <algorithm>
#include <cstdio>
#include <string>

#include "app/document.hpp"
#include "core/png.hpp"
#include "render/room_renderer.hpp"

using namespace sol;

static int failures = 0;
#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                      \
        }                                                                    \
    } while (0)

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: document_test <rom> <outdir>\n");
        return 2;
    }
    const std::string romPath = argv[1], outDir = argv[2];
    std::string err, notice;

    Document doc;
    CHECK(doc.open(romPath, &err));
    CHECK(!doc.dirty());
    const Room original = doc.bank().room(0x0E);

    // --- undo / redo -------------------------------------------------------------------
    doc.beginChange();
    doc.bank().room(0x0E).blocks.pop_back();
    CHECK(doc.dirty());
    CHECK(doc.roomModified(0x0E));
    CHECK(doc.undo());
    CHECK(doc.bank().room(0x0E) == original);
    CHECK(doc.redo());
    CHECK(doc.bank().room(0x0E).blocks.size() == original.blocks.size() - 1);
    CHECK(doc.undo());

    // Coalesced changes (e.g. dragging) make one undo step.
    doc.beginChange(true);
    doc.bank().room(0x0E).blocks[0].z = 3;
    doc.beginChange(true);
    doc.bank().room(0x0E).blocks[0].z = 4;
    doc.endCoalescing();
    CHECK(doc.undo());
    CHECK(doc.bank().room(0x0E) == original);
    CHECK(!doc.canUndo());

    // --- space: growing past capacity reclaims unused data, then fails -----------------
    {
        Document d2;
        CHECK(d2.open(romPath, &err));
        d2.beginChange();
        NormalBlock b;
        for (int i = 0; i < 60; ++i) d2.bank().room(0x0E).blocks.push_back(b);  // +240 bytes (< 269 reclaimable)
        notice.clear();
        CHECK(d2.rebuild(&err, &notice));
        // A 256 KB ROM has 6158 bytes more (bank 3's second room region): nothing to reclaim, and it all fits.
        const bool bigger = d2.bank().capacity > RoomBankLayout::capacity();
        CHECK(bigger ? notice.empty() : !notice.empty());
        for (int i = 0; i < 25; ++i) d2.bank().room(0x0E).blocks.push_back(b);  // over the 128 KB ROM's capacity
        if (bigger) {
            CHECK(d2.rebuild(&err, &notice));
        } else {
            CHECK(!d2.rebuild(&err, &notice));
            CHECK(err.find("bytes") != std::string::npos);
        }
    }

    // --- an edit that goes over the space is taken back, with its undo step --------------
    {
        Document d;
        std::string added;
        CHECK(d.open(romPath, &err));
        CHECK(!d.revertToLastBuilt(&added));  // nothing built yet
        CHECK(d.rebuild(&err, &notice));
        // Fill rooms with blocks until nothing is free.
        NormalBlock b;
        int id = 0;
        d.beginChange();
        for (;;) {
            auto& blocks = d.bank().room(id).blocks;
            if (blocks.size() >= 250) {
                ++id;
                continue;
            }
            blocks.push_back(b);
            if (d.rebuild(&err, &notice)) continue;
            blocks.pop_back();
            break;
        }
        CHECK(d.rebuild(&err, &notice));
        const RoomBank full = d.bank();
        auto same = [&](const RoomBank& x) {
            bool ok = x.rooms.size() == full.rooms.size();
            for (int i = 0; ok && i < kRoomSlots; ++i) ok = x.room(i) == full.room(i);
            return ok;
        };
        const std::vector<u8> prg = d.builtPrg();
        d.markSaved();
        auto refused = [&](const std::string& what) {
            CHECK(!d.rebuild(&err, &notice));
            CHECK(d.revertToLastBuilt(&added));
            if (added != what) std::fprintf(stderr, "added: %s\n", added.c_str());
            CHECK(added == what);
            CHECK(same(d.bank()) && !d.dirty());
            CHECK(d.rebuild(&err, &notice) && d.builtPrg() == prg);
        };
        d.beginChange();
        d.bank().room(0x0E).blocks.push_back(b);
        refused("block");
        d.beginChange();
        for (int i = 0; i < 2; ++i) d.bank().room(0x0E).specials.push_back({});
        d.bank().room(0x0E).sprites.push_back({});
        refused("2 special blocks and object");
        d.beginChange();
        for (Exit& e : d.bank().room(0x0E).exits) e.present = true;
        CHECK(!d.rebuild(&err, &notice) && d.revertToLastBuilt(&added) && added.find("exit") != std::string::npos);
        CHECK(d.rebuild(&err, &notice));
        d.unshareRoom(0xA2);
        refused("copy of the room");
        // Several changes before the next build, then one undo: back to before the fill.
        d.beginChange();
        d.beginChange();
        d.bank().room(0x0E).blocks.push_back(b);
        refused("block");
        CHECK(d.undo() && !d.canUndo());
        CHECK(d.rebuild(&err, &notice));
        // A refused edit keeps the redo steps.
        CHECK(d.canRedo());
        d.beginChange();
        for (int i = 0; i < 3000; ++i) d.bank().room(0x0E).blocks.push_back(b);
        CHECK(!d.rebuild(&err, &notice) && d.revertToLastBuilt(&added) && added == "3000 blocks");
        CHECK(d.redo() && same(d.bank()));
        // With the space full, removing works and makes room again.
        CHECK(d.rebuild(&err, &notice));
        d.beginChange();
        d.bank().room(0x0E).blocks.pop_back();
        CHECK(d.rebuild(&err, &notice));
        d.beginChange();
        d.bank().room(0x0E).blocks.push_back(b);
        CHECK(d.rebuild(&err, &notice));
    }

    // --- edit, save, reload ------------------------------------------------------------
    doc.beginChange();
    Room& r = doc.bank().room(0x0E);
    r.palette = {0x21, 0x11, 0x31};
    r.blocks.erase(r.blocks.begin(), r.blocks.begin() + 5);
    NormalBlock extra;
    extra.xy = 0x44;
    extra.z = 0;
    r.blocks.push_back(extra);
    const Room edited = r;
    const std::string savePath = outDir + "/document_test_edited.nes";
    CHECK(doc.saveRom(savePath, &err));
    CHECK(!doc.dirty());

    Document reloaded;
    CHECK(reloaded.open(savePath, &err));
    CHECK(reloaded.bank().room(0x0E) == edited);
    for (int id = 0; id < RoomBankLayout::kRoomCount; ++id)
        if (id != 0x0E) CHECK(reloaded.bank().room(id) == doc.original().room(id));

    // --- the saved ROM runs the edited room in the game --------------------------------
    RoomRenderer fromSaved, fromOriginal;
    CHECK(fromSaved.init(reloaded.baseRom().bytes(), &err));
    CHECK(fromOriginal.init(doc.baseRom().bytes(), &err));
    const RoomRender a = fromSaved.render(0x0E);
    const RoomRender b = fromOriginal.render(0x0E);
    const RoomRender inEditor = fromOriginal.render(0x0E, doc.builtPrg());
    CHECK(a.ok && b.ok && inEditor.ok);
    CHECK(a.background != b.background);
    CHECK(a.background == inEditor.background);  // what the editor shows is what the saved ROM shows
    writePng(outDir + "/document_test_saved_0E.png", 256, 240, a.image);

    // Another room is unaffected by repacking.
    const RoomRender c = fromSaved.render(0x40), d = fromOriginal.render(0x40);
    CHECK(c.ok && d.ok && c.background == d.background);

    // --- JSON export / import ----------------------------------------------------------
    const std::string jsonPath = outDir + "/document_test_rooms.json";
    CHECK(doc.exportJson(jsonPath, &err));
    Document fresh;
    CHECK(fresh.open(romPath, &err));
    CHECK(fresh.importJson(jsonPath, &err));
    CHECK(fresh.bank().room(0x0E) == edited);

    // --- clear all data ----------------------------------------------------------------
    {
        Document c2;
        CHECK(c2.open(romPath, &err));
        CHECK(c2.bank().demos.loaded && c2.bank().demos.bytesUsed() == kDemoPoolEnd - kDemoPoolStart);  // the original's input fills the original space
        const Rom before = c2.baseRom();
        c2.beginChange();
        c2.bank().room(1).size = 3;
        c2.clearAll();
        CHECK(!c2.canUndo() && !c2.undo() && c2.dirty());
        const std::string clearedPath = outDir + "/document_test_cleared.nes";
        CHECK(c2.saveRom(clearedPath, &err));
        Document c3;
        CHECK(c3.open(clearedPath, &err));
        const Room blank = blankRoom();
        CHECK(roomDims(blank.size).x == 3 && roomDims(blank.size).y == 3);
        for (int id = 0; id < RoomBankLayout::kRoomCount; ++id) {
            CHECK(c3.bank().room(id) == blank);
            CHECK(c3.bank().aliasesOf(id).size() == 1);
        }
        const TriggerTables& t = c3.bank().triggers;
        CHECK(t.loaded && t.exits.empty() && t.objects.empty() && t.staff5Room == kNoRoom && t.staff6Room == kNoRoom);
        for (int k = 0; k < kRouteCount; ++k) {
            CHECK(c3.bank().routes.route(k).empty());
            CHECK(c3.bank().routes.sharedWith(k).size() == 1);
        }
        const Demos& dm = c3.bank().demos;
        for (std::size_t k = 0; k < kDemoCount; ++k) {
            CHECK(dm.room[k] == 0 && dm.exit[k] == 1);
            CHECK((dm.inputs[static_cast<std::size_t>(dm.inputOf[k])] == std::vector<u8>{0xFE, 0x01, 0xFE, 0x40, 0xFF}));
        }
        const TeleporterSite ts = teleporterSite(c3.baseRom());  // bank 0, or bank 4 in a 256 KB ROM
        CHECK(before.read(ts.bank, ts.table) == 0xB2);
        CHECK(c3.bank().teleporters.loaded && c3.bank().teleporters.entries.empty());
        for (u16 a = ts.table; a < ts.end; ++a) CHECK(c3.baseRom().read(ts.bank, a) == 0xFF);
        // Only the known tables change (and where bank 0 has the cut-scene rooms' addresses: their data stays, but
        // moves with the other rooms); code and graphics stay.
        for (int id : {kIntroRoom, kEndingRoom}) CHECK(c3.bank().room(id) == c2.original().room(id) && c3.bank().room(id) == doc.bank().room(id));
        const CutsceneLoaders cut = cutsceneLoaders(before);
        const Rom after = c3.baseRom();
        auto in = [](unsigned a, unsigned lo, unsigned hi) { return a >= lo && a < hi; };
        bool other = false;
        for (int b = 0; b < after.bankCount(); ++b)
            for (unsigned a = 0x8000; a < 0x10000; ++a) {
                if (before.read(b, static_cast<u16>(a)) == after.read(b, static_cast<u16>(a))) continue;
                const bool ok = b == 0 ? in(a, 0xBAB2, 0xBBA0) || in(a, kTeleporterTable, kTeleporterTableEnd) || in(a, 0x9D42, 0x9D6F) || in(a, 0x9DD3, 0x9DF8) ||
                                             a == cut.code[0] + 1u || a == cut.code[0] + 5u || a == cut.code[1] + 1u || a == cut.code[1] + 5u ||
                                             a == kStaff5RoomOperand || a == kStaff6RoomOperand
                                : b == 3 ? in(a, 0x8000, RoomBankLayout::kRegionEnd) || in(a, kRoutePtrLo, kRoutePoolEnd)
                                         : b == 4 && in(a, 0x8200, 0x8F00);  // the expanded ROM's tables
                if (!ok) other = true;
            }
        CHECK(!other);
        // JSON keeps the cleared demos.
        const std::string cj = outDir + "/document_test_cleared.json";
        CHECK(c3.exportJson(cj, &err));
        Document c4;
        CHECK(c4.open(romPath, &err) && c4.importJson(cj, &err));
        CHECK(c4.bank().demos == dm && c4.bank().teleporters.entries.empty() && c4.bank().room(0xA2) == blank);

        // ...and the original's pairs come back the same way.
        Document c5;
        CHECK(doc.exportJson(cj, &err) && c5.open(clearedPath, &err) && c5.importJson(cj, &err));
        CHECK(c5.bank().teleporters == doc.bank().teleporters && c5.bank().teleporters.entries.size() == 6);

        // The cleared ROM starts, and the title screen plays all six demos and goes on.
        RoomRenderer cr;
        CHECK(cr.init(after.bytes(), &err));
        const RoomRender shot = cr.render(0);
        CHECK(shot.ok);
        writePng(outDir + "/document_test_cleared_00.png", 256, 240, shot.image);
        emu::Nes nes;
        CHECK(nes.load(after.bytes(), &err));
        std::vector<int> demos;
        int prev = 0, inDemo = 0, minInDemo = 100000;
        for (int f = 0; f < 60000 && demos.size() < 8; ++f) {
            if (!nes.runFrame()) {
                CHECK(!"emulator jammed");
                break;
            }
            const auto& ram = nes.ram();
            const int d = ram[0x7A2];  // demo number
            if (d != prev) {
                if (prev) minInDemo = std::min(minInDemo, inDemo);
                demos.push_back(d);
                std::printf("frame %d: demo %d\n", f, d);
                if (d == 3) {
                    std::vector<std::uint32_t> img;
                    for (int i = 0; i < 90; ++i) nes.runFrame();
                    nes.frameToRgba(img);
                    writePng(outDir + "/document_test_cleared_demo.png", 256, 240, img);
                    std::printf("demo 3: room %02X pos %02X %02X %02X counter %02X\n", ram[0x15], ram[0x2D], ram[0x31], ram[0x35], ram[0x7A5]);
                }
                prev = d;
                inDemo = 0;
            }
            ++inDemo;
        }
        CHECK((demos.size() == 8 && demos[1] == 6 && demos[2] == 1 && demos[6] == 5 && demos[7] == 6));
        std::printf("shortest demo loop %d frames\n", minInDemo);
    }

    if (failures == 0) std::printf("OK: document tests passed\n");
    return failures ? 1 : 0;
}
