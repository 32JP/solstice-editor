#pragma once
// Writes what the editor changes in the ROM back into the disassembly (bank_*.asm).
//
// Each piece the editor owns is a "region": a byte range of one bank. The first export finds the
// region in the .asm file by the listing prefix's file offset (e.g. "0x018398"), replaces those
// lines with generated plain asm and wraps them in marker comments:
//     ; @soledit begin room_data
//     ...
//     ; @soledit end room_data
// Later exports replace what is between the markers, so labels elsewhere can be renamed freely.
// A region's text must hold exactly the region's byte count, otherwise nothing is written.
#include <string>
#include <vector>

#include "core/asm_build.hpp"
#include "core/rom.hpp"

namespace sol {

struct AsmRegionInfo {
    std::string name;   // marker name, e.g. "room_data"
    std::string file;   // e.g. "bank_FF.asm"
    int bank = 0;
    u16 start = 0;      // CPU address
    u16 end = 0;        // exclusive
};

// The regions written by exportToDisassembly, in file order.
std::vector<AsmRegionInfo> asmExportRegions();

struct AsmExportResult {
    std::vector<std::string> changedFiles;  // file names (inside the folder) that were rewritten
    std::vector<std::string> log;           // one line per region
};

// Makes the disassembly in `dir` assemble to exactly `rom`:
//  1. assembles the disassembly as it is (in a temporary copy) to see what it holds now;
//  2. regenerates the editor-owned regions (room data and pointers, climber routes) from `rom`;
//  3. edits, in place, every other listing line whose bytes differ (data values and instruction
//     operands; comments and labels are kept);
//  4. assembles the result and checks it equals `rom`.
// Files are written only when all of that succeeded, and only files whose text changed. With
// dryRun nothing is written. `tools` defaults to findAsmTools(dir).
bool exportToDisassembly(const Rom& rom, const std::string& dir, AsmExportResult* result, std::string* error,
                         bool dryRun = false, const AsmTools* tools = nullptr);

// Whether the disassembly in `dir` can build the editor's 256 KB ROM: it has the EXPANDED_ROM switch, bank 4's
// tables and the second room data region (_misc/documentation/expanded rom.txt). Otherwise `why` says what is
// missing. Only file contents are checked; nothing is assembled.
bool asmSupportsExpandedRom(const std::string& dir, std::string* why);

// --- Lower-level helpers (used by the tests) ---

// Number of bytes a line of asm assembles to (after the listing prefix is removed). Labels found
// on the line are appended to `labels`. Returns -1 (and sets `error`) for lines it cannot size,
// such as instructions.
int asmLineByteCount(const std::string& line, std::vector<std::string>* labels, std::string* error);

// If `line` starts with a BZK listing prefix ("- D 0 - I - 0x018398 06:8388: 27 ..."), returns the
// file offset in it and stores the rest of the line (the asm) in `body`; otherwise returns -1.
long asmListingOffset(const std::string& line, std::string* body);

}  // namespace sol
