#pragma once
// The whole room-data region of PRG bank 3 ("bank_FF"): pointer tables + packed rooms.
#include <array>
#include <string>
#include <variant>
#include <vector>

#include "core/climber_routes.hpp"
#include "core/triggers.hpp"
#include "core/credits.hpp"
#include "core/demos.hpp"
#include "core/extras.hpp"
#include "core/texts.hpp"
#include "core/teleporters.hpp"
#include "core/room.hpp"

namespace sol {

struct RoomBankLayout {
    static constexpr u16 kPtrLo = 0x8000;        // tbl_out_0x018010_room_data_lo
    static constexpr u16 kPtrHi = 0x80FD;        // tbl_out_0x01810D_room_data_hi
    static constexpr int kRoomCount = 0xFD;      // room IDs $00-$FC
    static constexpr u16 kRegionStart = 0x8388;  // first room
    static constexpr u16 kRegionEnd = 0xE56F;    // intro cut-scene room data starts here (fixed address)
    static constexpr std::size_t capacity() { return kRegionEnd - kRegionStart; }
};

// A piece of the packed region, in address order.
struct RawChunk {
    std::vector<u8> bytes;  // unreferenced data (unused room / garbage) kept for byte-exact output
    u16 originalAddr = 0;
};
struct RoomChunk {
    int roomIndex = 0;  // index into RoomBank::rooms
};
using Chunk = std::variant<RoomChunk, RawChunk>;

struct RoomBank {
    // Unique room bodies. Several IDs may share one (room $A2 aliases room $00 in the original).
    std::vector<Room> rooms;
    std::array<int, RoomBankLayout::kRoomCount> idToRoom{};
    std::vector<Chunk> layout;
    // Credit checkpoint table (bank 0 tbl_9674_credit_checkpoints), kept with the rooms because it follows them.
    CreditTable credits{};
    bool creditsLoaded = false;  // false: the code using the table was not found (it moved), never written
    // Wall-climber waypoint routes (bank 3, right after the room data region).
    ClimberRoutes routes;
    // Exits/objects hidden by keys, detonators and staff pieces (bank 0 tables and check operands).
    TriggerTables triggers;
    // Title-screen gameplay demos (bank 0).
    Demos demos;
    // Teleporter pairs (bank 0).
    Teleporters teleporters;
    // In-game text and its palettes (banks 0-2). Not room data: "clear all" leaves it alone.
    GameTexts texts;
    GameExtras extras;

    Room& room(int id) { return rooms[static_cast<std::size_t>(idToRoom[static_cast<std::size_t>(id)])]; }
    const Room& room(int id) const {
        return rooms[static_cast<std::size_t>(idToRoom[static_cast<std::size_t>(id)])];
    }
    // IDs that share the same room body as `id` (including itself).
    std::vector<int> aliasesOf(int id) const;

    // The game tables found in a ROM but not read or written because the code using them is not where the
    // original game has it ("credit checkpoints", ...). Empty for the original game and for a disassembly
    // opened as a project (its labels say where everything went).
    std::vector<std::string> tablesNotFound() const;

    // Drops unreferenced raw chunks (reclaims their bytes on the next encode).
    std::size_t dropRawChunks();

    // Starts over: every room ID gets its own empty placeholder room, and the routes, exit/object
    // rules, staff piece checks, gameplay demos and teleporter pairs are cleared (cut-scene rooms are not part of this).
    void clearAll();

    // Bytes needed by the current contents, and the capacity of the region.
    std::size_t usedBytes() const;
};

// Empty 3x3 placeholder room.
Room blankRoom();

bool decodeRoomBank(const Rom& rom, RoomBank& out, std::string* error);

// Packs rooms into the ROM in layout order and rewrites the pointer tables.
// Unused space at the end of the region is filled with $FF.
bool encodeRoomBank(const RoomBank& bank, Rom& rom, std::string* error);

}  // namespace sol
