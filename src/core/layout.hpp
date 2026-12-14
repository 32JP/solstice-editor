#pragma once
// Where the original game's addresses are in the ROM being edited (PLAN.md phase 2).
//
// The editor knows its tables and patch sites by their address in the original game ($9D42 for the exit
// rules, ...). A disassembly whose code was changed by hand can have moved them. Its labels are named after
// their original address (tbl_9D42_exit_rules, loc_880A_start_room, _off001_BACE_01_demo_room_0A), so the assembler's
// labels tell where each part of the original game went: an original address is moved by the same amount as
// the nearest address-named label at or before it, in the same bank. Banks 4-7 of the expanded ROM work the same
// way: their "original" addresses are those of the reference build (tbl_8200_exit_rules ...; core/expand.hpp).
//
// The map is one per process: the editor has one ROM open. Without one (a .nes file, the tests) every
// address is where it was in the original game.
#include <string>
#include <vector>

#include "core/rom.hpp"

namespace sol {

struct AsmLabel {
    int bank = 0;  // 0-3 (bank_00, bank_01, bank_02, bank_FF), 4-7 in the expanded ROM (bank_04-bank_07)
    std::string name;
    u16 value = 0;
};

// The address in a label's name: "tbl_9D42_exit_rules" -> $9D42, "_off001_BACE_01_demo_room_0A" -> $BACE; -1 if none.
long addressInName(const std::string& name);

// Use the labels of an assembled disassembly from now on (an empty list: original addresses).
void setLayout(const std::vector<AsmLabel>& labels);
inline void clearLayout() { setLayout({}); }
// True when some address-named label is not at its original address.
bool layoutMoved();

// Where `original` (an address of the original game in `bank`) is now.
u16 addrOf(int bank, u16 original);
// The addresses looked up so far that are not labels themselves and lie between two labels whose
// distance changed ("bank 0 $9CA2"): code was added or removed around them, so where they are now is
// a guess. The editor must not write there.
std::vector<std::string> uncertainAddresses();
// The other way: the original game's address of what is at `now` (for addresses read from the ROM that
// the editor keeps, so that its data does not depend on where code is).
u16 originalOf(int bank, u16 now);
// addrOf() for an address whose bytes the caller compares with the original game's before using it
// (code checks, game-fix sites): never counted as uncertain.
u16 addrOfVerified(int bank, u16 original);
// The same for the end of a range (exclusive): it follows the range's last byte, not what comes after it.
inline u16 endOf(int bank, u16 originalEnd) { return static_cast<u16>(addrOf(bank, static_cast<u16>(originalEnd - 1)) + 1); }

// An address of the original game, used as the address where it is now.
struct RomAddr {
    int bank;
    u16 original;
    operator u16() const { return addrOf(bank, original); }  // NOLINT: used like the plain address it replaces
};
// The end (exclusive) of a range of the original game.
struct RomEnd {
    int bank;
    u16 original;
    operator u16() const { return endOf(bank, original); }  // NOLINT
};

inline u8 lo(u16 a) { return static_cast<u8>(a & 0xFF); }
inline u8 hi(u16 a) { return static_cast<u8>(a >> 8); }

}  // namespace sol
