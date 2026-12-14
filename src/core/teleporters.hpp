#pragma once
// Teleporters (bank 0 tbl_9564_teleporter_pairs, read by the code at $951F).
//
// The table holds pairs of 4-byte entries (room, X, Y, Z) and ends with $FF. When Shadax uses a
// teleporter block in a room that matches one entry of a pair, he is sent to the OTHER entry:
// its room, at its X/Y/Z (game coordinates). So each pair links two rooms both ways, and the
// entry's X/Y/Z is where you arrive in that entry's room.
//
// The code only compares room IDs (see tests/teleporter_test.cpp, played in the emulator): the first pair
// that has the room decides for every teleporter block in it, so a room can lead to one place only. The
// arrival point needs no teleporter block (one-way).
#include <optional>
#include <string>
#include <vector>

#include "core/layout.hpp"
#include "core/rom.hpp"
#include "core/room.hpp"

namespace sol {

struct TeleportTarget {
    u8 room = 0;
    u8 x = 0, y = 0, z = 0;  // arrival position in `room` (game coordinates)
};

constexpr RomAddr kTeleporterTable{0, 0x9564};

constexpr RomEnd kTeleporterTableEnd{0, 0x957D};  // exclusive; code follows (3 pairs and the final $FF)
constexpr std::size_t kMaxTeleporterEntries = 6;   // the original game's table
// Where the table is in `rom` and how many entries fit: bank 0 (6), or bank 4 in the expanded ROM
// (core/expand.hpp: 31 pairs, tbl_8410_teleporter_pairs).
struct TeleporterSite {
    int bank = 0;
    u16 table = 0, end = 0;
    std::size_t capacity = kMaxTeleporterEntries;
};
TeleporterSite teleporterSite(const Rom& rom);

struct TeleporterEntry {
    u8 room = 0, x = 0, y = 0, z = 0;
    bool operator==(const TeleporterEntry& o) const { return room == o.room && x == o.x && y == o.y && z == o.z; }
};

struct Teleporters {
    bool loaded = false;                   // false: unknown code or table, never written (entries are still shown)
    std::vector<TeleporterEntry> entries;  // pairs = 0/1, 2/3, ...
    std::size_t capacity = kMaxTeleporterEntries;  // entries that fit in the ROM it was read from
    bool operator==(const Teleporters& o) const { return loaded == o.loaded && entries == o.entries; }
};
Teleporters readTeleporters(const Rom& rom);
bool writeTeleporters(Rom& rom, const Teleporters& t, std::string* error);  // unused space becomes $FF
std::vector<TeleporterEntry> readTeleporterTable(const Rom& rom);  // entries in order (pairs = 0/1, 2/3, ...)

// Where a teleporter in `room` sends Shadax (first matching pair, as the game searches).
std::optional<TeleportTarget> teleporterDestination(const std::vector<TeleporterEntry>& t, int room);

struct RoomBank;
bool isTeleporter(const SpecialBlock& b);
int teleporterCount(const Room& r);
// Room IDs with a teleporter block (one ID for rooms that share their data).
std::vector<int> teleporterRooms(const RoomBank& bank);
// Pair (0-2) that has room `id` or an ID sharing its data; -1 = none.
int teleporterPairOf(const RoomBank& bank, const Teleporters& t, int id);
// The table entry for a teleporter block: where Shadax stands on it.
TeleporterEntry teleporterEntryFor(int room, const SpecialBlock& b);
// Adds a pair. Both rooms need a teleporter block and must not be in the table yet.
bool linkTeleporters(const RoomBank& bank, Teleporters& t, int a, int b, std::string* error);
void removeTeleporterPair(Teleporters& t, int pair);
void removeTeleporterPairsOf(const RoomBank& bank, Teleporters& t, int id);
// Entries follow the teleporter block of their room. Entries that already point at its cell stay as they
// are (the original room $C3 is 2 pixels off), and so do those of rooms without a teleporter block.
int syncTeleporterTable(const RoomBank& bank, Teleporters& t);

// Places in room `id` where teleporters of other rooms put Shadax. Only those in use: the other room has a
// teleporter block and its first pair is this one.
struct TeleporterArrival {
    int entry = 0;         // in Teleporters::entries
    int from = 0;          // room he comes from
    bool movable = false;  // the room has no teleporter block (one-way): the entry can be anywhere
};
std::vector<TeleporterArrival> teleporterArrivals(const RoomBank& bank, const Teleporters& t, int id);
// The room's teleporter leads to a room whose teleporter (if any) does not lead back.
bool teleporterOneWay(const RoomBank& bank, const Teleporters& t, int id);

// What Shadax would be inside of at an arrival point. The game's sizes, measured in the emulator: he is 24
// units tall ($17 at $8E4A: 3 block levels) and 8 wide against blocks (16 wide, 8 tall), 14 against objects.
constexpr int kShadaxHeight = 24;
constexpr u8 kMaxArrivalZ = 7;  // block levels; from game Z $46 he leaves through a ceiling exit ($9844)
int objectHeight(const Rom& rom, u8 id);  // game units (tbl_9CA3_object_height)
// Number of blocks and objects; `what` describes the first.
int arrivalConflicts(const Rom& rom, const Room& r, const TeleporterEntry& e, std::string* what = nullptr);
// The same over all arrivals in a room.
int arrivalConflicts(const Rom& rom, const RoomBank& bank, int id, std::string* what = nullptr);

// Objects inside blocks or special blocks: the number of (object, block) pairs whose boxes overlap,
// with the same sizes (a block is 16 wide and 8 tall, an object objectHeight() tall and as wide as
// Shadax). Objects stand on half-block steps, so one halfway between two blocks touches both.
// Blocks above kMaxBlockZ (no collision) and triggered detonators (they follow their detonator) are
// left out. `what` describes the first, e.g. "object 1 and block 3".
int objectBlockOverlaps(const Rom& rom, const Room& r, std::string* what = nullptr);

}  // namespace sol
