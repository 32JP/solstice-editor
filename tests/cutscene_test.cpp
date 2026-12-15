// The intro and ending rooms edited as rooms ($FD and $FE in the editor): decoding and encoding, their two pointers in
// bank 0, and that the game's own cut-scenes show what the editor shows.
//   cutscene_test <rom> <outdir>
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <string>

#include "app/document.hpp"
#include "core/lint.hpp"
#include "core/png.hpp"
#include "emu/nes.hpp"
#include <nlohmann/json.hpp>
#include "render/room_renderer.hpp"
#include "render/tile_solver.hpp"

using namespace sol;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

namespace {

struct Scene {
    bool shown = false;                     // the room's background was on screen as `expected`
    std::vector<std::uint32_t> image;       // the last frame, with the scene's sprites
};

// Plays a cut-scene of `rom`: from where the game enters its first room, the code there is replaced (in the emulator)
// by a call of the scene.
Scene play(const Rom& rom, int room, const std::vector<std::uint32_t>& expected) {
    Scene out;
    emu::Nes nes;
    std::string err;
    if (!nes.load(rom.bytes(), &err)) return out;
    nes.setBreakpoint(0, RoomRenderer::kRoomEntryPc);
    for (int f = 0; f < 6000 && !nes.breakpointHit(); ++f) {
        nes.setButtons(f > 100 && f % 60 < 4 ? emu::kStart : 0);
        if (!nes.runFrame() && !nes.breakpointHit()) return out;
    }
    if (!nes.breakpointHit()) return out;
    nes.clearBreakpoint();
    nes.setButtons(0);
    // LDY #$04 (the scene's first actor set) / JSR scene / JMP to itself
    const std::uint16_t pc = RoomRenderer::kRoomEntryPc, scene = room == kIntroRoom ? 0x858C : 0x843D;
    const std::uint16_t loop = static_cast<std::uint16_t>(pc + 5);
    const std::uint8_t code[] = {0xA0, 0x04, 0x20, lo(scene), hi(scene), 0x4C, lo(loop), hi(loop)};
    std::copy(std::begin(code), std::end(code), nes.prg().begin() + (pc - 0x8000));
    for (int f = 0; f < 240; ++f) {
        if (!nes.runFrame()) return out;
        if (out.shown || !(nes.ppu().mask & 0x08)) continue;
        std::vector<std::uint32_t> bg;
        RoomRenderer::renderBackground(nes.ppu(), nes.ntPage(), bg);
        out.shown = bg == expected;
    }
    nes.frameToRgba(out.image);
    return out;
}

int colours(const std::vector<std::uint32_t>& img) {
    std::vector<std::uint32_t> c(img);
    std::sort(c.begin(), c.end());
    return static_cast<int>(std::unique(c.begin(), c.end()) - c.begin());
}

std::vector<u8> prgOf(const Rom& rom) { return {rom.bytes().begin() + Rom::kHeaderSize, rom.bytes().end()}; }

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: cutscene_test <rom> <outdir>\n");
        return 2;
    }
    const std::string outDir = argv[2];
    std::string err, notice;
    Rom rom;
    if (!rom.load(argv[1], &err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }

    // --- decoding: the rooms as they are in the ROM -------------------------------------
    RoomBank raw;
    CHECK(decodeRoomBank(rom, raw, &err));
    CHECK(cutsceneLoaders(rom).found);
    CHECK(roomDataAddress(rom, kIntroRoom) == RoomBankLayout::kOriginalIntro);
    CHECK(roomDataAddress(rom, kEndingRoom) == RoomBankLayout::kOriginalEnding);
    CHECK(raw.room(kIntroRoom).sprites.empty() && raw.room(kIntroRoom).blocks.empty());
    CHECK(raw.room(kEndingRoom).sprites.size() == 3 && raw.room(kEndingRoom).blocks.size() == 11);
    CHECK(raw.room(kEndingRoom).sprites[0].id == raw.room(0xE2).sprites[0].id);
    CHECK(raw.aliasesOf(kEndingRoom) == std::vector<int>{kEndingRoom});
    {
        Rom same = rom;
        CHECK(encodeRoomBank(raw, same, &err));
        CHECK(same.bytes() == rom.bytes());
    }

    // --- opening leaves the ending's objects out, and that is all -------------------------
    Document doc;
    CHECK(doc.open(argv[1], &err));
    CHECK(doc.droppedCutsceneObjects() == 3 && !doc.dirty());
    CHECK(doc.bank().room(kEndingRoom).sprites.empty() && !doc.roomModified(kEndingRoom));
    CHECK(doc.usedBytes() + 15 == raw.usedBytes());
    CHECK(doc.rebuild(&err, &notice));
    for (std::size_t i = 0; i < rom.bytes().size(); ++i) {
        const std::size_t ending = Rom::kHeaderSize + 3 * Rom::kBankSize + (RoomBankLayout::kOriginalEnding - 0x8000u);
        if (rom.bytes()[i] != doc.builtRom().bytes()[i] && (i < ending || i >= ending + (RoomBankLayout::kRegionEnd - RoomBankLayout::kOriginalEnding))) {
            CHECK(!"a byte outside the ending room changed");
            break;
        }
    }

    // --- the game's cut-scenes show the rooms as the editor does ----------------------------
    RoomRenderer renderer;
    CHECK(renderer.init(rom.bytes(), &err));
    for (int id : {kIntroRoom, kEndingRoom}) {
        const RoomRender now = renderer.render(id, doc.builtPrg()), before = renderer.render(id, prgOf(rom));
        CHECK(now.ok && before.ok && colours(now.background) == 4);
        CHECK(now.background == before.background);
        const auto& pal = doc.bank().extras.introPal;
        CHECK(std::equal(pal.begin(), pal.begin() + 4, now.ppu.palette.begin()));
        const Scene a = play(rom, id, before.background), b = play(doc.builtRom(), id, now.background);
        CHECK(a.shown && b.shown);
        CHECK(id == kIntroRoom || a.image == b.image);  // the three objects were never shown
        writePng(outDir + (id == kIntroRoom ? "/cutscene_intro.png" : "/cutscene_ending.png"), 256, 240, b.image);
    }

    // --- edits: blocks, special blocks and the palette; the rooms no longer fit where they were -------------
    doc.beginChange();
    const std::vector<u8> cleanPrg = doc.builtPrg();
    for (int id : {kIntroRoom, kEndingRoom}) {
        Room& r = doc.bank().room(id);
        NormalBlock b;
        b.graphics = 0x05;
        b.xy = 0x44;
        r.blocks.push_back(b);
        SpecialBlock s;
        s.type = kSpecialSpikes;
        s.graphics = 0x03;
        s.xy = 0x33;
        r.specials.push_back(s);
    }
    doc.bank().extras.introPal[1] = 0x21;
    CHECK(doc.rebuild(&err, &notice));  // the 128 KB ROM's unused room data makes way
    for (int id : {kIntroRoom, kEndingRoom}) {
        TileSolveResult t = solveRoomTiles(renderer, doc.buildBase(), doc.bank(), id);
        CHECK(t.ok);
        // The original ending uses most of the 127 block tiles: the editor shares some, as in any other room.
        if (t.render.tilesOverflowed()) {
            TileOptimizeResult o = optimizeRoomTiles(renderer, doc.buildBase(), doc.bank(), id);
            CHECK(o.improved && o.fits);
            if (o.improved) doc.bank() = std::move(o.bank);
            const ManualTileCheck m = checkManualTiles(renderer, doc.buildBase(), doc.bank(), id);
            CHECK(m.ok && m.fits);
            if (m.tilesFixed > 0) doc.bank() = m.bank;
        }
        CHECK(doc.bank().room(id).palette == raw.room(id).palette);  // the palette shown is not written into the room
    }
    const std::string edited = outDir + "/cutscene_test_edited.nes";
    CHECK(doc.saveRom(edited, &err));
    Document again;
    CHECK(again.open(edited, &err));
    CHECK(again.droppedCutsceneObjects() == 0);
    CHECK(again.rebuild(&err, &notice) && again.builtRom().bytes() == doc.builtRom().bytes());
    for (int id = 0; id < kRoomSlots; ++id) CHECK(again.bank().room(id) == doc.bank().room(id));
    CHECK(again.bank().extras.introPal[1] == 0x21);
    CHECK(roomDataAddress(again.baseRom(), kEndingRoom) != RoomBankLayout::kOriginalEnding);
    for (int id : {kIntroRoom, kEndingRoom}) {
        const RoomRender now = renderer.render(id, again.builtPrg());
        CHECK(now.ok && now.background != renderer.render(id, cleanPrg).background);
        const Scene s = play(again.builtRom(), id, now.background);
        CHECK(s.shown);
        if (!s.shown) std::fprintf(stderr, "%s: the cut-scene shows something else than the editor\n", roomName(id).c_str());
        writePng(outDir + (id == kIntroRoom ? "/cutscene_intro_edited.png" : "/cutscene_ending_edited.png"), 256, 240, s.image);
        for (const LintIssue& i : lintRoom(again.bank(), id)) CHECK(i.level != LintIssue::Level::Error);
    }
    // Other rooms are as before.
    for (int id : {0x00, 0x40, 0xE2, 0xFC}) CHECK(renderer.render(id, again.builtPrg()).background == renderer.render(id, prgOf(rom)).background);

    // --- undo, JSON, clearing ----------------------------------------------------------------
    CHECK(doc.undo() && doc.bank().room(kIntroRoom) == raw.room(kIntroRoom));
    const std::string path = outDir + "/cutscene_test.json";
    CHECK(again.exportJson(path, &err) && doc.importJson(path, &err));
    for (int id : {kIntroRoom, kEndingRoom}) CHECK(doc.bank().room(id) == again.bank().room(id));
    {
        // An export from before the editor had these rooms: the current ones stay.
        nlohmann::json j;
        std::ifstream(path) >> j;
        const int intro = j["cutsceneRooms"][0], ending = j["cutsceneRooms"][1];
        CHECK(intro == static_cast<int>(j["rooms"].size()) - 2 && ending == intro + 1);
        j.erase("cutsceneRooms");
        j["rooms"].erase(static_cast<std::size_t>(ending));
        j["rooms"].erase(static_cast<std::size_t>(intro));
        auto& layout = j["layout"];
        for (std::size_t i = layout.size(); i-- > 0;)
            if (layout[i].contains("room") && layout[i]["room"].get<int>() >= intro) layout.erase(i);
        std::ofstream(path) << j;
        Document old;
        CHECK(old.open(argv[1], &err) && old.importJson(path, &err) && old.rebuild(&err, &notice));
        for (int id : {kIntroRoom, kEndingRoom}) CHECK(old.bank().room(id) == old.original().room(id));
        RoomBank b;
        CHECK(decodeRoomBank(old.builtRom(), b, &err) && b.room(kEndingRoom) == old.original().room(kEndingRoom));
    }
    again.clearAll();
    CHECK(again.rebuild(&err, &notice));
    RoomBank cleared;
    CHECK(decodeRoomBank(again.builtRom(), cleared, &err));
    for (int id : {kIntroRoom, kEndingRoom}) CHECK(cleared.room(id) == doc.bank().room(id));

    if (failures == 0) std::printf("OK: the cut-scene rooms are shown by the game as edited\n");
    return failures ? 1 : 0;
}
