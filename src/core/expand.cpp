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

const CodePatch& expandedCodePatchV1() {
    static const CodePatch p = [] {
        CodePatch c = expandedCodePatch();
        c.id = "expanded-v1";
        c.edits.erase(std::remove_if(c.edits.begin(), c.edits.end(), [](const PatchEdit& e) { return e.bank == 2 && e.addr < 0xFE00; }),
                      c.edits.end());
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

bool allFF(const Rom& rom, int bank, u16 from, u16 to) {
    for (unsigned a = from; a < to; ++a)
        if (rom.read(bank, static_cast<u16>(a)) != 0xFF) return false;
    return true;
}

// The pictures to bank 5 (where it is $FF), and bank 3's second room region emptied: the old routes and pictures.
bool movePictures(Rom& rom, std::string* error) {
    if (!allFF(rom, kPicturesBank, kPicturesStart, kPicturesEnd)) {
        if (error) *error = "bank 5 is not empty where the key and credit pictures go";
        return false;
    }
    for (unsigned a = kPicturesStart; a < kPicturesEnd; ++a)
        rom.write(kPicturesBank, static_cast<u16>(a), rom.read(Rom::kRoomBank, static_cast<u16>(a)));
    for (unsigned a = kRoomRegion2Start; a < kRoomRegion2End; ++a) rom.write(Rom::kRoomBank, static_cast<u16>(a), 0xFF);
    return true;
}

// Applies the code, writes the tables into bank 4 (its table space must be $FF) and moves the pictures.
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
    if (!applyPatch(rom, expandedCodePatch(), error) || !movePictures(rom, error)) return false;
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

bool upgradeExpandedRom(Rom& rom, std::string* error) {
    if (!rom.expanded() || tablesInBank4(rom)) {
        if (error) *error = rom.expanded() ? "the ROM is already the current expanded ROM" : "not a 256 KB ROM";
        return false;
    }
    Rom up = rom;
    if (patchState(rom, expandedCodePatchV1()) == PatchState::Applied) {
        // Tables in bank 4 already: the pictures (and bank 2's bank number for them). The rooms are all in the first
        // region in such a ROM, so the second one is free.
        if (!movePictures(up, error)) return false;
        for (const auto& e : expandedCodePatch().edits)
            if (e.bank == 2 && e.addr < 0xFE00)
                for (std::size_t k = 0; k < e.patched.size(); ++k) up.write(2, static_cast<u16>(e.addr + k), e.patched[k]);
        if (!tablesInBank4(up)) {
            if (error) *error = "bank 2's picture loader is not the original game's";
            return false;
        }
    } else {
        Tables t;
        if (!readTables(rom, t, error) || !moveTables(up, t, error)) return false;
    }
    rom = std::move(up);
    return true;
}

}  // namespace sol
