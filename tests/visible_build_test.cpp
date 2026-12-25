// Game fix "Show rooms while they are built" (visibleBuildPatch(), Tools > Extras > Extra): turned on and off and saved
// through Document, together with every other fix; and in the emulator: every room comes out the same as without it, with
// the picture on all the time and no PPU data access while it is. Then in the disassembly: exported on, off and on again,
// and in a copy of it where the code moved.
//   visible_build_test game <rom> <expanded rom> <work folder>
//   visible_build_test disasm <expanded rom> <disassembly folder> <work folder>
// The second exits with 77 (skipped) without the disassembly or the assembler.
#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "app/document.hpp"
#include "core/asm_build.hpp"
#include "core/asm_export.hpp"
#include "core/asm_project.hpp"
#include "core/expand.hpp"
#include "core/layout.hpp"
#include "core/patches.hpp"
#include "emu/nes.hpp"
#include "render/room_renderer.hpp"

using namespace sol;
namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

namespace {

constexpr RomAddr kLoadRoom{0, 0x87F4}, kMainLoop{0, 0x884A};

// The game started, in its first room's main loop.
bool startGame(const Rom& rom, emu::Nes& nes) {
    std::string err;
    if (!nes.load(rom.bytes(), &err)) return false;
    for (int games = 0; games < 40; ++games) {
        nes.setBreakpoint(0, kMainLoop);
        nes.resume();
        for (int f = 0; f < 6000 && !nes.breakpointHit(); ++f) {
            nes.setButtons(f % 40 < 4 ? emu::kStart : 0);
            nes.runFrame();
        }
        if (!nes.breakpointHit()) return false;
        nes.clearBreakpoint();
        nes.resume();
        if (nes.ram()[0x7A2] == 0) break;
        nes.setButtons(games % 4 == 0 ? emu::kStart : 0);
        for (int i = 0; i < 7; ++i) nes.runFrame();
    }
    if (nes.ram()[0x7A2] != 0) return false;
    nes.setButtons(0);
    for (int i = 0; i < 30; ++i) nes.runFrame();
    nes.setBreakpoint(0, kMainLoop);
    nes.resume();
    for (int f = 0; f < 10 && !nes.breakpointHit(); ++f) nes.runFrame();
    const bool ok = nes.breakpointHit();
    nes.clearBreakpoint();
    nes.resume();
    return ok;
}

struct Load {
    bool done = false;
    int frames = 0;
    int dark = 0;       // frames without a picture after it first came on
    int late = 0;       // the picture came on inside the visible frame: a shifted picture
    int lowStack = 0xFF;
    emu::u32 busy = 0;  // PPU data accesses while the picture was drawn
    std::vector<u8> chr, tables, map;  // CHR-RAM, the nametable, the room map and object RAM
};

Load loadRoom(emu::Nes nes, int room) {
    Load r;
    nes.poke(0x15, static_cast<u8>(room));
    nes.cpu().pc = kLoadRoom;
    const emu::u32 busy0 = nes.ppu().busyAccesses;
    emu::u64 frame = nes.ppu().frame;
    bool wasOn = false, started = false, seen = false;
    for (long steps = 0; steps < 20'000'000 && r.frames < 1500; ++steps) {
        if (nes.cpu().pc == kMainLoop && nes.prgBank() == 0) {
            r.done = true;
            break;
        }
        nes.step();
        r.lowStack = std::min<int>(r.lowStack, nes.cpu().s);
        const bool on = (nes.ppu().mask & 0x18) == 0x18;
        const int line = nes.ppu().scanline;
        if (on && !wasOn && r.frames > 0 && line < 200) ++r.late;
        wasOn = on;
        if (line == 100) seen = on;
        if (nes.ppu().frame != frame) {
            frame = nes.ppu().frame;
            ++r.frames;
            if (started && !seen) ++r.dark;
            started = started || seen;
            seen = false;
        }
    }
    r.busy = nes.ppu().busyAccesses - busy0;
    const auto& ppu = nes.ppu();
    r.chr.assign(ppu.chr.begin(), ppu.chr.end());
    for (std::size_t i = 0; i < 0x3C0; ++i) r.tables.push_back(ppu.vram[i]);  // the room's nametable, without the attributes
    r.map.assign(nes.ram().begin() + 0x300, nes.ram().begin() + 0x700);
    return r;
}

std::string readFile(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

// `rom` with every fix but this one, and with all of them.
void withFixes(const Rom& rom, Rom& plain, Rom& all) {
    std::string err;
    plain = rom;
    for (const CodePatch* p : currentCodePatches())
        if (p != &visibleBuildPatch()) CHECK(applyPatch(plain, *p, &err));
    all = plain;
    CHECK(applyPatch(all, visibleBuildPatch(), &err));  // no overlaps
    for (const CodePatch* p : currentCodePatches()) CHECK(patchState(all, *p) == PatchState::Applied);
}

int inDisassembly(const Rom& expanded, const fs::path& disasm, const fs::path& work) {
    std::string err, notice;
    Rom plain, all;
    withFixes(expanded, plain, all);
    const AsmTools tools = findAsmTools(disasm.string());
    std::error_code ec;
    auto freshCopy = [&] {
        fs::remove_all(work, ec);
        fs::create_directories(work);
        for (const auto& e : fs::directory_iterator(disasm)) {
            const std::string ext = e.path().extension().string();
            if (e.is_regular_file() && (ext == ".asm" || ext == ".inc" || ext == ".cfg" || ext == ".lua" || ext == ".bin"))
                fs::copy_file(e.path(), work / e.path().filename());
        }
        fs::copy(disasm / "incbin", work / "incbin", fs::copy_options::recursive);
    };
    auto writeFile = [&](const char* name, const std::string& text) { std::ofstream(work / name, std::ios::binary) << text; };
    freshCopy();
    AsmProjectBuild built;
    if (!assembleProject(work.string(), built, &err, &tools)) {
        std::printf("SKIP: cannot assemble the disassembly (%s)\n", err.c_str());
        return 77;
    }
    auto exported = [&](const Rom& rom) {
        err.clear();
        AsmExportResult res;
        const bool ok = exportToDisassembly(rom, work.string(), &res, &err, false, &tools);
        if (!ok) std::fprintf(stderr, "export: %s\n", err.c_str());
        return ok && assembleProject(work.string(), built, &err, &tools) && built.rom.bytes() == rom.bytes();
    };
    CHECK(exported(expanded));
    const std::string bank0 = readFile(work / "bank_00.asm"), bank5 = readFile(work / "bank_05.asm");
    CHECK(exported(all));
    const std::string fixed0 = readFile(work / "bank_00.asm"), fixed5 = readFile(work / "bank_05.asm");
    CHECK(readFile(work / "bank_val.inc").find("FIX_VISIBLE_ROOM_BUILD = 1") != std::string::npos);
    CHECK(fixed5 != bank5 && fixed0.find("vis_begin_fix:") != std::string::npos && fixed5.find("; unchanged") != std::string::npos);
    CHECK(built.moved.empty());
    CHECK(exported(plain));
    CHECK(readFile(work / "bank_val.inc").find("FIX_VISIBLE_ROOM_BUILD = 0") != std::string::npos);
    // On again, with the old demo table edited by hand (or before the expansion): the same text, and turning the fix off
    // keeps the edited line.
    std::string t = readFile(work / "bank_00.asm"), again0 = fixed0;
    const std::string line = ".byte con_room_id + $0A   ; 01, 2nd";
    CHECK(t.find(line) != std::string::npos && again0.find(line) != std::string::npos);
    if (failures) return 1;
    t.replace(t.find(line) + 22, 1, "B");
    again0.replace(again0.find(line) + 22, 1, "B");
    writeFile("bank_00.asm", t);
    CHECK(exported(all) && readFile(work / "bank_00.asm") == again0 && readFile(work / "bank_05.asm") == fixed5);
    err.clear();
    CHECK(exportToDisassembly(plain, work.string(), nullptr, &err, false, &tools));
    if (!err.empty()) std::fprintf(stderr, "export: %s\n", err.c_str());
    CHECK(assembleProject(work.string(), built, &err, &tools) && built.rom.read(0, 0xBAB2) == 0x0B);

    // Bank 0's code moved by one byte (as in layout_test).
    freshCopy();
    writeFile("bank_val.inc", setAsmExpandedSwitch(readFile(work / "bank_val.inc"), true));
    t = readFile(work / "bank_00.asm");
    const std::size_t eol = t.find('\n', t.find(" RTS")), at = t.find("01:FCB9:"), cut = t.find("$FF, ", at);
    CHECK(at != std::string::npos && cut < t.find('\n', at) && eol < at);
    if (failures) return 1;
    t.erase(cut, 5);
    t.insert(eol + 1, "    .byte $EA                   ; visible_build_test: moves the code after it\n");
    writeFile("bank_00.asm", t);
    CHECK(assembleProject(work.string(), built, &err, &tools));
    setLayout(built.labels);
    CHECK(layoutMoved() && addrOf(0, 0xA754) == 0xA755);
    Document d;
    CHECK(d.open(built.rom, work.string(), &err) && d.canToggleVisibleBuildPatch());
    d.enableKeyExitPatch();
    d.setSpecialTimingPatch(true);
    d.setVisibleBuildPatch(true);
    CHECK(d.rebuild(&err, &notice) && patchState(d.builtRom(), visibleBuildPatch()) == PatchState::Applied);
    for (const auto& u : uncertainAddresses()) std::fprintf(stderr, "uncertain: %s\n", u.c_str());
    CHECK(uncertainAddresses().empty());
    emu::Nes nes, unmoved;
    CHECK(startGame(d.builtRom(), nes));
    const std::array<int, 7> rooms = {0x00, 0x05, 0x45, 0x49, 0xB2, 0xDD, 0xF3};
    std::vector<Load> loads;
    for (int id : rooms) loads.push_back(loadRoom(nes, id));
    CHECK(exported(d.builtRom()));
    setLayout(built.labels);
    Document again;
    CHECK(again.open(built.rom, work.string(), &err) && again.visibleBuildPatchEnabled() && again.canToggleVisibleBuildPatch());
    clearLayout();
    fs::remove_all(work, ec);
    CHECK(startGame(plain, unmoved));  // the same rooms where the code is not moved
    for (std::size_t i = 0; i < rooms.size(); ++i) {
        const Load &l = loads[i], p = loadRoom(unmoved, rooms[i]);
        CHECK(l.done && l.chr == p.chr && l.tables == p.tables && l.map == p.map && l.dark == 0 && l.late == 0);
    }
    if (failures == 0) std::printf("visible build test (disassembly) passed\n");
    return failures == 0 ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 5) return 2;
    std::string err, notice;
    if (std::string(argv[1]) == "disasm") {
        Rom rom;
        if (!isAsmProject(argv[3])) {
            std::printf("SKIP: no disassembly in %s\n", argv[3]);
            return 77;
        }
        if (!rom.load(argv[2], &err)) return 1;
        return inDisassembly(rom, argv[3], fs::path(argv[4]) / "visible_build_disasm");
    }

    // --- the 128 KB ROM has no room for it --------------------------------------------------------
    {
        Document d;
        CHECK(d.open(argv[2], &err) && !d.canToggleVisibleBuildPatch());
        d.setVisibleBuildPatch(true);
        CHECK(!d.visibleBuildPatchEnabled() && d.rebuild(&err, &notice) && !d.builtRom().expanded());
        Rom small = d.baseRom();
        CHECK(patchState(small, visibleBuildPatch()) == PatchState::NotApplied && !applyPatch(small, visibleBuildPatch(), &err));
        CHECK(small.bytes() == d.baseRom().bytes());
        CHECK(d.expandRom(&err) && d.canToggleVisibleBuildPatch() && !d.visibleBuildPatchEnabled());
        d.setVisibleBuildPatch(true);
        CHECK(d.rebuild(&err, &notice) && patchState(d.builtRom(), visibleBuildPatch()) == PatchState::Applied);
        CHECK(tablesInBank4(d.builtRom()));
    }

    // --- on, off, saved, with every other fix -----------------------------------------------------
    Document doc;
    CHECK(doc.open(argv[3], &err) && doc.canToggleVisibleBuildPatch() && !doc.visibleBuildPatchEnabled());
    CHECK(doc.rebuild(&err, &notice));
    const std::vector<u8> before = doc.builtRom().bytes();
    const std::string saved = std::string(argv[4]) + "/visible_build.nes";
    doc.setVisibleBuildPatch(true);
    CHECK(doc.dirty() && doc.saveRom(saved, &err));
    {
        Document d;
        CHECK(d.open(saved, &err) && d.visibleBuildPatchEnabled() && d.canToggleVisibleBuildPatch() && !d.movedTablesOnOpen());
        CHECK(d.rebuild(&err, &notice) && d.builtRom().bytes() == doc.builtRom().bytes());
        d.setVisibleBuildPatch(false);
        CHECK(d.rebuild(&err, &notice) && d.builtRom().bytes() == before);
        std::vector<u8> prg = doc.builtPrg();
        CHECK(removeVisibleBuild(prg) && std::equal(prg.begin(), prg.end(), before.begin() + Rom::kHeaderSize));
        CHECK(!removeVisibleBuild(prg));
    }
    {  // the old table copies can hold edited tables (from before the ROM was expanded)
        Rom edited = doc.baseRom();
        edited.write(0, 0x9D42, 0x12);
        edited.write(0, 0xBAF0, 0x34);
        Document d;
        CHECK(d.open(edited, "edited", &err) && d.canToggleVisibleBuildPatch());
        CHECK(d.rebuild(&err, &notice));
        const std::vector<u8> off = d.builtRom().bytes();
        CHECK(off[Rom::kHeaderSize + 0x1D42] == 0x12);
        d.setVisibleBuildPatch(true);
        CHECK(d.rebuild(&err, &notice) && d.builtRom().bytes() == doc.builtRom().bytes());
        d.setVisibleBuildPatch(false);
        CHECK(d.rebuild(&err, &notice) && d.builtRom().bytes() == off);
    }
    {  // other code in bank 5, or at one of the changed places: left alone
        for (const auto& [bank, addr] : {std::pair<int, u16>{5, 0x8200}, {0, 0xA7E2}}) {
            Rom other = doc.baseRom();
            other.write(bank, addr, 0x4C);
            Document d;
            CHECK(d.open(other, "other", &err) && !d.canToggleVisibleBuildPatch());
            d.setVisibleBuildPatch(true);
            CHECK(!d.visibleBuildPatchEnabled() && d.rebuild(&err, &notice) && d.builtRom().read(bank, addr) == 0x4C);
        }
    }
    Rom plain, all;
    withFixes(doc.baseRom(), plain, all);

    // --- every room, in the emulator --------------------------------------------------------------
    emu::Nes a, b;
    CHECK(startGame(plain, a) && startGame(all, b));
    if (failures) return 1;
    std::array<std::array<Load, 2>, RoomBankLayout::kRoomCount> loads;
    std::vector<std::thread> workers;
    const int n = std::clamp(static_cast<int>(std::thread::hardware_concurrency()) / 2, 1, 8);
    for (int w = 0; w < n; ++w)
        workers.emplace_back([&, w] {
            for (int id = w; id < RoomBankLayout::kRoomCount; id += n) {
                loads[static_cast<std::size_t>(id)][0] = loadRoom(a, id);
                loads[static_cast<std::size_t>(id)][1] = loadRoom(b, id);
            }
        });
    for (auto& t : workers) t.join();
    long framesPlain = 0, framesFixed = 0;
    int slowest = 0, stackPlain = 0xFF, stackFixed = 0xFF;
    for (int id = 0; id < RoomBankLayout::kRoomCount; ++id) {
        const auto& [p, f] = loads[static_cast<std::size_t>(id)];
        const bool ok = p.done && f.done && p.chr == f.chr && p.tables == f.tables && p.map == f.map && f.dark == 0 && f.late == 0 && f.busy <= p.busy;
        if (!ok)
            std::fprintf(stderr, "room %02X: done %d/%d, CHR %s, nametable %s, map %s, dark frames %d, shifted %d, busy accesses %u/%u\n", id, p.done, f.done,
                         p.chr == f.chr ? "same" : "differs", p.tables == f.tables ? "same" : "differs", p.map == f.map ? "same" : "differs", f.dark, f.late, p.busy, f.busy);
        CHECK(ok);
        framesPlain += p.frames;
        framesFixed += f.frames;
        slowest = std::max(slowest, f.frames);
        stackPlain = std::min(stackPlain, p.lowStack);
        stackFixed = std::min(stackFixed, f.lowStack);
    }
    std::printf("frames per room: %.1f without, %.1f with it, at most %d; lowest stack pointer $%02X / $%02X\n",
                framesPlain / static_cast<double>(RoomBankLayout::kRoomCount), framesFixed / static_cast<double>(RoomBankLayout::kRoomCount), slowest,
                static_cast<unsigned>(stackPlain), static_cast<unsigned>(stackFixed));
    CHECK(stackFixed > 0x40);  // $0100-$011F is the palette buffer
    if (failures == 0) std::printf("visible build test passed\n");
    return failures == 0 ? 0 : 1;
}
