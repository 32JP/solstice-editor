#pragma once
// Credit checkpoints (bank 0 tbl_9674_credit_checkpoints): where Shadax restarts after using credit N.
// 8 entries x (room ID, X, Y, Z). X/Y are the credit object's game coordinates; Z is the
// respawn height: $18 on the floor, $18 + 8 * (z + 1) on top of a block at level z.
#include <array>
#include <string>
#include <vector>

#include "core/layout.hpp"
#include "core/rom.hpp"

namespace sol {

struct RoomBank;
struct Room;

struct CreditCheckpoint {
    u8 room = 0, x = 0, y = 0, z = 0;
    bool operator==(const CreditCheckpoint& o) const { return room == o.room && x == o.x && y == o.y && z == o.z; }
    bool operator!=(const CreditCheckpoint& o) const { return !(*this == o); }
};

constexpr int kCreditCount = 8;
constexpr RomAddr kCreditTableAddr{0, 0x9674};
constexpr u8 kFirstCreditId = 0xEB;
using CreditTable = std::array<CreditCheckpoint, kCreditCount>;

CreditTable readCreditTable(const Rom& rom);
void writeCreditTable(Rom& rom, const CreditTable& table);
// True when the code that reads the table ($95E6-$95FB, LDA tbl_9674_credit_checkpoints + n,X) uses it
// where the editor expects it. False for a ROM whose code moved (a hack opened without its disassembly):
// then the table is neither read nor written.
bool creditTableFound(const Rom& rom);

struct CreditPlacement {
    int credit;  // 0-7
    int room;    // room ID
    int sprite;  // index in the room's object list
};
// Every credit object placed in the rooms (one entry per room body; shared IDs report the first).
std::vector<CreditPlacement> findCredits(const RoomBank& bank);

// Updates bank.credits to match the placed credit objects. Credits that are not placed, or placed
// more than once, are left unchanged. Returns the number of entries changed.
int syncCreditTable(RoomBank& bank);
CreditCheckpoint checkpointFor(const RoomBank& bank, int room, int sprite);
// Level of the highest block top under an object at `xy` below object level `level`
// (block z + 1; 0 = the floor). Block cells are 2 nibbles wide, so an object on an odd
// nibble stands across two cells.
int supportLevelBelow(const Room& r, u8 xy, int level);

}  // namespace sol
