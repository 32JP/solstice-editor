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
#include "core/object_edits.hpp"
#include "core/texts.hpp"
#include "core/teleporters.hpp"
#include "core/room.hpp"

namespace sol {

struct RoomBankLayout {
    static constexpr u16 kPtrLo = 0x8000;        // tbl_out_0x018010_room_data_lo
    static constexpr u16 kPtrHi = 0x80FD;        // tbl_out_0x01810D_room_data_hi
    static constexpr int kRoomCount = 0xFD;      // room IDs $00-$FC
    static constexpr u16 kRegionStart = 0x8388;  // first room
    static constexpr u16 kRegionEnd = 0xE5F2;    // the climber route step's code starts here
    static constexpr u16 kOriginalIntro = 0xE56F, kOriginalEnding = 0xE588;  // the two cut-scene rooms in the original
    static constexpr std::size_t capacity() { return kRegionEnd - kRegionStart; }  // the first region
};

// The two cut-scene rooms are edited like rooms, with IDs of their own. They are not in the pointer tables: bank 0
// sub_A73E_load_intro_room and sub_A749_load_ending_room have their addresses as operands, which the editor rewrites
// when they move. In the game $FD is no room, and an exit to $FE starts the ending. The game draws them with the
// palette of GameExtras::introPal, not their own, and puts its own sprites in them.
constexpr int kIntroRoom = 0xFD, kEndingRoom = 0xFE;
constexpr int kRoomSlots = RoomBankLayout::kRoomCount + 2;  // the room IDs and the two above
constexpr bool isCutsceneRoom(int id) { return id == kIntroRoom || id == kEndingRoom; }
std::string roomName(int id);  // "Room $0E", "Intro", "Ending"

// Where bank 0 has the cut-scene rooms' addresses: the LDA #lo of each loader (LDA #lo, STA $16, LDA #hi, STA $17,
// JMP), intro first. They are looked for, because other code may have moved them.
struct CutsceneLoaders {
    bool found = false;
    std::array<u16, 2> code{};  // address of the LDA #lo; the #hi operand is 4 bytes after the #lo one
    std::array<u16, 2> room{};  // the rooms' addresses in bank 3
};
CutsceneLoaders cutsceneLoaders(const Rom& rom);
// Address of a room's data in bank 3 (0 = none).
u16 roomDataAddress(const Rom& rom, int id);

// The address ranges room data can be in: the region above, and in the expanded ROM also bank 3 $E5F2-$FDFF, freed by
// moving the climber code and routes to bank 4 and the key/credit pictures to bank 5 (core/expand.hpp).
struct RoomRegion {
    u16 start = 0, end = 0;
    std::size_t size() const { return static_cast<std::size_t>(end - start); }
};
std::vector<RoomRegion> roomRegions(const Rom& rom);
std::size_t roomDataCapacity(const Rom& rom);  // all regions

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
    std::array<int, kRoomSlots> idToRoom{};  // by room ID, then the intro and the ending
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
    // Spike ball ranges, what hats and potions are, climber graphics. "Clear all" leaves them alone too.
    ObjectEdits objectEdits;
    // Room data space of the ROM it was read from (roomDataCapacity()).
    std::size_t capacity = RoomBankLayout::capacity();

    Room& room(int id) { return rooms[static_cast<std::size_t>(idToRoom[static_cast<std::size_t>(id)])]; }
    const Room& room(int id) const {
        return rooms[static_cast<std::size_t>(idToRoom[static_cast<std::size_t>(id)])];
    }
    // IDs that share the same room body as `id` (including itself). The cut-scene rooms never share one.
    std::vector<int> aliasesOf(int id) const;

    // The game tables found in a ROM but not read or written because the code using them is not where the
    // original game has it ("credit checkpoints", ...). Empty for the original game and for a disassembly
    // opened as a project (its labels say where everything went).
    std::vector<std::string> tablesNotFound() const;

    // Drops unreferenced raw chunks (reclaims their bytes on the next encode).
    std::size_t dropRawChunks();

    // Removes the objects of the cut-scene rooms and returns how many there were: the game never shows them (the
    // original ending has three, left over from room $E2).
    int dropCutsceneObjects();

    // Starts over: every room ID gets its own empty placeholder room, and the routes, exit/object
    // rules, staff piece checks, gameplay demos and teleporter pairs are cleared (the cut-scene rooms are kept).
    void clearAll();

    // Bytes needed by the current contents, and the capacity of the region.
    std::size_t usedBytes() const;
};

// Empty 3x3 placeholder room.
Room blankRoom();

bool decodeRoomBank(const Rom& rom, RoomBank& out, std::string* error);

// Packs rooms into the ROM in layout order and rewrites the pointer tables. Each piece goes into the first region with
// room for it (so a ROM that fits the first region packs as before); unused space is filled with $FF. Fails when a
// piece fits nowhere, which can happen with less than usedBytes() == capacity when pieces do not fill the regions.
bool encodeRoomBank(const RoomBank& bank, Rom& rom, std::string* error);

// Whether encodeRoomBank() finds a place for every piece of room data (the other tables are not checked).
bool roomDataFits(const RoomBank& bank, const Rom& rom, std::string* error = nullptr);

}  // namespace sol
