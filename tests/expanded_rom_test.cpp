// The expanded 256 KB ROM (_misc/documentation/expanded rom.txt):
//   - expandRom() gives the bytes the disassembly builds with EXPANDED_ROM = 1 (tables and their code in bank 4),
//     and only once; a 256 KB ROM from before the tables moved is upgraded when opened;
//   - the tables read the same from bank 4, with more room;
//   - the game plays the same on it, tick for tick (the emulator powers up in the last bank, bank 7), and uses
//     tables longer than the original game's: a 63rd exit and object rule, a 31st teleporter pair, demo input far
//     into the bigger pool;
//   - a Document opens, rebuilds, saves and expands it, and keeps it 256 KB when its 128 KB disassembly is
//     assembled again;
//   - exporting a 256 KB ROM turns the disassembly's switch on, and a 128 KB ROM is refused by a 256 KB disassembly.
//   expanded_rom_test <rom> <disassembly folder> <work folder>
// The disassembly parts are skipped (with a note) when there is no disassembly or no assembler.
#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "app/document.hpp"
#include "core/asm_build.hpp"
#include "core/asm_export.hpp"
#include "core/asm_project.hpp"
#include "core/climber_routes.hpp"
#include "core/demos.hpp"
#include "core/expand.hpp"
#include "core/teleporters.hpp"
#include "core/triggers.hpp"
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

// The game's state once per pass of the main loop (loc_884A_main_loop): room, objects' places and IDs, Shadax's
// direction, staff pieces, death/teleport, demo number and buttons. Bank 4's routines cost a few cycles, so a room
// can take part of a frame longer to load: the ticks are compared, not the frames.
std::vector<std::array<u8, 20>> ticks(const Rom& rom, int frames) {
    emu::Nes n;
    std::vector<std::array<u8, 20>> out;
    if (!n.load(rom.bytes())) return out;
    n.setBreakpoint(0, 0x884A);
    for (int f = 0; f < frames; ++f) {
        n.setButtons(f >= frames - 900 && f % 300 < 3 ? emu::kStart : 0);  // Start near the end: leave the demos
        for (;;) {
            n.runFrame();
            if (!n.breakpointHit()) break;
            const auto& r = n.ram();
            out.push_back({r[0x15], r[0x2D], r[0x2E], r[0x2F], r[0x30], r[0x31], r[0x32], r[0x33], r[0x34], r[0x35],
                           r[0x36], r[0x37], r[0x38], r[0x73C], r[0x73D], r[0x73E], r[0x73F], r[0x795], r[0x799], r[0x0B]});
            n.resume();
        }
    }
    return out;
}

// The game at the start of a room (bank 0 mapped), as RoomRenderer::init gets it.
bool boot(const Rom& rom, emu::Nes& nes) {
    if (!nes.load(rom.bytes())) return false;
    nes.setBreakpoint(0, 0x880A);  // loc_880A_start_room
    for (int frame = 0; frame < 6000; ++frame) {
        nes.setButtons(frame > 100 && frame % 60 < 4 ? emu::kStart : 0);
        const bool done = nes.runFrame();
        if (nes.breakpointHit()) {
            nes.clearBreakpoint();
            nes.setButtons(0);
            return true;
        }
        if (!done) return false;
    }
    return false;
}

constexpr u16 kSentinel = 0x6000;  // JMP $6000 in the emulator's extra memory: where a called routine returns to

struct Call {
    bool returned = false;
    u8 p = 0;  // flags on return
    std::vector<int> removed;  // X of each call of bank 4's copy of sub_9E92_remove_object
    std::array<u8, 0x800> ram{};  // on return
};

