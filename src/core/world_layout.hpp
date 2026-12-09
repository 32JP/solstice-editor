#pragma once
// "Exploded view" of every room: the rooms split into floors (rooms linked by side exits, laid out the way
// the in-game minimap does, see worldmap.hpp) and pulled apart so that there is room between them.
//
// Spreading: every wall where two rooms of a floor are linked gets at least `gap` extra half blocks, and more
// while rooms still touch (a check given by the caller, e.g. what the rooms look like on screen). Rooms move
// with the room they were reached from, so linked exits keep facing each other (except where loops of links
// cross unequal numbers of walls). Placeholder rooms (empty 3x3, see blankRoom) are left out.
//
// Towers and shafts: three or more rooms linked by hole/ceiling exits, each with its side rooms that lead only
// back to it, stacked one over the other. Their rooms are also on their floors.
#include <array>
#include <functional>
#include <vector>

#include "core/roombank.hpp"
#include "core/worldmap.hpp"

namespace sol {

struct WorldFloor {
    int root = -1;                    // first room of the floor (map ID)
    std::vector<WorldMapRoom> rooms;  // positions after spreading, in half blocks
    int parent = -1;                  // floor it was reached from through a hole/ceiling (-1: none)
    int group = 0;                    // floors connected by holes/ceilings share a group
};

struct WorldVerticalLink {
    int below = -1, above = -1;  // map room IDs, linked by `below`'s ceiling exit or `above`'s hole
};

struct WorldLayout {
    std::vector<WorldFloor> floors;           // floors[0] holds the starting room $00
    std::vector<int> floorOf;                 // per room ID (aliases too): floor index, -1 for none
    std::vector<WorldVerticalLink> vertical;  // hole/ceiling exits between floors, each pair once
    int groups = 0;
    const WorldMapRoom* find(int id) const;   // a room's placement (map ID)
};

struct WorldStack {
    int owner = -1;     // the room of the stack on the biggest floor (map ID)
    bool shaft = false; // every other room is below it (else a tower)
    std::vector<WorldFloor> parts;              // per room of the stack (root): it and its dead-end side rooms
    std::vector<std::array<int, 2>> offset;     // per part: where it is drawn, in pixels from parts[0]
    std::vector<int> rooms() const;             // every room in it (map IDs)
};

// Whether two rooms, placed as given (offA/offB: their floors' x, y in pixels), are too close. Default: on one
// floor, their floors and walls overlap; else rough screen boxes of them overlap. The answer may depend only on
// the two rooms and how far apart they are on screen.
using RoomsTouch = std::function<bool(const WorldMapRoom& a, std::array<int, 2> offA, const WorldMapRoom& b, std::array<int, 2> offB)>;

// Every room ID $00-$FC but placeholders is on exactly one floor (aliases with the room they share data with).
// gap: extra half blocks at every linked wall at least (0 = the minimap's layout, if nothing touches).
WorldLayout buildWorldLayout(const RoomBank& bank, int gap, const RoomsTouch& touch = {});
// Towers and shafts (see above), each part spread like a floor and stacked right over or under the room it is
// linked to, as far apart as `touch` needs.
std::vector<WorldStack> buildWorldStacks(const RoomBank& bank, const WorldLayout& layout, int gap, const RoomsTouch& touch = {});
bool isPlaceholderRoom(const Room& r);

}  // namespace sol
