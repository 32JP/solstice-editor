#include "core/expand.hpp"

#include <algorithm>

#include "core/climber_routes.hpp"
#include "core/demos.hpp"
#include "core/teleporters.hpp"
#include "core/triggers.hpp"

namespace sol {

const CodePatch& expandedCodePatch() {
    static const CodePatch p = [] {
        CodePatch c;
        c.id = "expanded";
        c.title = "Expanded ROM: tables in bank 4";
        c.description = "The key/detonator rules, teleporters, gameplay demos and climber routes and the routines that "
                        "read them are in bank 4 (_misc/documentation/expanded rom.txt).";
        c.edits = {
#include "core/expanded_patch.inc"
        };
        return c;
    }();
    return p;
}

bool tablesInBank4(const Rom& rom) { return rom.expanded() && patchState(rom, expandedCodePatch()) == PatchState::Applied; }

namespace {

struct Tables {
    TriggerTables triggers;
    Teleporters teleporters;
    Demos demos;
    ClimberRoutes routes;
};

// The tables where the ROM has them now; false when the code around one of them is not the original game's.
bool readTables(const Rom& rom, Tables& t, std::string* error) {
    t.triggers = readTriggerTables(rom);
    t.teleporters = readTeleporters(rom);
    t.demos = readDemos(rom);
    t.routes = readClimberRoutes(rom);
    if (t.triggers.loaded && t.teleporters.loaded && t.demos.loaded && t.routes.loaded) return true;
    if (error)
        *error = std::string("the game code around the ") +
                 (!t.triggers.loaded ? "key/detonator rules" : !t.teleporters.loaded ? "teleporter table" : !t.demos.loaded ? "gameplay demos" : "climber routes") +
                 " is not the original game's, so the tables cannot be moved to bank 4";
    return false;
}

// Applies the code and writes the tables into bank 4 (its table space must be $FF).
bool moveTables(Rom& rom, const Tables& t, std::string* error) {
    if (patchState(rom, expandedCodePatch()) != PatchState::NotApplied) {
        if (error) *error = "banks 4-7 are not empty: the ROM already has other code there";
        return false;
    }
    for (unsigned a = kBank4TablesStart; a < kBank4TablesEnd; ++a)
        if (rom.read(kTablesBank, static_cast<u16>(a)) != 0xFF) {
            if (error) *error = "bank 4's table space is not empty";
            return false;
        }
    if (!applyPatch(rom, expandedCodePatch(), error)) return false;
    return writeTriggerTables(rom, t.triggers, error) && writeTeleporters(rom, t.teleporters, error) &&
           writeDemos(rom, t.demos, error) && writeClimberRoutes(rom, t.routes, error);
}

}  // namespace

bool expandRom(Rom& rom, std::string* error) {
    if (rom.expanded()) {
        if (error) *error = "the ROM is already 256 KB";
        return false;
    }
    if (rom.bytes().size() != Rom::kHeaderSize + Rom::kBankCount * Rom::kBankSize) {
        if (error) *error = "not a 128 KB ROM";
        return false;
    }
    Tables t;
    if (!readTables(rom, t, error)) return false;
    Rom big = rom;
    std::vector<u8>& d = big.bytes();
    d.resize(Rom::kHeaderSize + Rom::kExpandedBankCount * Rom::kBankSize, 0xFF);
    d[4] = static_cast<u8>(Rom::kExpandedBankCount * Rom::kBankSize / 0x4000);
    const std::size_t shared = kExpandedFreeEnd - 0x8000u, sharedSize = Rom::kBankSize - shared;
    const auto block = d.begin() + static_cast<long>(Rom::kHeaderSize + Rom::kRoomBank * Rom::kBankSize + shared);
    for (int b = Rom::kBankCount; b < Rom::kExpandedBankCount; ++b) {
        const std::size_t at = Rom::kHeaderSize + static_cast<std::size_t>(b) * Rom::kBankSize + shared;
        std::copy(block, block + static_cast<long>(sharedSize), d.begin() + static_cast<long>(at));
        d[at + (0xFFF9 - kExpandedFreeEnd)] = static_cast<u8>(b);  // each bank's own number, as in banks 0-3
    }
    if (!moveTables(big, t, error)) return false;
    rom = std::move(big);
    return true;
}

bool moveTablesToBank4(Rom& rom, std::string* error) {
    if (!rom.expanded() || tablesInBank4(rom)) {
        if (error) *error = rom.expanded() ? "the tables are in bank 4 already" : "not a 256 KB ROM";
        return false;
    }
    Tables t;
    if (!readTables(rom, t, error)) return false;
    Rom moved = rom;
    if (!moveTables(moved, t, error)) return false;
    rom = std::move(moved);
    return true;
}

}  // namespace sol
