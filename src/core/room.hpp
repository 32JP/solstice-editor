#pragma once
// Solstice room data model + binary codec.
// Format reference: _misc/documentation/room data.txt (verified byte-exact against the ROM).
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/rom.hpp"

namespace sol {

// One placed object/enemy/item (5 bytes).
struct Sprite {
    u8 id = 0;        // object ID (con_obj_id_* in bank_val.inc)
    u8 xy = 0;        // hi nibble / lo nibble, half-block steps
    u8 dirZ = 0;      // direction (hi nibble) | Z (lo nibble), half-block steps
    std::array<u8, 2> palette{};  // second is normally $0F
};

// Exit sides, in the order their data is stored in the room.
enum class ExitSide : u8 { Hole, Ceiling, NW, NE, SE, SW };
constexpr int kExitSideCount = 6;
// Bit in the exit mask byte for each side.
constexpr u8 exitBit(ExitSide s) {
    switch (s) {
        case ExitSide::Hole: return 0x20;
        case ExitSide::Ceiling: return 0x10;
        case ExitSide::NW: return 0x08;
        case ExitSide::NE: return 0x04;
        case ExitSide::SE: return 0x02;
        case ExitSide::SW: return 0x01;
    }
    return 0;
}
const char* exitSideName(ExitSide s);

struct Exit {
    bool present = false;
    u8 position = 0;     // side exits: (Z << 3) | offset along the wall; hole/ceiling: normally 0
    u8 destination = 0;  // destination room ID
};

// 12 tile indices for a 4x3 block, row-major (top row first).
using BlockTiles = std::array<u8, 12>;

struct NormalBlock {
    u8 graphics = 0;
    u8 xy = 0;       // hi nibble / lo nibble, whole-block steps
    u8 z = 0;
    u8 tileMode = 0x80;  // bit 7 set => tiles assigned automatically; other bits preserved
    BlockTiles tiles{};  // only meaningful (and encoded) when manual
    bool isAuto() const { return (tileMode & 0x80) != 0; }
};

enum : u8 {
    kSpecialEscalatorSE = 0,
    kSpecialEscalatorSW = 1,
    kSpecialEscalatorNW = 2,
    kSpecialEscalatorNE = 3,
    kSpecialDisappearing = 4,
    kSpecialAppearing = 5,
    kSpecialSpikes = 6,
    kSpecialTeleporter = 7,
};

// Type bit 6, "object priority": the room loader keeps the full type in $1C and the behaviour in
// $07 = type & $BF; with the bit set it skips STA $0380,Y (bank 0 $AB37 / $A9BF / $AB7A), so the
// block's tiles never cover objects and objects are drawn over it. Only for escalators, large
// spikes and teleporters: the per-frame scan compares the whole type byte with $04 / $05, so a
// disappearing or appearing block with the bit is not recognised (and a $44 block is read as 16
// bytes instead of 40, which breaks the blocks after it).
constexpr u8 kSpecialObjectPriority = 0x40;
inline bool specialAllowsObjectPriority(u8 type) {
    const u8 t = static_cast<u8>(type & ~kSpecialObjectPriority);
    return t <= kSpecialEscalatorNE || t == kSpecialSpikes || t == kSpecialTeleporter;
}

struct SpecialBlock {
    u8 graphics = 0;
    u8 xy = 0;
    u8 z = 0;
    u8 type = 0;          // low 3 bits = behaviour; bit 6 = object priority (kSpecialObjectPriority)
    BlockTiles tiles{};   // for disappearing blocks: tiles AFTER touching
    // Disappearing only: object depth of each AFTER tile, stored into the depth map at $05D4 when
    // the block disappears (bank 3 sub_8304_write_block_depths). An object is drawn over a tile when its depth is at
    // least the tile's: $00 = objects always over it, $FF = always behind. The game's design helper
    // fills in the depth of what is behind the block (bank 0 $A87C-$A882), as the originals have.
    BlockTiles priority{};
    BlockTiles before{};    // disappearing only: tiles BEFORE touching
    // Editor metadata (never written to the ROM): keep the tile numbers as entered instead of
    // letting the editor take them from the game's own tile builder.
    bool lockTiles = false;
    // Disappearing only, "object priority after touching": priority is kept all $00 (objects are
    // drawn over the tiles the block leaves behind) instead of the game's depths. Read from the data
    // as "all 12 bytes are $00".
    bool objectsOverAfter = false;
    // The game compares the full byte against 4, so only exactly $04 carries the extra 24 bytes.
    bool hasExtraTiles() const { return type == kSpecialDisappearing; }
};

struct Room {
    std::array<u8, 3> palette{};
    u8 size = 0;  // index into tbl_C12C (00 = 7x7 ... 18 = 3x3)
    std::vector<Sprite> sprites;  // max 3 in the original
    u8 nwWallPattern = 0;
    u8 neWallPattern = 0;
    u8 nwWallGraphics = 0;  // bit 7 = no decoration overlay
    u8 neWallGraphics = 0;
    u8 secondaryFloor = 0;  // bit 7 = interacts with player, low bits = graphics
    u8 primaryFloor = 0;
    std::array<u8, 7> secondaryRows{};  // bitmask per X row, 1 = secondary
    u8 exitMaskExtra = 0;  // bits 6-7 of the exit byte (unused in original; preserved)
    std::array<Exit, kExitSideCount> exits{};
    std::vector<NormalBlock> blocks;   // draw order = list order
    std::vector<SpecialBlock> specials;

