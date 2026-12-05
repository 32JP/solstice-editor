#pragma once
// World map: where rooms lie relative to each other, the way the in-game minimap lays them out
// (bank 0, sub_8EDE_draw_map_room): rooms linked by side exits, hole and ceiling exits ignored.
//
// Positions are in half blocks. A room's floor is 2*Y by 2*X of them (lo axis = towards SE, hi axis =
// towards SW) with a wall one half block thick around it, so linked rooms are one block apart. An exit
// is the middle block of its three. The game finds a room's position by putting the first of its
// exits (NW, NE, SE, SW) that leads to the previous room against the exit it came from.
#include <string>
#include <vector>

#include "core/roombank.hpp"

namespace sol {

struct MapRect {
    int lo = 0, hi = 0, lenLo = 0, lenHi = 0;
};

struct WorldMapRoom {
    int id = 0;
    int lo = 0, hi = 0;        // floor origin
    int lenLo = 0, lenHi = 0;  // floor size
};

struct WorldMapProblem {
    enum class Kind { Misaligned, Overlap, NoWayBack, WrongWall } kind;
    int a = 0, b = 0;  // room IDs
    std::string text;
};

struct WorldMap {
    int root = -1;                     // the room at 0,0
    std::vector<WorldMapRoom> rooms;   // all rooms reachable from it through side exits
    std::vector<WorldMapProblem> problems;
    const WorldMapRoom* find(int id) const;
};

// IDs that share their data with a lower ID (e.g. $A2 with $00) are the same room on the map.
int mapRoomId(const RoomBank& bank, int id);
// Problems of the given rooms, where they are.
std::vector<WorldMapProblem> findMapProblems(const RoomBank& bank, const std::vector<WorldMapRoom>& rooms);
WorldMap buildWorldMap(const RoomBank& bank, int root);
// The wall opening of a side exit relative to the room's floor origin.
MapRect mapExitRect(const Room& r, ExitSide side);

}  // namespace sol
