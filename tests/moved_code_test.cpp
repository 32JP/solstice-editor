// A plain .nes ROM whose code moved compared with the original game (built from a changed disassembly, or
// another hack) opened without its disassembly folder: the editor must not write its tables at the original
// addresses (over the moved code), must rebuild an unchanged ROM byte for byte, must refuse a ROM whose room
// region ends elsewhere, and must not crash on pointers that lead outside the ROM.
#include <algorithm>
#include <cstdio>
#include <string>

#include "app/document.hpp"
#include "ending_objects.hpp"
#include "core/layout.hpp"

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

bool sameBank(const Rom& a, const Rom& b, int bank) {
    const auto at = static_cast<std::ptrdiff_t>(a.offset(bank, 0x8000));
    return std::equal(a.bytes().begin() + at, a.bytes().begin() + at + static_cast<std::ptrdiff_t>(Rom::kBankSize),
                      b.bytes().begin() + at);
}

bool contains(const std::vector<std::string>& v, const std::string& s) {
    return std::find(v.begin(), v.end(), s) != v.end();
}

// Moves the credit object of the first placed credit one step; returns false if there is none.
bool moveFirstCredit(Document& doc) {
    const auto credits = findCredits(doc.bank());
    if (credits.empty()) return false;
    doc.beginChange();
    Sprite& s = doc.bank().room(credits.front().room).sprites[static_cast<std::size_t>(credits.front().sprite)];
    s.xy = static_cast<u8>((s.xy & 0xF0) | (((s.xy & 0x0F) + 1) & 0x0F));
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: moved_code_test <rom> <outdir>\n");
        return 2;
    }
    const std::string outDir = argv[2];
    clearLayout();  // a plain .nes file: the original addresses
    Rom original;
    std::string err, notice;
    if (!original.load(argv[1], &err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }

    // --- the original game: every table found; the test edit does change the credit table ---
    {
        Document doc;
        CHECK(doc.open(original, "original", &err));
        CHECK(doc.bank().tablesNotFound().empty());
        CHECK(moveFirstCredit(doc));
        CHECK(doc.rebuild(&err, &notice));
        CHECK(!sameBank(doc.baseRom(), doc.builtRom(), 0));  // credit checkpoints follow the credit
        CHECK(doc.exportJson(outDir + "/moved_code_test.json", &err));
    }

    // --- bank 0 code from $9500 on moved down one byte (a byte inserted, as an edited disassembly would) ---
    Rom moved = original;
    {
        auto& d = moved.bytes();
        const auto from = static_cast<std::ptrdiff_t>(moved.offset(0, 0x9500)), to = static_cast<std::ptrdiff_t>(moved.offset(0, 0xFDFF));
        std::copy_backward(d.begin() + from, d.begin() + to, d.begin() + to + 1);
        d[static_cast<std::size_t>(from)] = 0xEA;  // NOP
        // The assembler would also move the credit code's operands with the table ($9674 -> $9675).
        for (u16 pc : {0x95E6, 0x95EB, 0x95F3, 0x95FB}) {
            const u16 at = static_cast<u16>(pc + 1);
            CHECK(moved.read(0, at) == 0xBD);
            moved.write(0, static_cast<u16>(at + 1), static_cast<u8>(moved.read(0, static_cast<u16>(at + 1)) + 1));
        }
    }
    {
        Document doc;
        CHECK(doc.open(moved, "moved", &err));
        const auto missing = doc.bank().tablesNotFound();
        CHECK(contains(missing, "credit checkpoints"));
        CHECK(contains(missing, "teleporters"));
        CHECK(contains(missing, "key/detonator rules"));
        CHECK(contains(missing, "gameplay demos"));
        CHECK(!contains(missing, "climber routes"));  // bank 3: not moved
        CHECK(!doc.bank().creditsLoaded);

        // Unchanged: byte for byte.
        CHECK(doc.rebuild(&err, &notice));
        CHECK(doc.builtRom().bytes() == withoutEndingObjects(moved).bytes());

        // A room edit that would update the credit checkpoints in the original game leaves bank 0 alone here.
        CHECK(moveFirstCredit(doc));
        CHECK(doc.rebuild(&err, &notice));
        CHECK(sameBank(doc.builtRom(), moved, 0));
        CHECK(!sameBank(doc.builtRom(), moved, 3));  // the room itself is written

        // Importing rooms exported from the original game does not write the tables either.
        CHECK(doc.importJson(outDir + "/moved_code_test.json", &err));
        CHECK(doc.rebuild(&err, &notice));
        CHECK(sameBank(doc.builtRom(), moved, 0));
        CHECK(!doc.bank().creditsLoaded);
    }

    // --- a disassembly opened as a project tells where things went: then they are found again ---
    {
        const CreditTable expected = readCreditTable(original);
        std::vector<AsmLabel> labels = {{0, "loc_9500_test", 0x9501}, {0, "loc_FDFF_test", 0xFE00}};
        setLayout(labels);
        Document doc;
        CHECK(doc.open(moved, "moved", &err));
        CHECK(doc.bank().creditsLoaded);
        CHECK(doc.bank().credits == expected);
        CHECK(doc.rebuild(&err, &notice));
        CHECK(doc.builtRom().bytes() == withoutEndingObjects(moved).bytes());
        clearLayout();
    }

    // --- climber route pointers that lead outside the ROM ($0000): not read, no crash ---
    {
        Rom r = original;
        for (int i = 0; i < kRouteCount; ++i) r.write(3, static_cast<u16>(kRoutePtrHi + i), 0x00);
        Document doc;
        CHECK(doc.open(r, "routes", &err));
        CHECK(!doc.bank().routes.loaded);
        CHECK(contains(doc.bank().tablesNotFound(), "climber routes"));
        CHECK(doc.rebuild(&err, &notice));
        CHECK(doc.builtRom().bytes() == withoutEndingObjects(r).bytes());
    }

    // --- the intro room (where the room region ends) moved: refused, with a pointer to the disassembly ---
    {
        Rom r = original;
        const u16 intro = 0xA73E;  // LDA #<tbl_0x01E57F_intro_cutscene_room_data
        CHECK(r.read(0, intro) == 0xA9 && r.read(0, static_cast<u16>(intro + 1)) == 0x6F);
        r.write(0, static_cast<u16>(intro + 1), 0x63);
        r.write(0, static_cast<u16>(intro + 5), 0xC1);
        Document doc;
        err.clear();
        CHECK(!doc.open(r, "intro", &err));
        CHECK(err.find("$C163") != std::string::npos);
        CHECK(err.find("Open disassembly folder") != std::string::npos);
    }

    if (failures == 0) std::printf("OK: a ROM with moved code is only written where it is safe\n");
    return failures == 0 ? 0 : 1;
}
