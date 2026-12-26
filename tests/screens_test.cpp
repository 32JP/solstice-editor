// The game's still screens (RoomRenderer::renderScreen) and the cut-scenes' order and portraits (core/texts.hpp): the previews
// are drawn, a portrait can be shown by any cut-scene, and the game plays the opening and the ending in the edited order.
//   screens_test <rom> <outdir>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <future>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "app/document.hpp"
#include "core/layout.hpp"
#include "core/png.hpp"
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

namespace {

using Image = std::vector<std::uint32_t>;

// Rows y0..y1-1 of a 256 pixel wide picture.
Image rows(const Image& img, int y0, int y1) {
    if (img.size() != 256u * 240u) return {};
    return Image(img.begin() + y0 * 256, img.begin() + y1 * 256);
}
constexpr int kTextTop = 18 * 8;  // the original texts start at row 18, under the portrait

// The cut-scene entries (1-9) the game shows, in order, and 0 for the opening's second room scene. The opening: from the title screen, pressing Start until it begins.
// The ending: from the first room, as if the game had been completed there.
std::vector<int> played(const Rom& rom, bool ending) {
    std::vector<int> out;
    emu::Nes nes;
    std::string err;
    if (!nes.load(rom.bytes(), &err)) return out;
    constexpr RomAddr kStory{0, 0x8500}, kRoomScene{0, 0x8542}, kShow{0, 0x86F5}, kShown{0, 0x8769}, kEnding{0, 0x815A}, kEndingOver{0, 0x833D};
    auto runTo = [&](int maxFrames, bool pressStart) {
        for (int f = 0; f < maxFrames; ++f) {
            nes.setButtons(pressStart && f > 100 && f % 60 < 4 ? emu::kStart : 0);
            if (!nes.runFrame()) return nes.breakpointHit();
        }
        return false;
    };
    nes.setBreakpoint(0, ending ? RoomRenderer::kRoomEntryPc : kStory);
    if (!runTo(6000, true)) return out;
    if (ending) nes.cpu().pc = kEnding;
    nes.setButtons(0);
    nes.setBreakpoint(0, kShow);
    nes.addBreakpoint(0, kShown);
    if (!ending) nes.addBreakpoint(0, kRoomScene);
    nes.addBreakpoint(0, ending ? kEndingOver : RoomRenderer::kRoomEntryPc);
    if (!ending) nes.resume();
    while (runTo(3000, false)) {
        const u16 at = nes.breakpointAddr();
        if (at == kShow) out.push_back(nes.cpu().x);
        else if (!ending && at == kRoomScene) out.push_back(0);
        else if (at == kShown) {
            // Do not wait for the screen's whole time: one round of its loop.
            for (int e = 1; e <= kCutsceneTexts; ++e) nes.prg()[static_cast<std::size_t>(addrOf(0, 0x87BC) - 0x8000 + e)] = 1;
        } else return out;
        nes.resume();
    }
    return {};
}

// The picture shortly after each room scene has started, and how many PPU accesses came while it was drawing. Leaving out the
// screens before a scene must change neither.
struct Scenes {
    std::vector<Image> images;
    unsigned long long busy = 0;
};
Scenes scenes(const Rom& rom, bool ending) {
    Scenes out;
    emu::Nes nes;
    std::string err;
    if (!nes.load(rom.bytes(), &err)) return out;
    constexpr RomAddr kStory{0, 0x8500}, kSceneRuns{0, 0x85E5}, kEnding{0, 0x815A}, kEndingOver{0, 0x833D}, kTimes{0, 0x87BC};
    const std::array<RomAddr, 3> kEndingScenes = {RomAddr{0, 0x81EB}, RomAddr{0, 0x8222}, RomAddr{0, 0x82E5}};
    for (int e = 1; e <= kCutsceneTexts; ++e) nes.prg()[static_cast<std::size_t>(kTimes - 0x8000 + e)] = 1;
    auto runTo = [&](int maxFrames, bool pressStart) {
        for (int f = 0; f < maxFrames && !nes.breakpointHit(); ++f) {
            nes.setButtons(pressStart && f > 100 && f % 60 < 4 ? emu::kStart : 0);
            nes.runFrame();
        }
        nes.setButtons(0);
        return nes.breakpointHit();
    };
    nes.setBreakpoint(0, ending ? RoomRenderer::kRoomEntryPc : kStory);
    if (!runTo(6000, true)) return out;
    const auto start = nes.ppu().busyAccesses;
    if (ending) nes.cpu().pc = kEnding;
    for (std::size_t k = 0; k < (ending ? 3u : 2u); ++k) {
        if (ending) nes.setBreakpoint(0, kEndingScenes[k]);
        else {  // the second scene: from its own start on
            nes.setBreakpoint(0, k == 0 ? addrOf(0, 0x858C) : addrOf(0, 0x8542));
            if (!runTo(3000, false)) return out;
            nes.setBreakpoint(0, kSceneRuns);
        }
        if (!runTo(3000, false)) return out;
        nes.clearBreakpoint();
        for (int f = 0; f < 3; ++f) nes.runFrame();
        out.images.emplace_back();
        nes.frameToRgba(out.images.back());
    }
    nes.setBreakpoint(0, ending ? kEndingOver : RoomRenderer::kRoomEntryPc);
    if (!runTo(3000, false)) out.images.clear();
    out.busy = static_cast<unsigned long long>(nes.ppu().busyAccesses - start);
    return out;
}

std::vector<int> shownIn(const GameTexts& t, bool ending) {
    std::vector<int> v;
    if (!ending) {  // 0: the room scene between the two parts
        for (int e = 1; e <= t.openingTotal(); ++e) v.push_back(e);
        v.insert(v.begin() + t.openingCutscenes[0], 0);
        return v;
    }
    for (int e : t.endingCutscenes)
        if (e >= 0) v.push_back(e + 1);
    return v;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: screens_test <rom> <outdir>\n");
        return 2;
    }
    const std::string outDir = argv[2];
    std::string err, notice;
    Document doc;
    if (!doc.open(argv[1], &err) || !doc.rebuild(&err, &notice)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    RoomRenderer renderer;
    CHECK(renderer.init(doc.baseRom().bytes(), &err));

    // --- every screen is drawn, with the palettes the window lists --------------------------------------
    struct Want {
        GameScreen screen;
        int index;
        std::vector<int> palettes;  // the sub-palettes seen (0-3 background, 4-7 sprites)
    };
    const std::vector<Want> wanted = {
        {GameScreen::Cutscene, 1, {0, 1, 2, 3, 4, 5, 6}}, {GameScreen::Cutscene, 2, {0, 1, 3, 4, 5, 6, 7}}, {GameScreen::Cutscene, 3, {0, 1, 4, 5, 6}},
        {GameScreen::Cutscene, 6, {0, 1, 2, 3, 4, 5, 6}}, {GameScreen::Cutscene, 9, {0, 1, 5, 6}},          {GameScreen::GameOver, 0, {0}},
        {GameScreen::Continue, 0, {0}},                   {GameScreen::Staff, 0, {0, 2, 4, 7}},             {GameScreen::Item, 0x00, {0, 1}},
        {GameScreen::Item, 0x10, {0, 1}},                 {GameScreen::Item, 0x11, {0, 1, 2, 3}},           {GameScreen::Item, 0x15, {0, 1}},
        {GameScreen::Item, 0x19, {0, 1}},                 {GameScreen::Item, 0x1B, {0, 1, 2, 3}},           {GameScreen::Item, 0x2B, {0, 1}},
        {GameScreen::Title, 1, {0, 1, 2, 3}},             {GameScreen::Title, 2, {0, 1, 2, 3}},             {GameScreen::TheEnd, 0, {0}},
        {GameScreen::Title, 0, {0, 1, 2, 3, 4, 5, 6}},
    };
    for (const Want& w : wanted) {
        const ScreenRender r = renderer.renderScreen(w.screen, w.index, doc.builtPrg());
        std::vector<int> seen;
        for (int s = 0; s < 8; ++s)
            if (r.usesPalette(s)) seen.push_back(s);
        if (!r.ok || seen != w.palettes) std::fprintf(stderr, "screen %d/%d: ok %d\n", static_cast<int>(w.screen), w.index, r.ok);
        CHECK(r.ok && seen == w.palettes);
    }

    // --- the title picture is what a started game shows ------------------------------------------------
    {
        emu::Nes nes;
        CHECK(nes.load(doc.builtRom().bytes(), &err));
        constexpr RomAddr kTitleShown{0, 0xBDCF};
        nes.setBreakpoint(0, kTitleShown);
        for (int f = 0; f < 3000 && !nes.breakpointHit(); ++f) nes.runFrame();
        CHECK(nes.breakpointHit() && nes.peek(0x07A7) == 0);  // ram_07A7_title_page
        nes.clearBreakpoint();
        for (int f = 0; f < 4; ++f) CHECK(nes.runFrame());
        Image img;
        nes.frameToRgba(img);
        const Image drawn = renderer.renderScreen(GameScreen::Title, 0, doc.builtPrg()).image;
        CHECK(rows(img, 8, 240) == rows(drawn, 8, 240));
        std::printf("title picture's top row: %s\n", rows(img, 0, 8) == rows(drawn, 0, 8) ? "the same" : "differs");
    }

    // --- the original order and portraits ------------------------------------------------------------
    const GameTexts& t0 = doc.original().texts;
    CHECK(t0.cutsceneScenesOk && t0.staffPalOk);
    CHECK((t0.cutscenePortrait == std::array<int, kCutsceneTexts>{kPrincessOpening, kShadaxPortrait, kMorbiusPortrait, kShadaxPortrait, kMorbiusPortrait,
                                                                  kPrincessEnding, kMorbiusPortrait, kShadaxPortrait, kMorbiusDefeated}));
    CHECK((t0.endingCutscenes == std::array<int, kEndingCutscenes>{5, 1, 6, 7, 8}));
    CHECK((t0.staffPal == std::array<u8, 3>{0x10, 0x20, 0x30}));
    CHECK(played(doc.builtRom(), false) == shownIn(t0, false));
    CHECK(played(doc.builtRom(), true) == shownIn(t0, true));
    std::vector<Image> before(1);
    for (int e = 1; e <= kCutsceneTexts; ++e) before.push_back(renderer.renderScreen(GameScreen::Cutscene, e, doc.builtPrg()).image);
    {
        // Choosing the portrait an entry already has changes nothing (its attributes are the ones in the ROM), and the
        // defaults for older files are the original game's.
        GameTexts same = t0;
        for (int e = 0; e < kCutsceneTexts; ++e) CHECK(setCutscenePortrait(same, e, t0.cutscenePortrait[static_cast<std::size_t>(e)]));
        CHECK(same == t0);
        setOriginalCutscenes(same);
        CHECK(same == t0);
        swapCutscenes(same, 1, 3);
        CHECK(!(same == t0));
        swapCutscenes(same, 3, 1);
        CHECK(same == t0);
    }

    // --- every portrait in every cut-scene: the picture of one, the text of the other ----------------
    const std::array<int, kPortraits> shows = {1, 6, 2, 3, 9};  // an original entry with each portrait
    for (int p = 0; p < kPortraits; ++p) {
        doc.beginChange();
        for (int e = 0; e < kCutsceneTexts; ++e) CHECK(setCutscenePortrait(doc.bank().texts, e, p));
        CHECK(doc.rebuild(&err, &notice));
        for (int e = 1; e <= kCutsceneTexts; ++e) {
            const Image now = renderer.renderScreen(GameScreen::Cutscene, e, doc.builtPrg()).image;
            const bool ok = !now.empty() && rows(now, 0, kTextTop) == rows(before[static_cast<std::size_t>(shows[static_cast<std::size_t>(p)])], 0, kTextTop) &&
                            rows(now, kTextTop, 240) == rows(before[static_cast<std::size_t>(e)], kTextTop, 240);
            if (!ok) std::fprintf(stderr, "portrait %s in cut-scene %d\n", portraitName(p), e);
            CHECK(ok);
        }
    }
    while (doc.canUndo()) doc.undo();

    // --- another order: the opening's second and last screen swapped, and the ending's first and last ----
    doc.beginChange();
    GameTexts& t = doc.bank().texts;
    swapCutscenes(t, 1, 4);  // entry 2 is in the ending as well: the ending follows
    CHECK(t.endingCutscenes[1] == 4);
    std::swap(t.endingCutscenes[0], t.endingCutscenes[4]);
    t.staffPal = {0x16, 0x26, 0x36};
    CHECK(doc.rebuild(&err, &notice));
    if (!err.empty()) std::fprintf(stderr, "%s\n", err.c_str());
    CHECK(renderer.renderScreen(GameScreen::Cutscene, 2, doc.builtPrg()).image == before[5]);
    CHECK(renderer.renderScreen(GameScreen::Cutscene, 5, doc.builtPrg()).image == before[2]);
    CHECK(played(doc.builtRom(), false) == shownIn(t, false));
    CHECK((played(doc.builtRom(), true) == std::vector<int>{9, 5, 7, 8, 6}));
    CHECK(renderer.renderScreen(GameScreen::Staff, 0, doc.builtPrg()).ppu.palette[1] == 0x16);
    {
        int changedBytes = 0;
        for (std::size_t i = 0; i < doc.builtRom().bytes().size(); ++i) changedBytes += doc.builtRom().bytes()[i] != doc.baseRom().bytes()[i];
        std::printf("%d bytes changed for another order and the staff message's colours\n", changedBytes);
    }

    // --- how long a screen stays: kCutsceneTimeFrames per step, from faded in to the fade out ------------
    {
        Document d;
        CHECK(d.open(argv[1], &err));
        CHECK((d.bank().texts.cutsceneTime == std::array<u8, kCutsceneTexts>{50, 60, 60, 55, 200, 50, 80, 80, 80}));
        d.bank().texts.cutsceneTime = {1, 30, 60, 55, 255, 50, 80, 80, 80};
        CHECK(d.rebuild(&err, &notice) && readTexts(d.builtRom()) == d.bank().texts);
        emu::Nes nes;
        CHECK(nes.load(d.builtRom().bytes(), &err));
        constexpr RomAddr kStory{0, 0x8500}, kShown{0, 0x8769}, kFadeOut{0, 0x87AB};
        auto runTo = [&](u16 pc, bool pressStart) {
            nes.setBreakpoint(0, pc);
            int f = 0;
            for (; f < 6000 && !nes.breakpointHit(); ++f) {
                nes.setButtons(pressStart && f > 100 && f % 60 < 4 ? emu::kStart : 0);
                nes.runFrame();
            }
            nes.setButtons(0);
            return f;
        };
        runTo(kStory, true);
        for (int e = 0; e < 5; ++e) {
            runTo(kShown, false);
            const int frames = runTo(kFadeOut, false), want = d.bank().texts.cutsceneTime[static_cast<std::size_t>(e)] * kCutsceneTimeFrames;
            std::printf("screen %d: %d steps, %d frames\n", e + 1, d.bank().texts.cutsceneTime[static_cast<std::size_t>(e)], frames);
            CHECK(std::abs(frames - want) <= 2);
        }
    }

    // --- three screens before the opening's room scene and two after; then screens removed and added ---
    {
        Document d;
        CHECK(d.open(argv[1], &err));
        GameTexts& u = d.bank().texts;
        auto plays = [&](const char* what) {
            CHECK(d.rebuild(&err, &notice));
            auto other = std::async(std::launch::async, [&] { return played(d.builtRom(), true); });
            const std::vector<int> opening = played(d.builtRom(), false), ending = other.get();
            const bool ok = opening == shownIn(u, false) && ending == shownIn(u, true);
            std::printf("%s: opening", what);
            for (int e : opening) std::printf(" %d", e);
            std::printf(", ending");
            for (int e : ending) std::printf(" %d", e);
            std::printf("%s\n", ok ? "" : "  WRONG");
            CHECK(ok);
            CHECK(readTexts(d.builtRom()) == u);
        };
        CHECK(moveInOpening(u, 2, false) == 2 && (u.openingCutscenes == std::array<int, 2>{3, 2}));
        CHECK(u.cutscene == t0.cutscene);
        plays("3 + 2");
        CHECK(moveInOpening(u, 2, true) == 2 && u == t0);
        CHECK(moveInOpening(u, 0, false) == -1 && moveInOpening(u, 4, true) == -1 && u == t0);
        // "Princess Eleanor!" (also in the ending) out of the opening: the ending still shows it.
        CHECK(removeFromOpening(u, 1) == 4 && (u.openingCutscenes == std::array<int, 2>{1, 3}));
        CHECK(u.endingCutscenes[1] == 4 && u.cutscene[4] == t0.cutscene[1] && u.cutscene[1] == t0.cutscene[2]);
        u.endingCutscenes[0] = u.endingCutscenes[3] = -1;
        plays("screens removed");
        CHECK(addToOpening(u, 4) == 4 && (u.openingCutscenes == std::array<int, 2>{1, 4}));
        CHECK(addToOpening(u, 7) == 5 && addToOpening(u, 2) == -1 && u.cutscene[5] == t0.cutscene[7]);
        plays("a sixth screen");
        // Neither part, one part, nothing in the ending, everything in the opening.
        u.openingCutscenes = {0, 2};
        plays("no first part");
        u.openingCutscenes = {2, 0};
        u.endingCutscenes = {-1, -1, -1, 0, -1};
        plays("no second part");
        const std::string empty = outDir + "/screens_test_empty.nes", emptyJson = outDir + "/screens_test_empty.json";
        u.openingCutscenes = {0, 0};
        u.endingCutscenes.fill(-1);
        CHECK(u.titlePicturePalOk);
        u.titlePicturePal[1] = 0x16;
        plays("no screens");
        CHECK(renderer.renderScreen(GameScreen::Title, 0, d.builtPrg()).ppu.palette[1] == 0x16);
        for (bool end : {false, true}) {
            auto other = std::async(std::launch::async, [&] { return scenes(doc.baseRom(), end); });
            const Scenes now = scenes(d.builtRom(), end), was = other.get();
            CHECK(was.images.size() == (end ? 3u : 2u) && now.images == was.images);
            CHECK(now.busy <= was.busy);
            std::printf("%s: %zu room scenes, PPU accesses while drawing: %llu, original %llu\n", end ? "ending" : "opening", now.images.size(), now.busy, was.busy);
        }
        CHECK(d.saveRom(empty, &err) && d.exportJson(emptyJson, &err));
        Document e;
        CHECK(e.open(empty, &err) && e.bank().texts == u);
        GameTexts& back = e.bank().texts;
        while (back.openingTotal() < 9) CHECK(addToOpening(back, back.openingTotal()) >= 0);
        CHECK(addToOpening(back, 8) == -1);
        back.endingCutscenes = {5, 1, 6, 7, 8};
        CHECK(e.rebuild(&err, &notice));
        CHECK(played(e.builtRom(), false) == shownIn(back, false) && played(e.builtRom(), true) == shownIn(back, true));
        Document f;
        CHECK(f.open(argv[1], &err) && f.importJson(emptyJson, &err) && f.rebuild(&err, &notice));
        CHECK(f.bank().texts == u && readTexts(f.builtRom()) == u);
    }

    // --- saved and exported: read back the same --------------------------------------------------------
    const std::string saved = outDir + "/screens_test.nes", json = outDir + "/screens_test.json";
    CHECK(doc.saveRom(saved, &err));
    Document again;
    CHECK(again.open(saved, &err) && again.bank().texts == doc.bank().texts);
    CHECK(doc.exportJson(json, &err));
    Document imported;
    CHECK(imported.open(argv[1], &err) && imported.importJson(json, &err) && imported.rebuild(&err, &notice));
    CHECK(imported.bank().texts == doc.bank().texts && imported.builtRom().bytes() == doc.builtRom().bytes());
    {
        // An export from before the editor could change these: the original order and portraits.
        Document original;
        CHECK(original.open(argv[1], &err) && original.exportJson(json, &err));
        nlohmann::json j;
        std::ifstream(json) >> j;
        for (const char* key : {"cutscenePortrait", "cutsceneTime", "openingCutscenes", "endingCutscenes", "staffPal", "titlePicturePal"}) CHECK(j["texts"].erase(key) == 1);
        std::ofstream(json) << j;
        CHECK(again.importJson(json, &err));
        GameTexts want = original.bank().texts;
        want.staffPal = doc.bank().texts.staffPal;  // not in the file: the open ROM's
        CHECK(again.bank().texts == want);
    }

    if (failures == 0) std::printf("OK: the still screens are drawn and the cut-scenes play in the edited order\n");
    return failures ? 1 : 0;
}
