#pragma once
// What each object ID is and does (see _misc/editor_research/OBJECTS.md for the research).
#include <string>
#include <vector>

#include "core/object_edits.hpp"
#include "core/rom.hpp"

namespace sol {

enum class ObjMove {
    None,           // static item / unknown
    Random,         // walks in random directions on a timer
    RandomOnWall,   // walks straight, random new direction when blocked ($03)
    TurnCW,         // walks straight, turns clockwise when blocked ($01)
    TurnCCW,        // ... counter-clockwise ($02)
    BackForth,      // walks in its direction, reverses when blocked (enemies and platforms)
    Chase,          // turns towards the player every 10 frames
    Climber,        // follows a fixed waypoint route and climbs walls
    UpDown,         // spike balls and moving blocks: Z between two limits
    FallWhenStood,  // sinks while stood on ($07; $09 also moves back and forth)
    Pushable,       // crystal balls
    Spinner,        // blasting bomb
};

enum class ObjUnique {
    None,
    Item,    // hats, potions, staff pieces, magic boots: one copy disappears when another is collected
    Credit,  // one per credit (each has a checkpoint entry)
};

struct ObjectInfo {
    ObjMove move = ObjMove::None;
    bool movesBackForthToo = false;  // $09: falls when stood on and moves back and forth
    bool zGravity = false;           // falls / settles on a block level
    int zBottom = 0, zTop = 0;       // UpDown: game Z limits (8 = floor, 8 per block level)
    int route = -1;                  // Climber: route index (tbl_9C21_climber_route)
    ObjUnique unique = ObjUnique::None;
    int creditIndex = -1;            // 0-7 for credits
    std::string label;               // short text shown above the object ("Staff 3", "Key TL", "?", "!")
    bool showDirection = true;       // editor: draw the room-data direction (off where it means nothing)
};

// Short world-map label of collectibles and detonators ("S1", "B3", "K2"); empty for other objects.
// Potions are numbered per colour in ID order (those made from hats, $C0-$CF, last); a hat has the number of its ID
// ($C0-$CF: 1-16, $DB-$EA: 17-32).
std::string objectMapLabel(u8 id, const ObjectEdits& e = originalObjectEdits());
// From bank_val.inc, with what Tools > Edit objects changed (Z range, item, climber graphics).
std::string objectName(u8 id, const ObjectEdits& e = originalObjectEdits());
bool objectPlaceable(u8 id);          // see tools/gen_object_names.py
ObjectInfo objectInfo(const Rom& rom, u8 id, const ObjectEdits& e);
ObjectInfo objectInfo(const Rom& rom, u8 id);  // the objects as the ROM has them

// One waypoint of a climber route (bank 3, tbl_E648/E65A).
struct RouteStep {
    int dir;    // 0 = SE (+Y), 1 = SW (+X), 2 = NW (-Y), 3 = NE (-X)
    int value;  // game coordinate (X for SW/NE, Y for SE/NW) where the next step starts
};
std::vector<RouteStep> climberRoute(const Rom& rom, int route);

// Room data <-> game coordinates (sub_9AB4_prepare_room_object).
inline int objectGameX(u8 xy) { return (xy >> 4) * 8 + 12; }
inline int objectGameY(u8 xy) { return (xy & 0x0F) * 8 + 12; }
inline int objectGameZ(u8 dirZ) { return (dirZ & 0x0F) * 8 + 8; }

}  // namespace sol
