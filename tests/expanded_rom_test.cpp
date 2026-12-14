// The expanded 256 KB ROM (_misc/documentation/expanded rom.txt):
//   - expandRom() gives the bytes the disassembly builds with EXPANDED_ROM = 1, and only once;
//   - the game runs frame-identically on it (the emulator powers up in the last bank, bank 7);
//   - a Document opens, rebuilds, saves and expands it, and keeps it 256 KB when its 128 KB disassembly is
//     assembled again;
//   - exporting a 256 KB ROM turns the disassembly's switch on, and a 128 KB ROM is refused by a 256 KB disassembly.
//   expanded_rom_test <rom> <disassembly folder> <work folder>
// The disassembly parts are skipped (with a note) when there is no disassembly or no assembler.
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "app/document.hpp"
#include "core/asm_build.hpp"
#include "core/asm_export.hpp"
#include "core/asm_project.hpp"
#include "core/expand.hpp"
#include "emu/nes.hpp"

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

std::size_t at(int bank, u16 addr) { return Rom::kHeaderSize + static_cast<std::size_t>(bank) * Rom::kBankSize + (addr - 0x8000u); }

// Runs both ROMs side by side; returns the first frame where RAM or the picture differ, or -1.
int firstDifference(const Rom& a, const Rom& b, int frames) {
    emu::Nes x, y;
    if (!x.load(a.bytes()) || !y.load(b.bytes())) return 0;
    for (int f = 0; f < frames; ++f) {
        const u8 buttons = f >= frames - 900 && f % 300 < 3 ? 0x08 : 0;  // Start near the end: leave the demos
        x.setButtons(buttons);
        y.setButtons(buttons);
        x.runFrame();
        y.runFrame();
        if (x.ram() != y.ram() || x.ppu().frameBuffer != y.ppu().frameBuffer) return f;
    }
    return -1;
}

