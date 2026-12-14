#pragma once
// Assembling the Solstice disassembly the way assemble.bat does (preparations.lua, ca65, ld65),
// in a private copy so the user's folder is never touched.
#include <string>
#include <vector>

#include "core/rom.hpp"

namespace sol {

struct AsmTools {
    std::string lua, ca65, ld65;  // program paths (UTF-8) or names looked up on PATH
};

// Finds lua53/ca65/ld65 next to the disassembly (Windows) or on PATH. Does not check they run.
AsmTools findAsmTools(const std::string& disassemblyDir);

// A temporary copy of the disassembly's sources (.asm, .inc, .cfg, .lua, .bin, incbin/), removed
// when the object is destroyed.
class AsmWorkDir {
public:
    AsmWorkDir() = default;
    ~AsmWorkDir();
    AsmWorkDir(const AsmWorkDir&) = delete;
    AsmWorkDir& operator=(const AsmWorkDir&) = delete;

    // Copies the sources of `disassemblyDir` into `where` (a new temporary folder when empty).
    bool create(const std::string& disassemblyDir, std::string* error, const std::string& where = {});
    const std::string& path() const { return path_; }

    // Writes a file inside the copy.
    bool writeFile(const std::string& name, const std::string& text, std::string* error) const;

    // Assembles the copy into `out` (header + PRG). On failure `error` holds the end of the log.
    // With `debugInfo`, also builds the ld65 debug file (same bytes) and returns its text.
    // EXPANDED_ROM in the copy's bank_val.inc picks the 128 KB or the 256 KB build, as assemble.bat does.
    bool assemble(const AsmTools& tools, Rom& out, std::string* error, std::string* debugInfo = nullptr) const;

private:
    std::string path_;
    bool owned_ = false;
};

// The disassembly files the editor reads and writes.
std::vector<std::string> asmBankFiles();  // bank_00.asm, bank_01.asm, bank_02.asm, bank_FF.asm

// The ROM size switch in bank_val.inc ("EXPANDED_ROM = 1": the 256 KB build with bank_04.asm-bank_07.asm,
// ld65_256k.cfg and header_256k.bin; _misc/documentation/expanded rom.txt). -1 when the line is missing (a
// disassembly from before the switch existed: always 128 KB).
int asmExpandedSwitch(const std::string& bankValText);
// bank_val.inc's text with the switch set to 1 or 0 (unchanged if it has no such line).
std::string setAsmExpandedSwitch(const std::string& bankValText, bool on);

}  // namespace sol
