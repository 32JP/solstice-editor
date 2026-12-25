// Moved code in the disassembly (PLAN.md phase 2): the editor finds its tables by label.
//   layout_test <rom> <disassembly folder> <work folder>
// A copy of the disassembly gets a byte inserted early in banks 0, 1 and 2 (after an RTS, never run)
// and loses one unused byte near each bank's end, so nearly everything in those banks moves by one.
// Opened with the labels of that build, the editor must read the same rooms and tables as from the
// original ROM, render the same pictures, play a demo the same way, apply its game fixes there, and
// write an edit back into the moved disassembly. Exits with 77 (skipped) without the disassembly or
// the assembler.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "app/document.hpp"
#include "core/asm_export.hpp"
#include "core/asm_project.hpp"
#include "core/layout.hpp"
#include "core/patches.hpp"
#include "render/demo_runner.hpp"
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

std::string readFile(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

void writeFile(const fs::path& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; }

// Inserts a never-run byte after the first RTS of `file` and removes `remove` from the line holding
// `where` (its first occurrence after it).
bool shiftBank(const fs::path& file, const std::string& where, const std::string& remove) {
    std::string t = readFile(file);
    const std::size_t rts = t.find(" RTS");
    const std::size_t eol = rts == std::string::npos ? rts : t.find('\n', rts);
    const std::size_t at = t.find(where);
    const std::size_t cut = at == std::string::npos ? at : t.find(remove, at);
    if (eol == std::string::npos || cut == std::string::npos || cut > t.find('\n', at) || at < eol) return false;
    t.erase(cut, remove.size());
    t.insert(eol + 1, "    .byte $EA                   ; layout_test: moves the code after it\n");
    writeFile(file, t);
    return true;
}

bool sameBank(const RoomBank& a, const RoomBank& b) {
    bool same = true;
    for (int id = 0; id < RoomBankLayout::kRoomCount; ++id)
        if (!(a.room(id) == b.room(id))) {
            std::fprintf(stderr, "room $%02X differs\n", id);
            same = false;
        }
    auto part = [&](bool eq, const char* what) {
        if (!eq) std::fprintf(stderr, "%s differ\n", what);
        same = same && eq;
    };
    part(a.credits == b.credits, "credits");
    part(a.routes == b.routes, "climber routes");
    part(a.triggers == b.triggers, "exit/object rules");
    part(a.demos == b.demos, "demos");
    part(a.teleporters == b.teleporters, "teleporters");
    part(a.texts == b.texts, "texts");
    part(a.extras == b.extras, "extras");
    part(a.objectEdits == b.objectEdits, "object edits");
    return same;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: layout_test <rom> <disassembly folder> <work folder>\n");
        return 2;
    }
    const fs::path disasm = argv[2];
    const fs::path work = fs::path(argv[3]) / "layout_moved";
    if (!isAsmProject(disasm.string())) {
        std::printf("SKIP: no disassembly in %s\n", disasm.string().c_str());
        return 77;
    }
    std::string err, notice;

    // The original game, at the original addresses.
    clearLayout();
    Document a;
    if (!a.open(argv[1], &err) || !a.rebuild(&err, &notice)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    CHECK(a.bank().triggers.loaded && a.bank().demos.loaded && a.bank().teleporters.loaded && a.bank().texts.loaded &&
          a.bank().extras.valuesOk && a.bank().extras.palettesOk && a.bank().extras.presentsOk && a.bank().extras.cheatOk);
    CHECK(a.bank().objectEdits.rangesOk && a.bank().objectEdits.itemsOk && a.bank().objectEdits.climbersOk && a.bank().objectEdits.mixOk);

    // The moved copy.
    std::error_code ec;
    fs::remove_all(work, ec);
    fs::create_directories(work);
    for (const auto& e : fs::directory_iterator(disasm)) {
        const std::string ext = e.path().extension().string();
        if (e.is_regular_file() && (ext == ".asm" || ext == ".inc" || ext == ".cfg" || ext == ".lua" || ext == ".bin"))
            fs::copy_file(e.path(), work / e.path().filename());
    }
    fs::copy(disasm / "incbin", work / "incbin", fs::copy_options::recursive);
    CHECK(shiftBank(work / "bank_00.asm", "01:FCB9:", "$FF, "));  // unused $FF bytes
    CHECK(shiftBank(work / "bank_01.asm", "03:F8EB:", "$FF, "));  // unused $FF bytes
    CHECK(shiftBank(work / "bank_02.asm", "05:FDFF:", ".byte $FF"));  // an unused $FF byte
    {
        // The removed byte of bank 2 leaves ".byte" without operands: drop that line's text instead.
        std::string t = readFile(work / "bank_02.asm");
        const std::size_t at = t.find("05:FDFF:");
        const std::size_t bol = t.rfind('\n', at) + 1, eol = t.find('\n', at);
        t.erase(bol, eol - bol + 1);
        writeFile(work / "bank_02.asm", t);
    }

    const AsmTools tools = findAsmTools(disasm.string());
    AsmProjectBuild build;
    if (!assembleProject(work.string(), build, &err, &tools)) {
        std::printf("SKIP: cannot assemble the moved copy (%s)\n", err.c_str());
        return 77;
    }
    CHECK(build.rom.bytes() != a.baseRom().bytes());
    CHECK(build.moved.size() > 1000);
    setLayout(build.labels);
    CHECK(layoutMoved());
    CHECK(addrOf(0, 0x9D42) == 0x9D43 && addrOf(1, 0x87B2) == 0x87B3 && addrOf(2, 0xA635) == 0xA636);

    Document b;
    if (!b.open(build.rom, work.string(), &err) || !b.rebuild(&err, &notice)) {
        std::fprintf(stderr, "moved copy: %s\n", err.c_str());
        return 1;
    }
    CHECK(sameBank(a.bank(), b.bank()));
    for (const auto& u : uncertainAddresses()) std::fprintf(stderr, "uncertain: %s\n", u.c_str());
    CHECK(uncertainAddresses().empty());

    // The same pictures (the renderer's breakpoints are in the moved code).
    const int rooms[] = {0x00, 0x01, 0x05, 0x19, 0x8A, 0xB2, 0xE2};
    std::vector<std::vector<std::uint32_t>> original;
    clearLayout();
    {
        RoomRenderer r;
        CHECK(r.init(a.builtRom().bytes(), &err));
        for (int id : rooms) original.push_back(r.render(id, a.builtPrg()).image);
    }
    setLayout(build.labels);
    {
        RoomRenderer r;
        CHECK(r.init(b.builtRom().bytes(), &err));
        for (std::size_t i = 0; i < std::size(rooms); ++i) {
            const auto img = r.render(rooms[i], b.builtPrg()).image;
            if (img != original[i]) std::fprintf(stderr, "room $%02X renders differently\n", rooms[i]);
            CHECK(!img.empty() && img == original[i]);
        }
    }

    // A title-screen demo plays the same.
    DemoRunner::Run runA, runB;
    clearLayout();
    {
        DemoRunner d;
        CHECK(d.init(a.builtRom().bytes(), &err));
        runA = d.play(a.builtPrg(), 1, 3000);
    }
    setLayout(build.labels);
    {
        DemoRunner d;
        CHECK(d.init(b.builtRom().bytes(), &err));
        runB = d.play(b.builtPrg(), 1, 3000);
    }
    CHECK(runA.ok && runB.ok && !runA.events.empty());
    CHECK(runA.events == runB.events);

    // The game fixes find their code.
    CHECK(b.baseKeyExitPatch() != PatchState::Conflict && b.canToggleSpecialTimingPatch() && b.canToggleKeepItemsPatch());
    b.enableKeyExitPatch();
    b.setSpecialTimingPatch(true);
    b.setKeepItemsPatch(true);
    CHECK(b.rebuild(&err, &notice));
    CHECK(patchState(b.builtRom(), keyExitTilePatch()) == PatchState::Applied);
    CHECK(patchState(b.builtRom(), specialTimingPatch()) == PatchState::Applied);
    CHECK(patchState(b.builtRom(), keepItemsPatch()) == PatchState::Applied);
    CHECK(uncertainAddresses().empty());

    // An edit saved into the moved disassembly (with the fixes) and read back from it.
    b.beginChange();
    b.bank().credits[2].x = static_cast<u8>(b.bank().credits[2].x ^ 0x10);
    b.bank().triggers.staff5Room = 0x42;
    b.bank().teleporters.entries[0].z = static_cast<u8>(b.bank().teleporters.entries[0].z + 1);
    b.bank().objectEdits.ranges[0] = {24, 60};
    b.bank().objectEdits.items[1] = ItemKind::Blue;                                       // $C1, a hat
    b.bank().objectEdits.items[static_cast<std::size_t>(itemIndex(0xDB))] = ItemKind::Hat;  // a yellow potion
    b.bank().objectEdits.climbers[0] = ClimberLook::Ghost;
    CHECK(b.rebuild(&err, &notice));
    AsmExportResult res;
    const bool exported = exportToDisassembly(b.builtRom(), work.string(), &res, &err, false, &tools);
    if (!exported) std::fprintf(stderr, "export: %s\n", err.c_str());
    CHECK(exported);
    AsmProjectBuild again;
    CHECK(assembleProject(work.string(), again, &err, &tools));
    CHECK(again.rom.bytes() == b.builtRom().bytes());
    setLayout(again.labels);
    Document c;
    CHECK(c.open(again.rom, work.string(), &err));
    CHECK(c.bank().credits == b.bank().credits && c.bank().triggers == b.bank().triggers &&
          c.bank().teleporters == b.bank().teleporters && c.bank().objectEdits == b.bank().objectEdits);
    CHECK(c.keyExitPatchEnabled() && c.specialTimingPatchEnabled() && c.keepItemsPatchEnabled());

    clearLayout();
    fs::remove_all(work, ec);
    if (failures) {
        std::fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    std::printf("layout_test: OK (%zu labels moved)\n", build.moved.size());
    return 0;
}
