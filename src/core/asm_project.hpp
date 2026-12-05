#pragma once
// Working with the disassembly folder directly (PLAN.md phase 2): assembling it into the ROM the
// editor opens, its labels, and noticing when its files change.
#include <string>
#include <vector>

#include "core/asm_build.hpp"
#include "core/rom.hpp"

namespace sol {

struct AsmLabel {
    int bank = 0;  // 0-3 (bank_00, bank_01, bank_02, bank_FF)
    std::string name;
    u16 value = 0;
};

struct AsmProjectBuild {
    Rom rom;
    std::vector<AsmLabel> labels;
    // Labels whose name says one address but that are now at another ("bank 0 tbl_9D42_exit_rules
    // is at $9D45"): code was inserted or removed before them, so the editor's fixed addresses for
    // tables there are wrong too.
    std::vector<std::string> moved;
};

// True when `dir` looks like the Solstice disassembly (bank_FF.asm, preparations.lua).
bool isAsmProject(const std::string& dir);

// Assembles a temporary copy of the disassembly in `dir` (the folder itself is not touched), with
// `tools` or the ones findAsmTools(dir) finds.
bool assembleProject(const std::string& dir, AsmProjectBuild& out, std::string* error, const AsmTools* tools = nullptr);

// Labels from an ld65 debug file (only code/data labels; one entry per bank they are defined in).
std::vector<AsmLabel> parseLd65Labels(const std::string& debugInfo);
// The labels named after an address (tbl_9D42..., sub_9CE4..., _off001_BACE_01) that are elsewhere.
std::vector<std::string> movedLabels(const std::vector<AsmLabel>& labels);

// Size and modification time of the disassembly's source files, to notice changes made outside the editor.
struct AsmFingerprint {
    std::vector<std::string> entries;
    bool operator==(const AsmFingerprint& o) const { return entries == o.entries; }
    bool operator!=(const AsmFingerprint& o) const { return entries != o.entries; }
};
AsmFingerprint asmFingerprint(const std::string& dir);
// The files whose entry differs (for messages).
std::vector<std::string> changedFiles(const AsmFingerprint& before, const AsmFingerprint& after);

}  // namespace sol
