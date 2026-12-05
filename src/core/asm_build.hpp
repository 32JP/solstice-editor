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
    bool assemble(const AsmTools& tools, Rom& out, std::string* error, std::string* debugInfo = nullptr) const;

private:
    std::string path_;
    bool owned_ = false;
};

// The disassembly files the editor reads and writes.
std::vector<std::string> asmBankFiles();  // bank_00.asm, bank_01.asm, bank_02.asm, bank_FF.asm

}  // namespace sol
