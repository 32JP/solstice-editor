// Exit and object rule tables longer than the original game's (core/triggers.hpp).
//   rule_tables_test <rom> <disassembly folder> <work folder>
//
// 1. The game's own code: sub_9CE4_check_hidden_exit and sub_9D6F_hide_objects are called in the emulator with
//    their table pointers aimed at tables of up to 200 entries (in the emulator's extra memory at $6000, which the
//    cartridge does not have). The loops step past 256 bytes by carrying into the pointer's high byte; a rule
//    after any number of entries must work like the first one.
// 2. The editor: a copy of the disassembly gets 6 more exit and 3 more object entries (and loses 36 unused $FF
//    bytes at the end of bank 0). Opened as a project, the editor must read all 17 / 12 entries, edit them, write
//    them back into the disassembly, and refuse an 18th. The game must honour the 17th rule.
// Part 2 exits with 77 (skipped) without the disassembly or the assembler.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "app/document.hpp"
#include "ending_objects.hpp"
#include "core/asm_export.hpp"
#include "core/asm_project.hpp"
#include "core/layout.hpp"
#include "core/patches.hpp"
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

constexpr u8 kRoom = 0x10;        // any room that is not a staff piece check room
constexpr u8 kKey = 0xD2;         // not collected in a new game: its picked state is $00
constexpr u16 kSentinel = 0x6000;  // JMP $6000: where the called routine returns to
constexpr u16 kTable = 0x6010;

std::string readFile(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}
void writeFile(const fs::path& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; }

