#pragma once
// Isometric projection used by the game (bank 0, sub_ACA8_block_screen_position + sub_AC14_calculate_and_set_ppu_address):
//   tileCol = 2*(lo - hi) + tbl_C0FA_room_origin_column[size]
//   tileRow = lo + hi + tbl_C113_room_origin_row[size] - z + 4
// where lo/hi are the low/high nibbles of a block's XY byte. A block occupies a 4x3 tile box
// (32x24 px): a 32x16 top diamond plus 8 px of sides. Each Z level is 8 px.
#include <array>

#include "core/rom.hpp"
#include "core/room.hpp"

namespace sol {

struct Vec2 {
    float x = 0, y = 0;
};

class IsoProjection {
public:
    void load(const Rom& rom);  // reads tbl_C0FA_room_origin_column / tbl_C113_room_origin_row / tbl_C12C from bank 0

    // Top-left pixel of a block's 32x24 box. lo/hi/z may be fractional (sprites use half steps).
    Vec2 blockOrigin(u8 size, float lo, float hi, float z) const;
    // Inverse: the (lo, hi) cell whose top face at height z contains pixel p (unrounded).
    Vec2 cellAt(u8 size, Vec2 p, float z) const;
    // Hexagon outline of a block (6 points, clockwise from the top vertex).
    std::array<Vec2, 6> blockHexagon(u8 size, float lo, float hi, float z) const;
    // Top-face diamond of a cell at a given height (4 points: top, right, bottom, left).
    std::array<Vec2, 4> cellDiamond(u8 size, float lo, float hi, float z) const;
    RoomDims dims(u8 size) const;

    // Objects (measured from the game's sprites): a 16x32 box whose top-left is
    //   x = 8*C + 9 + 8*(lo - hi),  y = 8*R + 28 + 4*(lo + hi) - 8*z
    // for room-data nibbles lo/hi (half-block steps) and z (block levels).
    Vec2 objectBoxOrigin(u8 size, float lo, float hi, float z) const;
    // Screen point of an object's feet for a game Z value (8 = standing on the floor).
    Vec2 objectFoot(u8 size, float lo, float hi, float gameZ) const;
    // Inverse: room-data nibbles (unrounded) of an object at nibble height z whose box centre is p.
    Vec2 objectCellAt(u8 size, Vec2 p, float z) const;

private:
    std::array<u8, kRoomSizeCount> colBase_{};
    std::array<u8, kRoomSizeCount> rowBase_{};
    std::array<RoomDims, kRoomSizeCount> dims_{};
};

bool pointInPolygon(const Vec2* pts, int n, Vec2 p);

}  // namespace sol