    u8 exitMask() const;
    std::size_t encodedSize() const;
};

bool operator==(const Sprite& a, const Sprite& b);
bool operator==(const Exit& a, const Exit& b);
bool operator==(const NormalBlock& a, const NormalBlock& b);
bool operator==(const SpecialBlock& a, const SpecialBlock& b);
bool operator==(const Room& a, const Room& b);
inline bool operator!=(const Room& a, const Room& b) { return !(a == b); }

// Room size table from bank_00 ("room sizes table", tbl_C12C): X and Y extents in blocks.
struct RoomDims {
    int x, y;
};
RoomDims roomDims(u8 size);
constexpr int kRoomSizeCount = 0x19;

// --- What the game can use at a given room size (measured with the game's own renderer) ---
constexpr int kMaxBlockZ = 6;      // higher blocks have no collision; at 6 Shadax cannot get on top
constexpr int kMaxSpecialZ = 5;    // higher special blocks act as plain solid blocks
constexpr int kMaxExitZ = 6;       // Shadax cannot reach higher exits
constexpr int kVisualBlockZ = 64;  // Z $40+: drawn 64 lower (the row wraps), collision read past tbl_B698_level_bits; used in room $C0
// Largest "along" offset of a side exit: exits are 3 blocks wide.
int exitAlongMax(u8 size, ExitSide side);
// Wall pattern bits (from bit 7 down) that are on screen.
int wallBitCount(u8 size, bool ne);
// Secondary floor bits (`col` counts from bit 7) inside the room and not at its edge: the game
// cannot draw secondary tiles at the edges without glitches.
bool floorBitEditable(u8 size, int row, int col);
u8 floorRowMask(u8 size, int row);  // the editable bits of a row
bool hasHiddenFloorBits(const Room& r);
void clearHiddenFloorBits(Room& r);
// Room $E5 as shipped has secondary bits outside its floor (harmless, not drawn).
bool isOriginalE5Floor(const Room& r);

// --- Special block limits -----------------------------------------------------------------
// Every frame the game looks for the special block under Shadax and each object (bank 3
// con_bsw_find_special_block, $81FA). See _misc/documentation/special block limits.txt.
//  - Disappearing ($04) and appearing ($05) blocks each get one bit of a byte ($079B / $0780),
//    handed out from bit 7 down; the touch code stores the bit shifted, so the 8th gets none:
//    an 8th disappearing block never goes away (stays solid), an 8th appearing block appears
//    again on every touch, and the green potion's reveal stops at it (a 9th never appears).
//  - The blocks are read with an 8-bit index from the start of the special block data: a
//    block whose type byte is past byte 255 is never found (the index wraps to the first
//    blocks), so it acts as a plain solid block. 16 bytes per block, 40 for disappearing.
constexpr int kMaxDisappearing = 7;
constexpr int kMaxAppearing = 8;
constexpr int kSpecialScanLastByte = 255;
struct SpecialUsage {
    int disappearing = 0, appearing = 0;
    int bytes = 0;            // offset of the last block's type byte (0 = no blocks)
    int firstUnchecked = -1;  // first block the scan never reaches, -1 = all reached
};
SpecialUsage specialUsage(const Room& r);
// Problems with a room's special blocks (empty = all of them work).
std::vector<std::string> specialLimitProblems(const Room& r);
// Whether giving special block `index` type `type` (index == size: adding one at the end) keeps
// it working and breaks no other block; `why` says what goes wrong.
bool specialFits(const Room& r, int index, u8 type, std::string* why);
// The per-frame check also runs with rendering switched off below the room, and it stops at the
// block Shadax is on: each block before that one in the list costs about 115 CPU cycles there.
// Escalators and spikes, which Shadax stands on for long, are cheapest first; disappearing
// blocks last also leaves the most room in the 256 bytes. Stable within each group.
// Returns the new position of each old index (empty when the order did not change).
std::vector<int> sortSpecialsForSpeed(Room& r);
// Index of the first escalator or spike after `late` other blocks (-1 = none).
int firstLateSpecial(const Room& r, int late);

// Decodes a room starting at `addr` in `bank`. On success returns the room and stores the
// address just past its last byte in `end`.
std::optional<Room> decodeRoom(const Rom& rom, int bank, u16 addr, u16* end, std::string* error);
std::vector<u8> encodeRoom(const Room& room);

// Byte offset of special block `index` within the encoded room (its graphics byte), and the
// number of bytes it occupies (16, or 40 for disappearing blocks).
std::size_t specialBlockOffset(const Room& room, std::size_t index);
inline std::size_t specialBlockSize(const SpecialBlock& b) { return b.hasExtraTiles() ? 40 : 16; }

}  // namespace sol