// The game at the start of a room (bank 0 mapped), as RoomRenderer::init gets it.
bool boot(const std::vector<u8>& ines, emu::Nes& nes) {
    if (!nes.load(ines)) return false;
    nes.setBreakpoint(0, addrOf(0, 0x880A));  // loc_880A_start_room
    for (int frame = 0; frame < 6000; ++frame) {
        nes.setButtons(frame > 100 && frame % 60 < 4 ? emu::kStart : 0);  // Start now and then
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

struct Call {
    bool returned = false;
    u8 p = 0;                // flags on return
    std::vector<int> removed;  // X of each sub_9E92_remove_object call
};

// Calls the bank-0 routine at `pc` (an address now) with A = `a` in room kRoom and runs it until it returns.
Call call(emu::Nes nes, u16 pc, u8 a, const std::vector<u8>& extra) {
    Call out;
    std::vector<u8> mem = extra;
    if (mem.size() < 3) mem.resize(3, 0xFF);
    mem[0] = 0x4C;  // JMP $6000
    mem[1] = 0x00;
    mem[2] = 0x60;
    nes.setExtraRom(mem);
    nes.poke(0x15, kRoom);   // ram_current_room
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
    nes.addBreakpoint(0, addrOf(0, 0x9E92));  // sub_9E92_remove_object
    for (int frame = 0; frame < 20; ++frame) {
        const bool done = nes.runFrame();
        if (nes.breakpointHit()) {
            if (nes.breakpointAddr() == kSentinel) {
                out.returned = true;
                out.p = cpu.p;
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

void put(std::vector<u8>& t, u8 room, u8 item, u8 state, u8 mask) { t.insert(t.end(), {room, item, state, mask}); }

// `fill` entries that must not count before the rule: other rooms, and this room with the other state.
std::vector<u8> table(int fill, bool withRule, u8 mask, bool objects) {
    std::vector<u8> t(kTable - kSentinel, 0xFF);
    for (int i = 0; i < fill; ++i) {
        if (i % 3 == 0) put(t, 0xFD, kKey, 0x00, 0x07);
        else if (i % 3 == 1) put(t, kRoom, kKey, 0xFF, 0x07);  // state does not match: skipped
        else if (objects) put(t, kRoom, kKey, 0x00, 0x00);     // matches, hides nothing (the loop goes on)
        else put(t, 0xFC, kKey, 0x00, 0x07);
    }
    if (withRule) put(t, kRoom, kKey, 0x00, mask);
    t.push_back(0xFF);
    return t;
}

// The game's routines with their table pointers aimed at kTable (in a copy of the PRG).
void aimTables(emu::Nes& nes) {
    auto& prg = nes.prg();
    prg[addrOf(0, 0x9CFF) - 0x8000u] = kTable & 0xFF;  // LDA #< tbl_9D42_exit_rules
    prg[addrOf(0, 0x9D03) - 0x8000u] = kTable >> 8;    // LDA #> tbl_9D42_exit_rules
    prg[addrOf(0, 0x9D75) - 0x8000u] = kTable & 0xFF;  // LDA #< tbl_9DD3_object_rules
    prg[addrOf(0, 0x9D79) - 0x8000u] = kTable >> 8;    // LDA #> tbl_9DD3_object_rules
}

bool exitHidden(const emu::Nes& nes, u8 exitBit, const std::vector<u8>& extra, bool* ok) {
    const Call c = call(nes, addrOf(0, 0x9CE4), exitBit, extra);  // sub_9CE4_check_hidden_exit
    *ok = c.returned;
    return (c.p & 0x02) != 0;  // Z set: the caller's BEQ hides the exit
}

void gameCode(const std::vector<u8>& ines) {
    emu::Nes base;
    CHECK(boot(ines, base));
    if (failures) return;
    // The original table: no rule for kRoom.
    bool ok = false;
    CHECK(!exitHidden(base, kExitBitSE, {}, &ok) && ok);

    emu::Nes nes = base;
    aimTables(nes);
    for (int fill : {0, 1, 62, 63, 64, 65, 70, 200}) {
        const bool hid = exitHidden(nes, kExitBitSE, table(fill, true, kExitBitSE, false), &ok);
        if (!hid || !ok) std::fprintf(stderr, "exit rule after %d entries: hidden %d returned %d\n", fill, hid, ok);
        CHECK(ok && hid);
        CHECK(!exitHidden(nes, kExitBitNE, table(fill, true, kExitBitSE, false), &ok) && ok);  // another exit
        CHECK(!exitHidden(nes, kExitBitSE, table(fill, false, 0, false), &ok) && ok);          // no rule: to $FF

        const Call c = call(nes, addrOf(0, 0x9D6F), 0, table(fill, true, 0x05, true));  // sub_9D6F_hide_objects
        const std::set<int> removed(c.removed.begin(), c.removed.end());
        if (!c.returned || removed != std::set<int>{1, 3})
            std::fprintf(stderr, "object rule after %d entries: returned %d, %zu removals\n", fill, c.returned, c.removed.size());
        CHECK(c.returned && removed == (std::set<int>{1, 3}));
        const Call none = call(nes, addrOf(0, 0x9D6F), 0, table(fill, false, 0, true));
        CHECK(none.returned && none.removed.empty());
    }
}

// Inserts `lines` before the line holding `where`.
bool insertBefore(std::string& t, const std::string& where, const std::string& lines) {
    const std::size_t at = t.find(where);
    if (at == std::string::npos) return false;
    t.insert(t.rfind('\n', at) + 1, lines);
    return true;
}

// Replaces the lines from the one holding `first` to the one holding `last` with `lines`.
bool replaceLines(std::string& t, const std::string& first, const std::string& last, const std::string& lines) {
    const std::size_t a = t.find(first);
    const std::size_t b = a == std::string::npos ? a : t.find(last, a);
    if (b == std::string::npos) return false;
    const std::size_t bol = t.rfind('\n', a) + 1, eol = t.find('\n', b);
    t.replace(bol, eol - bol + 1, lines);
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: rule_tables_test <rom> <disassembly folder> <work folder>\n");
        return 2;
    }
    std::string err, notice;
    clearLayout();
    const Rom none;  // capacities of a 128 KB ROM depend only on the layout
    CHECK(exitRuleCapacity(none) == kOriginalExitTriggerCapacity && objectRuleCapacity(none) == kOriginalObjectTriggerCapacity);

    // 1. The game's code.
    Document a;
    if (!a.open(argv[1], &err) || !a.rebuild(&err, &notice)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    CHECK(a.bank().triggers.exits.size() == 11 && a.bank().triggers.objects.size() == 9);
    gameCode(a.builtRom().bytes());

    // 2. A disassembly with longer tables.
    const fs::path disasm = argv[2];
    const fs::path work = fs::path(argv[3]) / "rule_tables";
    const AsmTools tools = findAsmTools(disasm.string());
    if (!isAsmProject(disasm.string())) {
        std::printf("rule_tables_test: game code OK; SKIP the disassembly part (none in %s)\n", disasm.string().c_str());
        return failures ? 1 : 77;
    }
    std::error_code ec;
    fs::remove_all(work, ec);
    fs::create_directories(work);
    for (const auto& e : fs::directory_iterator(disasm)) {
        const std::string ext = e.path().extension().string();
        if (e.is_regular_file() && (ext == ".asm" || ext == ".inc" || ext == ".cfg" || ext == ".lua" || ext == ".bin"))
            fs::copy_file(e.path(), work / e.path().filename());
    }
    fs::copy(disasm / "incbin", work / "incbin", fs::copy_options::recursive);
    {
        std::string t = readFile(work / "bank_00.asm");
        const std::string eol = t.find("\r\n") != std::string::npos ? "\r\n" : "\n";
        std::string exits, objects;
        for (int i = 0; i < 6; ++i) exits += ".byte $FD, $D2, $00, $01   ; rule_tables_test" + eol;
        for (int i = 0; i < 3; ++i) objects += ".byte $FD, $D2, $00, $01   ; rule_tables_test" + eol;
        CHECK(insertBefore(t, "00:9D6E:", exits));    // before the exit table's $FF end token
        CHECK(insertBefore(t, "00:9DF7:", objects));  // before the object table's
        // The 36 bytes come from unused code before the tables (not from the $FF bytes at $FCB9: the
        // "Stable tiles for key-locked exits" game fix needs those): $8F43-$8F58 (22 bytes) goes, and
        // $8E9F-$8EB2 (20 bytes) becomes 6.
        CHECK(replaceLines(t, "00:8F43:", "00:8F57:", ""));
        CHECK(replaceLines(t, "00:8E9F:", "00:8EB2:", ".byte $FF, $FF, $FF, $FF, $FF, $FF   ; rule_tables_test" + eol));
        writeFile(work / "bank_00.asm", t);
    }
    AsmProjectBuild build;
    if (!assembleProject(work.string(), build, &err, &tools)) {
        std::printf("rule_tables_test: game code OK; SKIP the disassembly part (cannot assemble: %s)\n", err.c_str());
        fs::remove_all(work, ec);
        return failures ? 1 : 77;
    }
    setLayout(build.labels);
    CHECK(exitRuleCapacity(none) == 17 && objectRuleCapacity(none) == 12);
    CHECK(addrOf(0, 0x9D42) == 0x9D42 - 36 && addrOf(0, 0x9D6F) == 0x9D6F - 12 && addrOf(0, 0x9DF8) == 0x9DF8 &&
          addrOf(0, 0xFCB9) == 0xFCB9);

    Document b;
    if (!b.open(build.rom, work.string(), &err) || !b.rebuild(&err, &notice)) {
        std::fprintf(stderr, "longer tables: %s\n", err.c_str());
        return 1;
    }
    for (const auto& u : uncertainAddresses()) std::fprintf(stderr, "uncertain: %s\n", u.c_str());
    CHECK(uncertainAddresses().empty());
    const TriggerTables before = b.bank().triggers;
    CHECK(before.loaded && before.exits.size() == 17 && before.objects.size() == 12);
    CHECK(before.exits.size() == 17 && before.exits[16] == (TriggerRule{0xFD, 0xD2, 0x00, 0x01}));
    CHECK(b.builtRom().bytes() == withoutEndingObjects(build.rom).bytes());  // unchanged tables are written back as they were

    // The last exit rule hides an exit; a room without rules after it keeps its exits.
    b.beginChange();
    b.bank().triggers.exits[16] = TriggerRule{kRoom, kKey, 0x00, kExitBitSE};
    b.bank().triggers.objects[11] = TriggerRule{kRoom, kKey, 0x00, 0x05};
    CHECK(b.rebuild(&err, &notice));
    {
        emu::Nes nes;
        CHECK(boot(b.builtRom().bytes(), nes));
        bool ok = false;
        CHECK(exitHidden(nes, kExitBitSE, {}, &ok) && ok);
        CHECK(!exitHidden(nes, kExitBitNE, {}, &ok) && ok);
        const Call c = call(nes, addrOf(0, 0x9D6F), 0, {});
        CHECK(c.returned && std::set<int>(c.removed.begin(), c.removed.end()) == (std::set<int>{1, 3}));
    }

    // The key-exit game fix still has its space ($FCB9) and works with the longer table.
    CHECK(b.baseKeyExitPatch() != PatchState::Conflict);
    b.enableKeyExitPatch();
    CHECK(b.rebuild(&err, &notice));
    CHECK(patchState(b.builtRom(), keyExitTilePatch()) == PatchState::Applied);
    {
        emu::Nes nes;
        CHECK(boot(b.builtRom().bytes(), nes));
        bool ok = false;
        CHECK(exitHidden(nes, kExitBitSE, {}, &ok) && ok);
    }

    // Written into the disassembly and read back.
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
    CHECK(c.bank().triggers == b.bank().triggers && c.keyExitPatchEnabled());

    // An 18th exit rule does not fit.
    c.beginChange();
    c.bank().triggers.exits.push_back(TriggerRule{0xFD, 0xD2, 0x00, 0x01});
    CHECK(!c.rebuild(&err, &notice) && err.find("17 exit") != std::string::npos);

    clearLayout();
    fs::remove_all(work, ec);
    if (failures) {
        std::fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    std::printf("rule_tables_test: OK\n");
    return 0;
}
