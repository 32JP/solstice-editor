#pragma once
// Fills in block tile numbers the way the original developers did: by letting the game build
// the room and recording the tile numbers it generates (see TileSolve in room_renderer.hpp).
#include <string>

#include "core/roombank.hpp"
#include "render/room_renderer.hpp"

namespace sol {

struct TileSolveResult {
    bool ok = false;
    std::string error;
    RoomRender render;  // the room as displayed by the solving run (identical to a plain run of the result)
    int changed = 0;    // tile bytes that were updated in the room
};

// Builds `bank` into a copy of `base`, runs room `id` with tile solving and writes the
// game-generated numbers back into bank.room(id):
//   - special blocks: all 12 tiles (36 bytes for disappearing blocks), unless lockTiles is set;
//   - normal blocks with manual tiles: only tiles stored as 0 ("let the game pick").
// With fixManual, manual normal-block tiles that show the wrong graphics are corrected too
// (render.manualTilesFixed tells how many).
TileSolveResult solveRoomTiles(const RoomRenderer& renderer, const Rom& base, RoomBank& bank, int id,
                               bool fixManual = false);

// --- Running out of CHR tiles ----------------------------------------------------------------
// Blocks with automatic tiles get a new CHR tile for every cell. When a room needs more block
// tiles than the game has (127), converting normal blocks to manual tiles that the game picks
// ("0", reusing identical tiles) brings the count down without changing the picture. Each
// conversion costs 12 bytes of room data, so blocks are converted one at a time and only
// while it helps and the room bank has space.
struct TileOptimizeResult {
    bool improved = false;   // `bank` holds a version that uses fewer tiles
    bool fits = false;       // ... and it no longer runs out of tiles
    int tilesBefore = 0, tilesAfter = 0;
    int blocksConverted = 0;
    RoomBank bank;
    std::string error;
};
TileOptimizeResult optimizeRoomTiles(const RoomRenderer& renderer, const Rom& base, const RoomBank& bank, int id);

// --- Manual tiles that show the wrong graphics ---------------------------------------------
// Normal blocks with hand-numbered tiles can show wrong graphics when a number reuses a tile
// that does not look like what the block needs there (an original example is room $0E, where
// spike tips are cut off), or when edits shift the tile numbering. The check corrects every
// such tile, keeping correct hand-made sharing, and reports whether the picture changes.
struct ManualTileCheck {
    bool ok = false;
    std::string error;
    int tilesFixed = 0;      // tile numbers changed
    int pixelsChanged = 0;   // visible difference (0 = only hidden cells were affected)
    int tilesBefore = 0, tilesAfter = 0;
    bool fits = true;        // the corrected room still fits in the 127 block tiles
    RoomBank bank;           // corrected bank (valid when tilesFixed > 0)
};
ManualTileCheck checkManualTiles(const RoomRenderer& renderer, const Rom& base, const RoomBank& bank, int id);

// --- Key-locked exits ------------------------------------------------------------------------
// Rooms whose SE/SW exit is opened by a key or detonator ("Keys and detonators" table, bank 0
// $9D42). Those exits shift special-block tile numbers unless keyExitTilePatch() is applied.
bool hasKeyLockedFrontExit(const Rom& base, int id);
// Number of special-block tile bytes that would be wrong while the key-locked exit is still
// closed (0 = the room looks right in both states). `prg` is the built PRG to test.
int keyStateTileErrors(RoomRenderer& renderer, const std::vector<u8>& prg, int id);

}  // namespace sol