void copyDisassembly(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    fs::remove_all(to, ec);
    fs::create_directories(to);
    for (const auto& e : fs::directory_iterator(from)) {
        const std::string ext = e.path().extension().string();
        if (e.is_regular_file() && (ext == ".asm" || ext == ".inc" || ext == ".cfg" || ext == ".lua" || ext == ".bin"))
            fs::copy_file(e.path(), to / e.path().filename());
    }
    if (fs::exists(from / "incbin")) fs::copy(from / "incbin", to / "incbin", fs::copy_options::recursive);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: expanded_rom_test <rom> <disassembly folder> <work folder>\n");
        return 2;
    }
    Rom original;
    std::string err;
    if (!original.load(argv[1], &err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    const fs::path disasm = argv[2];
    const fs::path work = fs::path(argv[3]) / "expanded_rom";
    std::error_code ec;
    fs::remove_all(work, ec);
    fs::create_directories(work);

    // 1. The expansion itself.
    CHECK(!original.expanded() && original.bankCount() == 4);
    Rom big = original;
    CHECK(expandRom(big, &err));
    CHECK(big.expanded() && big.bankCount() == 8);
    CHECK(big.bytes().size() == Rom::kHeaderSize + 8 * Rom::kBankSize);
    CHECK(big.bytes()[4] == 0x10);
    CHECK(std::equal(big.bytes().begin() + 5, big.bytes().begin() + Rom::kHeaderSize, original.bytes().begin() + 5));
    CHECK(std::equal(original.bytes().begin() + Rom::kHeaderSize, original.bytes().end(), big.bytes().begin() + Rom::kHeaderSize));
    for (int b = 4; b < 8; ++b) {
        bool free = true, block = true;
        for (unsigned a = 0x8000; a < kExpandedFreeEnd; ++a) free &= big.bytes()[at(b, static_cast<u16>(a))] == 0xFF;
        for (unsigned a = kExpandedFreeEnd; a <= 0xFFFF; ++a)
            if (a != 0xFFF9) block &= big.bytes()[at(b, static_cast<u16>(a))] == original.bytes()[at(3, static_cast<u16>(a))];
        CHECK(free);
        CHECK(block);
        CHECK(big.read(b, 0xFFF9) == b);
        CHECK(big.read16(b, 0xFFFC) == 0xFE00);  // reset vector
    }
    Rom twice = big;
    CHECK(!expandRom(twice, &err) && twice.bytes() == big.bytes());
    // Bank numbers wrap like the mapper's bits: 8 banks now, 4 before.
    CHECK(big.offset(5, 0x8000) == at(5, 0x8000) && original.offset(5, 0x8000) == at(1, 0x8000));

    // 2. Loading checks the header's size against the file.
    const fs::path bigPath = work / "expanded.nes";
    CHECK(big.save(bigPath.string(), &err));
    Rom loaded;
    CHECK(loaded.load(bigPath.string(), &err) && loaded.bytes() == big.bytes());
    {
        Rom wrong = big;
        wrong.bytes()[4] = 0x08;
        CHECK(wrong.save((work / "wrong.nes").string(), &err));
        Rom r;
        CHECK(!r.load((work / "wrong.nes").string(), &err));
    }

    // 3. The game runs the same.
    const int diff = firstDifference(original, big, 6000);
    if (diff >= 0) std::fprintf(stderr, "first difference at frame %d\n", diff);
    CHECK(diff < 0);

    // 4. Documents.
    {
        Document small, opened;
        CHECK(small.open(argv[1], &err));
        CHECK(opened.open(bigPath.string(), &err));
        CHECK(opened.expanded() && !small.expanded());
        CHECK(opened.bank().rooms == small.bank().rooms);
        CHECK(opened.rebuild(&err, nullptr) && opened.builtRom().bytes() == big.bytes());

        CHECK(small.expandRom(&err));
        CHECK(small.expanded() && small.dirty() && !small.canUndo());
        CHECK(small.builtRom().bytes() == big.bytes());
        CHECK(!small.expandRom(&err));
        // A room edit and the expansion, saved and opened again.
        small.beginChange();
        small.bank().room(1).palette[0] ^= 1;
        CHECK(small.rebuild(&err, nullptr));
        const fs::path saved = work / "saved.nes";
        CHECK(small.saveRom(saved.string(), &err));
        Document again;
        CHECK(again.open(saved.string(), &err));
        CHECK(again.expanded() && again.bank().room(1) == small.bank().room(1));
        // The disassembly (still 128 KB) assembled again: the unsaved expansion stays.
        small.beginChange();
        small.bank().room(2).palette[0] ^= 1;
        CHECK(small.rebase(original, &err));
        CHECK(small.expanded() && small.bank().room(2) != small.original().room(2));
        CHECK(small.rebuild(&err, nullptr) && small.builtRom().bytes().size() == big.bytes().size());
    }

    // 5. The disassembly.
    if (!isAsmProject(disasm.string())) {
        std::printf("note: no disassembly in %s; its checks are skipped\n", disasm.string().c_str());
    } else {
        const AsmTools tools = findAsmTools(disasm.string());
        AsmProjectBuild plain;
        if (!assembleProject(disasm.string(), plain, &err, &tools)) {
            std::printf("note: cannot assemble the disassembly (%s); its checks are skipped\n", err.c_str());
        } else if (asmExpandedSwitch(readFile(disasm / "bank_val.inc")) < 0) {
            std::printf("note: the disassembly has no EXPANDED_ROM switch; its checks are skipped\n");
        } else {
            CHECK(asmExpandedSwitch("x\nEXPANDED_ROM   =  1 ; c\n") == 1);
            CHECK(asmExpandedSwitch("; EXPANDED_ROM = 1\nEXPANDED_ROM = 0\n") == 0);
            CHECK(asmExpandedSwitch("FOO = 1\n") == -1);
            CHECK(setAsmExpandedSwitch("a\r\nEXPANDED_ROM = 0\r\n", true) == "a\r\nEXPANDED_ROM = 1\r\n");

            // The original disassembly is the 128 KB game; exporting the expanded ROM into a copy turns its switch on,
            // and that copy builds exactly expandRom()'s bytes.
            const fs::path copy = work / "disasm";
            copyDisassembly(disasm, copy);
            AsmExportResult res;
            err.clear();
            CHECK(exportToDisassembly(big, copy.string(), &res, &err, false, &tools));
            if (!err.empty()) std::fprintf(stderr, "export: %s\n", err.c_str());
            CHECK(asmExpandedSwitch(readFile(copy / "bank_val.inc")) == 1);
            // bank_val.inc, plus bank_FF.asm: a first export turns the room data into the editor's generated text.
            CHECK(std::find(res.changedFiles.begin(), res.changedFiles.end(), "bank_val.inc") != res.changedFiles.end());
            AsmProjectBuild built;
            CHECK(assembleProject(copy.string(), built, &err, &tools));
            CHECK(built.rom.bytes() == big.bytes());
            CHECK(built.moved.empty());
            bool bank4 = false, bank7 = false;
            for (const auto& l : built.labels) {
                bank4 |= l.bank == 4 && l.name == "vec_inc_0x007E10_RESET" && l.value == 0xFE00;
                bank7 |= l.bank == 7 && l.name == "sub_inc_0x007E36_prg_bankswitch" && l.value == 0xFE26;
            }
            CHECK(bank4 && bank7);
            // Exporting again changes nothing; a 128 KB ROM is refused (the expansion is one-way).
            CHECK(exportToDisassembly(big, copy.string(), &res, &err, false, &tools) && res.changedFiles.empty());
            err.clear();
            CHECK(!exportToDisassembly(original, copy.string(), &res, &err, false, &tools));
            CHECK(err.find("the ROM is 128 KB") != std::string::npos);
            CHECK(asmExpandedSwitch(readFile(copy / "bank_val.inc")) == 1);
        }
    }

    fs::remove_all(work, ec);
    if (failures) {
        std::fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    std::printf("expanded_rom_test: OK\n");
    return 0;
}