// Calls the bank 0 routine at `pc` (its call-stub to bank 4) in `room` with A = `a`, until it returns.
Call call(emu::Nes nes, u16 pc, u8 room, u8 a) {
    Call out;
    nes.setExtraRom({0x4C, 0x00, 0x60});
    nes.poke(0x15, room);    // ram_current_room
    nes.poke(0x076A, 0x00);  // ram_076A_resume_room: sub_9D6F_hide_objects runs only when it is 0
    nes.ppu().ctrl = static_cast<u8>(nes.ppu().ctrl & 0x7F);  // no NMI in the middle
    auto& cpu = nes.cpu();
    const u16 ret = kSentinel - 1;  // as JSR pushes it
    nes.poke(static_cast<u16>(0x100 | cpu.s), static_cast<u8>(ret >> 8));
    cpu.s = static_cast<u8>(cpu.s - 1);
    nes.poke(static_cast<u16>(0x100 | cpu.s), static_cast<u8>(ret & 0xFF));
    cpu.s = static_cast<u8>(cpu.s - 1);
    cpu.pc = pc;
    cpu.a = a;
    nes.clearBreakpoint();
    nes.addBreakpoint(-1, kSentinel);
    nes.addBreakpoint(kTablesBank, 0x80D3);  // sub_80D3_remove_object
    for (int frame = 0; frame < 20; ++frame) {
        const bool done = nes.runFrame();
        if (nes.breakpointHit()) {
            if (nes.breakpointAddr() == kSentinel) {
                out.returned = true;
                out.p = cpu.p;
                out.ram = nes.ram();
                return out;
            }
            out.removed.push_back(cpu.x);
            nes.resume();
            continue;
        }
        if (!done) return out;
    }
    return out;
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
    CHECK(!original.expanded() && original.bankCount() == 4 && !tablesInBank4(original));
    Rom big = original;
    CHECK(expandRom(big, &err));
    CHECK(big.expanded() && big.bankCount() == 8 && tablesInBank4(big));
    CHECK(big.bytes().size() == Rom::kHeaderSize + 8 * Rom::kBankSize);
    CHECK(big.bytes()[4] == 0x10);
    CHECK(std::equal(big.bytes().begin() + 5, big.bytes().begin() + Rom::kHeaderSize, original.bytes().begin() + 5));
    for (int b = 0; b < 8; ++b) {  // every bank: the $FE00 block (with its bank switch entries) and the vectors
        bool block = true;
        for (unsigned a = kExpandedFreeEnd; a <= 0xFFFF; ++a)
            if (a != 0xFFF9 && a != 0xFF7A) block &= big.read(b, static_cast<u16>(a)) == big.read(3, static_cast<u16>(a));
        CHECK(block);
        CHECK(big.read(b, 0xFFF9) == b);
        CHECK(big.read16(b, 0xFFFC) == 0xFE00);  // reset vector
    }
    CHECK(big.read(0, 0xFFC9) == 4 && big.read(0, 0xFFF0) == 4);  // the climber step and con_bsw_bank_4 map bank 4
    for (int b = 5; b < 8; ++b) {
        bool free = true;
        for (unsigned a = 0x8000; a < kExpandedFreeEnd; ++a) free &= big.read(b, static_cast<u16>(a)) == 0xFF;
        CHECK(free);
    }
    // Banks 0-3 changed only where the moved code was (its old tables stay, as copies nothing reads).
    for (std::size_t i = Rom::kHeaderSize; i < original.bytes().size(); ++i) {
        if (big.bytes()[i] == original.bytes()[i]) continue;
        const int b = static_cast<int>((i - Rom::kHeaderSize) / Rom::kBankSize);
        const unsigned a = 0x8000 + (i - Rom::kHeaderSize) % Rom::kBankSize;
        const bool known = (b == 0 && ((a >= 0x951F && a < 0x9564) || (a >= 0x9CE4 && a < 0x9D42) || (a >= 0x9D6F && a < 0x9DD3) ||
                                       (a >= 0xBA8F && a < 0xBAB2) || (a >= 0xBBE2 && a < 0xBC07))) ||
                           (b == 3 && a >= 0xE5F2 && a < 0xE648) || a == 0xFFC9 || a == 0xFFCA || a == 0xFFCB || (a >= 0xFFF0 && a < 0xFFF3);
        if (!known) std::fprintf(stderr, "unexpected change in bank %d $%04X\n", b, a);
        CHECK(known);
    }
    Rom twice = big;
    CHECK(!expandRom(twice, &err) && twice.bytes() == big.bytes());

    // The tables read the same from bank 4, with more room.
    {
        const TriggerTables t0 = readTriggerTables(original), t1 = readTriggerTables(big);
        CHECK(t1.loaded && t1 == t0 && t1.exitCapacity == 63 && t1.objectCapacity == 63);
        const Teleporters p0 = readTeleporters(original), p1 = readTeleporters(big);
        CHECK(p1.loaded && p1 == p0 && p1.capacity == 62);
        const Demos d0 = readDemos(original), d1 = readDemos(big);
        CHECK(d1.loaded && d1 == d0 && d1.poolSize == 2048);
        const ClimberRoutes r0 = readClimberRoutes(original), r1 = readClimberRoutes(big);
        CHECK(r1.loaded && r1 == r0 && r1.poolSize == 428);
        CHECK(triggerSites(big).bank == 4 && teleporterSite(big).bank == 4 && demoSites(big).bank == 4 && routeSites(big).bank == 4);
    }
    // A 256 KB ROM from before the tables moved (only banks 4-7 added): upgraded the same way.
    {
        Rom plain = big;
        CHECK(revertPatch(plain, expandedCodePatch()));
        for (unsigned a = kBank4TablesStart; a < kBank4TablesEnd; ++a) plain.write(4, static_cast<u16>(a), 0xFF);
        CHECK(plain.expanded() && !tablesInBank4(plain));
        Rom up = plain;
        CHECK(moveTablesToBank4(up, &err) && up.bytes() == big.bytes());
        CHECK(!moveTablesToBank4(up, &err));
        const fs::path plainPath = work / "plain256.nes";
        CHECK(plain.save(plainPath.string(), &err));
        Document d;
        CHECK(d.open(plainPath.string(), &err) && d.movedTablesOnOpen() && d.dirty() && d.baseRom().bytes() == big.bytes());
    }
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

    // 3. The game plays the same, tick for tick: the title, every gameplay demo (rooms with key, detonator and
    // staff piece rules, climbers), a new game.
    {
        const auto a = ticks(original, 20000), b = ticks(big, 20000);
        CHECK(a.size() > 5000 && a == b);
        if (a != b)
            for (std::size_t i = 0; i < std::min(a.size(), b.size()); ++i)
                if (a[i] != b[i]) {
                    std::fprintf(stderr, "tick %zu differs (room $%02X)\n", i, a[i][0]);
                    break;
                }
    }
    // Tables longer than the original game's work: rules at the end of a full bank 4 table, the last teleporter pair,
    // demo input far into the pool.
    Rom longTables;
    {
        Document doc;
        CHECK(doc.open(bigPath.string(), &err));
        constexpr u8 kRoom = 0x10, kOther = 0x11, kKey = 0xD2;  // rooms with no rules; key $D2: not collected yet
        TriggerTables& t = doc.bank().triggers;
        while (static_cast<int>(t.exits.size()) < t.exitCapacity - 1) t.exits.push_back({0xFC, kKey, 0x00, kExitBitSE});
        t.exits.push_back({kRoom, kKey, 0x00, kExitBitSE});
        while (static_cast<int>(t.objects.size()) < t.objectCapacity - 1) t.objects.push_back({0xFC, kKey, 0x00, 0x07});
        t.objects.push_back({kRoom, kKey, 0x00, 0x05});
        Teleporters& p = doc.bank().teleporters;
        while (p.entries.size() < p.capacity - 2) p.entries.push_back({0xFC, 0x10, 0x10, 0x10});
        p.entries.push_back({kOther, 0x20, 0x30, 0x18});
        p.entries.push_back({kRoom, 0x40, 0x50, 0x10});
        CHECK(doc.rebuild(&err, nullptr));
        if (!err.empty()) std::fprintf(stderr, "rebuild: %s\n", err.c_str());
        const Rom& built = doc.builtRom();
        longTables = built;
        CHECK(readTriggerTables(built).exits.size() == 63 && readTeleporters(built).entries.size() == 62);
        TriggerTables over = doc.bank().triggers;
        over.exits.push_back({0xFC, kKey, 0x00, 1});
        Rom copy = built;
        CHECK(!writeTriggerTables(copy, over, &err));  // a 64th does not fit

        emu::Nes nes;
        CHECK(boot(built, nes));
        Call c = call(nes, 0x9CE4, kRoom, kExitBitSE);  // sub_9CE4_check_hidden_exit: Z set hides the exit
        CHECK(c.returned && (c.p & 0x02));
        c = call(nes, 0x9CE4, kRoom, kExitBitNE);
        CHECK(c.returned && !(c.p & 0x02));
        c = call(nes, 0x9D6F, kRoom, 0);  // sub_9D6F_hide_objects: objects 1 and 3
        CHECK(c.returned && c.removed == (std::vector<int>{1, 3}));
        // Teleporter lookup ($951F): in kOther, he is sent to kRoom's entry of the 31st pair.
        {
            emu::Nes n = nes;
            n.poke(0x0799, 0);
            const Call tc = call(n, 0x951F, kOther, 0);
            CHECK(tc.returned && (tc.p & 0x01));  // C set: teleporting
            CHECK(tc.ram[0x15] == kRoom && tc.ram[0x0792] == 0x40 && tc.ram[0x0793] == 0x50 && tc.ram[0x0794] == 0x10);
        }
        // Demo input read from deep in the 2 KB pool (sub_BBE2_read_demo_command, ram_004D_t01_data).
        {
            Rom demoRom = built;
            demoRom.write(4, 0x8C00, 0x01);  // walk right ...
            demoRom.write(4, 0x8C01, 0x5A);  // ... until Y = $5A
            emu::Nes n;
            CHECK(boot(demoRom, n));
            n.poke(0x4D, 0x00);
            n.poke(0x4E, 0x8C);
            const Call dc = call(n, 0xBBE2, kRoom, 0);
            CHECK(dc.returned && dc.ram[0x07A3] == 0x01 && dc.ram[0x07A4] == 0x5A && dc.ram[0x4D] == 0x02 && dc.ram[0x4E] == 0x8C);
        }
    }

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
            // Full bank 4 tables are written into its table region (generated text) and build exactly.
            CHECK(exportToDisassembly(longTables, copy.string(), &res, &err, false, &tools));
            if (!err.empty()) std::fprintf(stderr, "export (long tables): %s\n", err.c_str());
            CHECK(std::find(res.changedFiles.begin(), res.changedFiles.end(), "bank_04.asm") != res.changedFiles.end());
            AsmProjectBuild longBuilt;
            CHECK(assembleProject(copy.string(), longBuilt, &err, &tools) && longBuilt.rom.bytes() == longTables.bytes());
            CHECK(exportToDisassembly(big, copy.string(), &res, &err, false, &tools));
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
