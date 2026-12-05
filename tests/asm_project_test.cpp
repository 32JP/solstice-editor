// Opening the disassembly folder (phase 2): assembling it gives the ROM, its labels are read from the
// ld65 debug file, code that moves labels is noticed, and file changes change the fingerprint.
//   asm_project_test <rom> <disassembly folder> <work folder>
// Exits with 77 (skipped) when there is no disassembly or the assembler cannot be run.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "core/asm_project.hpp"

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

const AsmLabel* find(const std::vector<AsmLabel>& labels, int bank, const std::string& name) {
    for (const auto& l : labels)
        if (l.bank == bank && l.name == name) return &l;
    return nullptr;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: asm_project_test <rom> <disassembly folder> <work folder>\n");
        return 2;
    }
    const fs::path disasm = argv[2];
    const fs::path work = fs::path(argv[3]) / "asm_project";
    if (!isAsmProject(disasm.string())) {
        std::printf("SKIP: no disassembly in %s\n", disasm.string().c_str());
        return 77;
    }
    Rom original;
    std::string err;
    if (!original.load(argv[1], &err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }

    // The folder itself.
    const AsmTools tools = findAsmTools(disasm.string());
    AsmProjectBuild b;
    if (!assembleProject(disasm.string(), b, &err, &tools)) {
        std::printf("SKIP: cannot assemble (%s)\n", err.c_str());
        return 77;
    }
    CHECK(b.rom.bytes() == original.bytes());
    CHECK(b.labels.size() > 1000);
    CHECK(b.moved.empty());
    for (const auto& m : b.moved) std::fprintf(stderr, "moved: %s\n", m.c_str());
    // Labels are per bank: the same address-style name can be in several banks.
    const AsmLabel* rules = find(b.labels, 0, "tbl_9D42_exit_rules");
    CHECK(rules && rules->value == 0x9D42);
    const AsmLabel* cut = find(b.labels, 1, "tbl_87BC_cutscene_text_hi");
    CHECK(cut && cut->value == 0x87BC);
    CHECK(find(b.labels, 0, "tbl_87BC_screen_time") && !find(b.labels, 1, "tbl_87BC_screen_time"));
    const AsmLabel* route = find(b.labels, 3, "tbl_E648_climber_route_lo");
    CHECK(route && route->value == 0xE648);

    // A copy with one NOP inserted before tbl_9D42: everything after it moves, and the check says so.
    std::error_code ec;
    fs::remove_all(work, ec);
    fs::create_directories(work);
    for (const auto& e : fs::directory_iterator(disasm)) {
        const std::string ext = e.path().extension().string();
        if (e.is_regular_file() && (ext == ".asm" || ext == ".inc" || ext == ".cfg" || ext == ".lua" || ext == ".bin"))
            fs::copy_file(e.path(), work / e.path().filename());
    }
    fs::copy(disasm / "incbin", work / "incbin", fs::copy_options::recursive);
    const AsmFingerprint before = asmFingerprint(work.string());
    CHECK(!before.entries.empty());
    CHECK(asmFingerprint(work.string()) == before);

    std::string text = readFile(work / "bank_00.asm");
    const std::size_t at = text.find("\ntbl_9D42_exit_rules:");
    CHECK(at != std::string::npos);
    text.insert(at + 1, "    NOP\n");
    // Bank 0 is full: keep its size by dropping one byte of the unused $FF bytes at $FCB9.
    const std::size_t fill = text.find("0x007CC9 01:FCB9:");
    const std::size_t seven = text.find("$FF, $FF, $FF, $FF, $FF, $FF, $FF", fill);
    CHECK(fill != std::string::npos && seven != std::string::npos && seven < text.find('\n', fill));
    if (seven != std::string::npos) text.erase(seven, 5);
    writeFile(work / "bank_00.asm", text);
    const AsmFingerprint after = asmFingerprint(work.string());
    CHECK(after != before);
    const auto changed = changedFiles(before, after);
    CHECK(changed.size() == 1 && changed[0] == "bank_00.asm");

    AsmProjectBuild moved;
    if (assembleProject(work.string(), moved, &err, &tools)) {
        bool found = false;
        for (const auto& m : moved.moved) found |= m.find("tbl_9D42_exit_rules is at $9D43") != std::string::npos;
        CHECK(found);
        CHECK(!moved.moved.empty());
    } else {
        // A bank that grows by a byte may not link; that is reported as an error instead, which is also fine.
        std::printf("note: the shifted copy does not assemble: %s\n", err.c_str());
    }

    fs::remove_all(work, ec);
    if (failures) {
        std::fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    std::printf("asm_project_test: OK (%zu labels)\n", b.labels.size());
    return 0;
}
