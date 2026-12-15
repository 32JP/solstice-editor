#pragma once
// The expanded 256 KB ROM (_misc/documentation/expanded rom.txt): the game on mapper 7 with 8 PRG banks instead of 4.
//
// Banks 0-3 keep their layout. Bank 4 holds the tables that had no room to grow and the routines that read them:
// the key/detonator exit and object rules with the staff piece checks, the teleporter table, the gameplay demos and
// the climber routes. Their old entry points in banks 0 and 3 call bank 4 through the bank switch (one new entry,
// con_bsw_bank_4, and the climber step's entry points at bank 4); the old code there is $FF, and the old tables stay
// as copies nothing reads. The key and credit pictures move from bank 3 to bank 5 (same addresses; bank 2's picture
// loader gets the new bank number), so bank 3 $E5F2-$FDFF (the old climber code, routes and pictures) is a second room
// data region (core/roombank.hpp). Banks 6-7 are free space. Every bank has the $FE00-$FFF9 block and the vectors
// (AxROM can power up in any bank, and the NMI or a bank switch can happen while it is mapped).
//
// The expansion is one-way: the editor never shrinks a ROM back to 128 KB.
#include <string>

#include "core/patches.hpp"
#include "core/rom.hpp"

namespace sol {

// Where bank 4-7 code and data end ($FE00: the block every bank has).
constexpr u16 kExpandedFreeEnd = 0xFE00;

// Bank 4's tables (the disassembly's "bank4_tables" region; addresses of the reference build, core/layout.hpp).
constexpr int kTablesBank = 4;
constexpr u16 kBank4TablesStart = 0x8200, kBank4TablesEnd = 0x8F00;
constexpr u16 kBank4ExitRules = 0x8200, kBank4ExitRulesEnd = 0x8300;
constexpr u16 kBank4ObjectRules = 0x8300, kBank4ObjectRulesEnd = 0x8400;
constexpr u16 kBank4StaffChecks = 0x8400;  // 6 staff pieces: room, exit bit; 5 staff pieces: room
constexpr u16 kBank4StaffChecksEnd = 0x8410;
constexpr u16 kBank4Teleporters = 0x8410, kBank4TeleportersEnd = 0x8510;
constexpr int kBank4TeleporterPairs = 31;  // the lookup steps X by 8: the end mark must be at X < 256
constexpr u16 kBank4DemoRooms = 0x8510, kBank4DemoExits = 0x8517, kBank4DemoPtrLo = 0x851E, kBank4DemoPtrHi = 0x8525;
constexpr u16 kBank4DemoPool = 0x8530, kBank4DemoPoolEnd = 0x8D30;
constexpr u16 kBank4RoutePtrLo = 0x8D30, kBank4RoutePtrHi = 0x8D42;
constexpr u16 kBank4RoutePool = 0x8D54, kBank4RoutePoolEnd = 0x8F00;

// The key and credit pictures ($E6E4-$FDFF; bank 3, bank 5 in the expanded ROM). The loader reads on to $FEF3, into
// the $FE00 block, which is the same in every bank.
constexpr int kPicturesBank = 5;
constexpr u16 kPicturesStart = 0xE6E4, kPicturesEnd = 0xFE00;
// Bank 3 in the expanded ROM: the second room data region (old climber code, routes and pictures).
constexpr u16 kRoomRegion2Start = 0xE5F2, kRoomRegion2End = 0xFE00;

// The code of the expanded ROM: the bank 0/3 call-stubs, bank 2's picture bank, the bank switch entries in all 8
// banks and bank 4's routines (generated from the disassembly by _misc/tools/make_expanded_patch.py). "Original" is a
// 128 KB ROM that was only given banks 4-7.
const CodePatch& expandedCodePatch();
// The first version (2026-12-14): the same without bank 2's picture bank (the pictures were still in bank 3). Only
// used to recognise and upgrade ROMs saved with it.
const CodePatch& expandedCodePatchV1();

// True when the ROM is 256 KB and its tables are in bank 4 and its pictures in bank 5 (the expanded code is there).
bool tablesInBank4(const Rom& rom);

// Makes a 128 KB ROM 256 KB: banks 4-7 as described above, and the ROM's tables (as the editor reads them) copied
// into bank 4. For the original game these are the bytes the disassembly builds with EXPANDED_ROM = 1. Fails (and
// leaves `rom` alone) when the ROM is already 256 KB, is not 128 KB, or its code around the tables is not the
// original game's.
bool expandRom(Rom& rom, std::string* error);

// A 256 KB ROM saved by an earlier editor: banks 4-7 only $FF and the $FE00 block (2026-12-14, first), or the tables
// in bank 4 but the pictures still in bank 3 (expandedCodePatchV1). Does what expandRom() does that it lacks. Fails
// (ROM untouched) when there is nothing to do or it cannot be done.
bool upgradeExpandedRom(Rom& rom, std::string* error);

}  // namespace sol
