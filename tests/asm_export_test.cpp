// ASM export: writing the editor's regions into a copy of the disassembly and assembling it with
// ca65/ld65 (through the disassembly's own preparations.lua) must give exactly the editor's ROM.
//   asm_export_test <rom> <disassembly folder> <work folder>
// Exits with 77 (skipped) when the assembler or Lua cannot be run.
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>

#include "core/asm_export.hpp"
#include "core/patches.hpp"
#include "core/roombank.hpp"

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

std::string romBytes(const Rom& rom) { return std::string(rom.bytes().begin(), rom.bytes().end()); }

// Assembles the test's copy of the disassembly (through a second private copy).
std::string assemble(const fs::path& work, const AsmTools& t) {
    AsmWorkDir w;
    Rom out;
    std::string err;
    if (!w.create(work.string(), &err) || !w.assemble(t, out, &err)) {
        std::fprintf(stderr, "assemble: %s\n", err.c_str());
        return {};
    }
    return romBytes(out);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: asm_export_test <rom> <disassembly folder> <work folder>\n");
        return 2;
    }
    const fs::path disasm = argv[2];
    const fs::path work = fs::path(argv[3]) / "asm_export";
    if (!fs::exists(disasm / "bank_FF.asm") || !fs::exists(disasm / "preparations.lua")) {
        std::printf("SKIP: no disassembly in %s\n", disasm.string().c_str());
        return 77;
    }

    // A fresh copy of the disassembly (the real one is never touched).
    std::error_code ec;
    fs::remove_all(work, ec);
    fs::create_directories(work / "_misc" / "documentation");
    for (const auto& e : fs::directory_iterator(disasm)) {
        const std::string ext = e.path().extension().string();
        if (e.is_regular_file() && (ext == ".asm" || ext == ".inc" || ext == ".cfg" || ext == ".lua" || ext == ".bin"))
            fs::copy_file(e.path(), work / e.path().filename());
    }
    fs::copy(disasm / "incbin", work / "incbin", fs::copy_options::recursive);
    if (fs::exists(disasm / "_misc/documentation/room data notes.txt"))
        fs::copy_file(disasm / "_misc/documentation/room data notes.txt", work / "_misc/documentation/room data notes.txt");

    const AsmTools t = findAsmTools(disasm.string());
    std::string err;
    Rom original;
    if (!original.load(argv[1], &err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }

    // The unchanged disassembly must assemble to the ROM, or the comparison below means nothing.
    const std::string before = assemble(work, t);
    if (before.empty()) {
        std::printf("SKIP: cannot assemble (lua/ca65/ld65 missing?), see %s\n", (work / "asm_test.log").string().c_str());
        return 77;
    }
    CHECK(before == romBytes(original));

    // 1. Original ROM: the first export converts the regions (nothing changes if the disassembly was
    // already converted), the result assembles to the same ROM.
    const bool converted = readFile(work / "bank_FF.asm").find("; @soledit begin room_data") != std::string::npos;
    AsmExportResult res;
    CHECK(exportToDisassembly(original, work.string(), &res, &err, false, &t));
    if (!err.empty()) std::fprintf(stderr, "%s\n", err.c_str());
    CHECK(res.changedFiles.size() == (converted ? 0u : 1u));
    const std::string text1 = readFile(work / "bank_FF.asm");
    CHECK(text1.find("; @soledit begin room_data") != std::string::npos);
    CHECK(text1.find("; @soledit begin room_pointers") != std::string::npos);
    CHECK(text1.find("; note (original game):") != std::string::npos);
    CHECK(text1.find("_off000_") == std::string::npos);  // all old room labels were replaced
    CHECK(assemble(work, t) == romBytes(original));

    // Exporting again changes nothing.
    AsmExportResult again;
    CHECK(exportToDisassembly(original, work.string(), &again, &err, false, &t));
    CHECK(again.changedFiles.empty());

    // A disassembly exported by an editor that did not edit the intro and ending rooms: they follow the region. The
    // next export takes them in, and nothing else changes.
    {
        const std::string eol = text1.find("\r\n") == std::string::npos ? "\n" : "\r\n";
        const std::string end = "; @soledit end room_data" + eol, intro = "\ntbl_0x01E57F_intro_cutscene_room_data:";
        std::string old = text1;
        const std::size_t e = old.find(end);
        CHECK(e != std::string::npos);
        old.erase(e, end.size());
        const std::size_t at = old.find(intro);
        CHECK(at != std::string::npos && at < e);
        old.insert(at + 1, end);
        std::ofstream(work / "bank_FF.asm", std::ios::binary) << old;
        CHECK(assemble(work, t) == romBytes(original));
        CHECK(exportToDisassembly(original, work.string(), nullptr, &err, false, &t));
        auto noBlankLines = [](const std::string& text) {
            std::string out;
            std::stringstream in(text);
            for (std::string l; std::getline(in, l);)
                if (!l.empty() && l != "\r") out += l + "\n";
            return out;
        };
        CHECK(noBlankLines(readFile(work / "bank_FF.asm")) == noBlankLines(text1));
        CHECK(assemble(work, t) == romBytes(original));
        std::ofstream(work / "bank_FF.asm", std::ios::binary) << text1;
    }

    // 2. Edited bank: reclaim the unused bytes (every room after $00 moves), give room $A2 its own
    // copy of room $00, add a block to room $01 and an object to room $03.
    RoomBank bank;
    CHECK(decodeRoomBank(original, bank, &err));
    bank.dropRawChunks();
    bank.rooms.push_back(bank.room(0x00));
    bank.idToRoom[0xA2] = static_cast<int>(bank.rooms.size() - 1);
    bank.layout.push_back(RoomChunk{static_cast<int>(bank.rooms.size() - 1)});
    bank.rooms.back().blocks.push_back(NormalBlock{0x00, 0x22, 0, 0x80, {}});
    bank.room(0x01).blocks.push_back(NormalBlock{0x05, 0x11, 0, 0x80, {}});
    if (bank.room(0x03).sprites.size() < 3) bank.room(0x03).sprites.push_back(Sprite{0x0A, 0x44, 0x00, {0x20, 0x0F}});
    bank.dropCutsceneObjects();  // and the cut-scene rooms, which move too: bank 0 has their addresses
    bank.room(kIntroRoom).blocks.push_back(NormalBlock{0x05, 0x33, 0, 0x80, {}});
    Rom edited = original;
    CHECK(encodeRoomBank(bank, edited, &err));
    CHECK(romBytes(edited) != romBytes(original));
    AsmExportResult res2;
    CHECK(exportToDisassembly(edited, work.string(), &res2, &err, false, &t));
    CHECK(roomDataAddress(edited, kIntroRoom) != roomDataAddress(original, kIntroRoom));
    CHECK(res2.changedFiles.size() == 2);  // bank_FF.asm, and the listing bytes of bank_00.asm's operands
    CHECK(readFile(work / "bank_00.asm").find("LDA #< tbl_0x01E57F_intro_cutscene_room_data") != std::string::npos);
    CHECK(readFile(work / "bank_FF.asm").find("room_data_A2:") != std::string::npos);
    CHECK(assemble(work, t) == romBytes(edited));

    // 3. Exporting the original again restores the original ROM (and the same text as step 1).
    CHECK(exportToDisassembly(original, work.string(), nullptr, &err, false, &t));
    CHECK(readFile(work / "bank_FF.asm") == text1);
    CHECK(assemble(work, t) == romBytes(original));

    // 4. Edits outside the regions are made in place: an instruction operand (starting lives,
    // LDA #), a table byte (teleporters) and text bytes (bank 1 cut-scene text).
    {
        Rom inPlace = original;
        inPlace.write(0, 0x8D46, 7);
        inPlace.write(0, 0x9564, static_cast<u8>(inPlace.read(0, 0x9564) ^ 0x01));
        inPlace.write(1, 0x87C6, static_cast<u8>(inPlace.read(1, 0x87C6) + 1));
        inPlace.write(1, 0x87C7, static_cast<u8>(inPlace.read(1, 0x87C7) + 1));
        AsmExportResult r4;
        CHECK(exportToDisassembly(inPlace, work.string(), &r4, &err, false, &t));
        if (!err.empty()) std::fprintf(stderr, "%s\n", err.c_str());
        CHECK(r4.changedFiles.size() == 2);  // bank_00.asm, bank_01.asm
        CHECK(readFile(work / "bank_00.asm").find("LDA #$07") != std::string::npos);
        CHECK(assemble(work, t) == romBytes(inPlace));
        // And back.
        CHECK(exportToDisassembly(original, work.string(), nullptr, &err, false, &t));
        CHECK(assemble(work, t) == romBytes(original));
        CHECK(readFile(work / "bank_FF.asm") == text1);
    }
    // The completion rate (Tools > Extras): "LDA #< $0200" / "LDA #> $0200" and an ADC in bank 2.
    {
        GameExtras e = readExtras(original);
        CHECK(e.completionOk);
        e.itemPoints = 6;
        e.fullPoints = 0x0145;
        Rom rate = original;
        CHECK(writeExtras(rate, e, &err));
        const std::string before2 = readFile(work / "bank_02.asm");
        AsmExportResult r;
        CHECK(exportToDisassembly(rate, work.string(), &r, &err, false, &t));
        if (!err.empty()) std::fprintf(stderr, "%s\n", err.c_str());
        CHECK(r.changedFiles.size() == 1 && readFile(work / "bank_02.asm") != before2);
        CHECK(assemble(work, t) == romBytes(rate));
        CHECK(exportToDisassembly(original, work.string(), nullptr, &err, false, &t));
        CHECK(assemble(work, t) == romBytes(original));
    }
    // Tools > Edit objects: operands, and pointers written as labels, so that they follow code moved by hand.
    {
        RoomBank b;
        CHECK(decodeRoomBank(original, b, &err));
        b.objectEdits.ranges[0] = {20, 48};                                                    // $14
        b.objectEdits.items[0] = ItemKind::Green;                                              // $C0, a hat: needs the game fix
        b.objectEdits.items[static_cast<std::size_t>(itemIndex(0xDB))] = ItemKind::Blue;       // a yellow potion
        b.objectEdits.items[static_cast<std::size_t>(itemIndex(0xDC))] = ItemKind::Hat;        // a blue potion
        b.objectEdits.climbers[static_cast<std::size_t>(climberIndex(0x1C))] = ClimberLook::Ghost;
        syncItemTexts(b.texts, b.objectEdits);
        Rom objects = original;
        CHECK(encodeRoomBank(b, objects, &err));
        const std::string before0 = readFile(work / "bank_00.asm"), before2 = readFile(work / "bank_02.asm");
        CHECK(exportToDisassembly(objects, work.string(), nullptr, &err, false, &t));
        if (!err.empty()) std::fprintf(stderr, "%s\n", err.c_str());
        CHECK(assemble(work, t) == romBytes(objects));
        CHECK(readFile(work / "bank_val.inc").find("FIX_ITEM_PICTURE_TILES = 1") != std::string::npos);
        const std::string b00 = readFile(work / "bank_00.asm"), b02 = readFile(work / "bank_02.asm");
        CHECK(b02.find(".if FIX_ITEM_PICTURE_TILES") != std::string::npos);
        // Lines whose pointer operand changed still name a label.
        auto changedLines = [](const std::string& was, const std::string& now) {
            std::istringstream a(was), c(now);
            std::multiset<std::string> old;
            for (std::string l; std::getline(a, l);) old.insert(l);
            std::vector<std::string> out;
            for (std::string l; std::getline(c, l);)
                if (const auto it = old.find(l); it != old.end()) old.erase(it);
                else out.push_back(l);
            return out;
        };
        int labelled = 0;
        for (const auto& [was, now] : {std::pair{&before0, &b00}, std::pair{&before2, &b02}})
            for (const std::string& l : changedLines(*was, *now)) {
                std::printf("  %s\n", l.c_str());
                labelled += l.find(".byte < ") != std::string::npos || l.find(".byte > ") != std::string::npos;
            }
        // 3 items x (what it gives, tilemap (2 of them), colours, text) + 1 climber, two halves each.
        CHECK(labelled == 2 * (3 + 2 + 3 + 3 + 1));
        CHECK(exportToDisassembly(original, work.string(), nullptr, &err, false, &t));
        CHECK(assemble(work, t) == romBytes(original));
        CHECK(exportToDisassembly(objects, work.string(), nullptr, &err, false, &t));  // the same text again
        CHECK(readFile(work / "bank_00.asm") == b00 && readFile(work / "bank_02.asm") == b02);
        CHECK(exportToDisassembly(original, work.string(), nullptr, &err, false, &t));
        for (const std::string& l : changedLines(before2, readFile(work / "bank_02.asm"))) std::printf("  back: %s\n", l.c_str());
        for (const std::string& l : changedLines(before0, readFile(work / "bank_00.asm"))) std::printf("  back: %s\n", l.c_str());
    }
    // Tools > Edit text: cut-scene order and portraits: labels again, and the ending's operands.
    {
        RoomBank b;
        CHECK(decodeRoomBank(original, b, &err));
        swapCutscenes(b.texts, 0, 2);
        CHECK(setCutscenePortrait(b.texts, 5, kMorbiusDefeated));
        std::swap(b.texts.endingCutscenes[0], b.texts.endingCutscenes[4]);
        b.texts.staffPal[0] = 0x16;
        CHECK(moveInOpening(b.texts, 2, false) == 2);  // 3 + 2 screens
        b.texts.endingCutscenes[3] = -1;               // one left out: a call to a labelled RTS
        b.texts.titlePicturePal[1] = 0x16;
        Rom scenes = original;
        CHECK(encodeRoomBank(b, scenes, &err));
        const std::string was = readFile(work / "bank_01.asm");
        CHECK(exportToDisassembly(scenes, work.string(), nullptr, &err, false, &t));
        if (!err.empty()) std::fprintf(stderr, "%s\n", err.c_str());
        CHECK(assemble(work, t) == romBytes(scenes));
        const std::string now = readFile(work / "bank_01.asm");
        CHECK(now != was);
        CHECK(readFile(work / "bank_00.asm").find("JSR bra_8541_RTS") != std::string::npos);
        for (const char* label : {"< _off004_AB20_12_morbius_defeated", "> _off005_A890_12_morbius_defeated"}) {
            auto count = [&](const std::string& s) {
                int n = 0;
                for (std::size_t p = s.find(label); p != std::string::npos; p = s.find(label, p + 1)) ++n;
                return n;
            };
            CHECK(count(now) == count(was) + 1);
        }
        CHECK(exportToDisassembly(original, work.string(), nullptr, &err, false, &t));
        CHECK(assemble(work, t) == romBytes(original));
        CHECK(readFile(work / "bank_00.asm").find("JSR bra_8541_RTS") == std::string::npos);
    }
    // A changed instruction (not an operand) is refused, and nothing is written.
    {
        Rom code = original;
        code.write(0, 0x8D45, 0xEA);  // NOP over LDA #lives
        const std::string before00 = readFile(work / "bank_00.asm");
        std::string why;
        CHECK(!exportToDisassembly(code, work.string(), nullptr, &why, false, &t));
        CHECK(why.find("instruction itself changed") != std::string::npos);
        CHECK(readFile(work / "bank_00.asm") == before00);
    }

    // 5. Game fixes: written as ".if FIX_x" blocks with the original code in ".else"; the switch in
    // bank_val.inc follows the ROM (on, off, on again), and the original lines are kept each time.
    {
        Rom fixed = original;
        CHECK(applyPatch(fixed, keyExitTilePatch(), nullptr));
        CHECK(applyPatch(fixed, specialTimingPatch(), nullptr));
        CHECK(applyPatch(fixed, keepItemsPatch(), nullptr));
        CHECK(applyPatch(fixed, completionRatePatch(), nullptr));
        AsmExportResult r5;
        CHECK(exportToDisassembly(fixed, work.string(), &r5, &err, false, &t));
        if (!err.empty()) std::fprintf(stderr, "%s\n", err.c_str());
        const std::string val = readFile(work / "bank_val.inc");
        CHECK(val.find("FIX_KEY_EXIT_TILES = 1") != std::string::npos);
        CHECK(val.find("FIX_SPECIAL_TIMING = 1") != std::string::npos);
        CHECK(val.find("FIX_KEEP_ITEMS = 1") != std::string::npos);
        CHECK(val.find("FIX_COMPLETION_RATE = 1") != std::string::npos);
        const std::string b00 = readFile(work / "bank_00.asm");
        CHECK(b00.find(".if FIX_SPECIAL_TIMING") != std::string::npos);
        CHECK(b00.find(".if FIX_KEEP_ITEMS") != std::string::npos);
        CHECK(b00.find("sub_FCB9_check_SE_exit:") != std::string::npos);
        CHECK(assemble(work, t) == romBytes(fixed));

        CHECK(exportToDisassembly(original, work.string(), nullptr, &err, false, &t));
        CHECK(readFile(work / "bank_val.inc").find("FIX_SPECIAL_TIMING = 0") != std::string::npos);
        CHECK(readFile(work / "bank_val.inc").find("FIX_KEEP_ITEMS = 0") != std::string::npos);
        CHECK(assemble(work, t) == romBytes(original));

        CHECK(exportToDisassembly(fixed, work.string(), nullptr, &err, false, &t));
        CHECK(readFile(work / "bank_00.asm") == b00);
        CHECK(readFile(work / "bank_val.inc") == val);
        CHECK(assemble(work, t) == romBytes(fixed));
        CHECK(exportToDisassembly(original, work.string(), nullptr, &err, false, &t));
    }

    // 6. A region whose byte count was changed by hand is refused, and nothing is written.
    {
        std::string broken = text1;
        const std::size_t at = broken.find("room_data_01:");
        CHECK(at != std::string::npos);
        broken.insert(at, "    .byte $00\n");
        std::ofstream(work / "bank_FF.asm", std::ios::binary) << broken;
        std::string why;
        CHECK(!exportToDisassembly(original, work.string(), nullptr, &why, false, &t));
        // ld65 already refuses it (the bank overflows), before the region's own size check.
        CHECK(why.find("does not assemble") != std::string::npos || why.find("bytes instead of") != std::string::npos);
        if (why.empty()) std::fprintf(stderr, "no reason given\n");
        CHECK(readFile(work / "bank_FF.asm") == broken);
    }

    // 256 KB support: the disassembly has it; one without the EXPANDED_ROM switch (older than the support) or
    // without the bank 4 tables / second room region (an earlier version of it) is refused before any edit.
    {
        std::string why;
        CHECK(asmSupportsExpandedRom(disasm.string(), &why));
        if (!why.empty()) std::fprintf(stderr, "%s\n", why.c_str());
        const fs::path old = fs::path(argv[3]) / "asm_export_old";
        fs::remove_all(old, ec);
        fs::create_directories(old);
        std::ofstream(old / "bank_val.inc", std::ios::binary) << "con_prg_bank = $00\n";
        CHECK(!asmSupportsExpandedRom(old.string(), &why));
        CHECK(why.find("older than the 256 KB support") != std::string::npos);
        std::ofstream(old / "bank_val.inc", std::ios::binary) << "EXPANDED_ROM = 0\n";
        std::ofstream(old / "bank_04.asm", std::ios::binary) << "; @soledit begin bank4_tables\n";
        std::ofstream(old / "bank_FF.asm", std::ios::binary) << "; @soledit begin room_data\n";
        CHECK(!asmSupportsExpandedRom(old.string(), &why));
        CHECK(why.find("earlier version") != std::string::npos);
        std::ofstream(old / "bank_FF.asm", std::ios::binary) << "; @soledit begin room_data_2\n";
        CHECK(asmSupportsExpandedRom(old.string(), &why));
        // The export refuses a 256 KB ROM for it with that reason, without assembling anything.
        Rom big = original;
        big.bytes().resize(Rom::kHeaderSize + 8 * Rom::kBankSize, 0xFF);
        big.bytes()[4] = 16;
        std::ofstream(old / "bank_val.inc", std::ios::binary) << "x = 1\n";
        if (big.expanded()) {
            CHECK(!exportToDisassembly(big, old.string(), nullptr, &why, true, &t));
            CHECK(why.find("older than the 256 KB support") != std::string::npos);
        }
        fs::remove_all(old, ec);
    }

    // Helpers.
    std::vector<std::string> labels;
    CHECK(asmLineByteCount("- D 0 - I - 0x018398 06:8388: 27        .byte $27, $17, $37   ; room palette", &labels,
                           nullptr) == 3);
    CHECK(asmLineByteCount("lbl: .word a, b ; x", &labels, nullptr) == 4 && labels.back() == "lbl");
    CHECK(asmLineByteCount("    .byte \"AB;C\", 1", nullptr, nullptr) == 5);
    CHECK(asmLineByteCount("    .res 12, $FF", nullptr, nullptr) == 12);
    CHECK(asmLineByteCount("    LDA #$00", nullptr, nullptr) < 0);

    if (failures) {
        std::fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    std::printf("asm export OK\n");
    return 0;
}
