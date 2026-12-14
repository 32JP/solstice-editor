#pragma once
// The expanded 256 KB ROM (_misc/documentation/expanded rom.txt): the game on mapper 7 with 8 PRG banks instead of 4.
//
// Banks 0-3 stay as they are. Banks 4-7 are free space ($FF) with the $FE00-$FFF9 block and the vectors, which
// every bank needs (AxROM can power up in any bank, and the NMI or a bank switch can happen while it is mapped).
// The expansion is one-way: the editor never shrinks a ROM back to 128 KB.
#include <string>

#include "core/rom.hpp"

namespace sol {

// Where bank 4-7 code and data start and end ($FE00: the block every bank has).
constexpr u16 kExpandedFreeStart = 0x8000;
constexpr u16 kExpandedFreeEnd = 0xFE00;

// Makes a 128 KB ROM 256 KB: the same bytes the disassembly builds with EXPANDED_ROM = 1. Each new bank gets bank
// 3's $FE00-$FFFF (byte $FFF9 is the bank's number, as in every bank), the iNES header says 256 KB. Fails (and
// leaves `rom` alone) when it is already 256 KB or is not a 128 KB ROM.
bool expandRom(Rom& rom, std::string* error);

}  // namespace sol
