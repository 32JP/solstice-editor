#pragma once
// World map editing: room positions that stay put while rooms are linked, unlinked, moved and
// resized, and the room changes these operations need. No UI here; positions are the half blocks of
// core/worldmap.hpp. IDs are canonical (mapRoomId).
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "core/worldmap.hpp"

namespace sol {

using RoomChanges = std::map<int, Room>;  // by room ID
void applyRoomChanges(RoomBank& bank, const RoomChanges& changes);

// Two rooms whose facing exits lead to each other.
bool mutualExit(const RoomBank& bank, int id, ExitSide side, int* other);

// --- The rooms on the map while it is edited -------------------------------------------------
class MapLayout {
public:
    // Every room connected to `root`, as in the view.
    void start(const RoomBank& bank, int root);
    // After any change to the bank (edits, undo...): sizes follow, groups of linked rooms are laid out
    // again where most of them already are, and newly connected rooms are added.
    void sync(const RoomBank& bank, int root);
    const std::vector<WorldMapRoom>& rooms() const { return rooms_; }
    const WorldMapRoom* find(int id) const;
    void place(const WorldMapRoom& m);  // adds or moves a room
    void remove(int id);                // off the map until its data is more than a placeholder again
    // Rooms connected with `id` through exits that lead both ways (itself included).
    std::vector<int> group(const RoomBank& bank, int id) const;
    // The largest group; on a tie the one with `prefer`.
    std::vector<int> mainGroup(const RoomBank& bank, int prefer) const;

private:
    std::vector<WorldMapRoom> rooms_;
    std::vector<WorldMapRoom> removed_;
};

// Walls included (they may touch).
bool mapRoomsOverlap(const WorldMapRoom& a, const WorldMapRoom& b);
// Whether `m` overlaps any room other than itself and those in `ignore`.
bool mapOverlapsAny(const std::vector<WorldMapRoom>& rooms, const WorldMapRoom& m, const std::vector<int>& ignore = {});

// --- Operations ------------------------------------------------------------------------------
// The rooms changed when room `target.id` gets this floor rectangle: its size, and the "along" of its
// exits and those facing them. Nothing when it would overlap a room or pull linked exits apart.
std::optional<RoomChanges> mapPlaceRoom(const RoomBank& bank, const std::vector<WorldMapRoom>& rooms, const WorldMapRoom& target);
// The allowed position closest to `wanted` (same size): linked rooms slide along their exits.
WorldMapRoom mapMoveRoom(const RoomBank& bank, const std::vector<WorldMapRoom>& rooms, const WorldMapRoom& wanted, RoomChanges* changes);
// The allowed size closest to moving wall `side` to `wall` (a floor edge position, lo or hi).
WorldMapRoom mapResizeRoom(const RoomBank& bank, const std::vector<WorldMapRoom>& rooms, int id, ExitSide side, int wall, RoomChanges* changes);

// Exit (or pair of exits) moved as close as possible to the block starting at `start` (map position
// along the wall). Nothing when the rooms do not line up.
std::optional<RoomChanges> mapMoveExit(const RoomBank& bank, const std::vector<WorldMapRoom>& rooms, int id, ExitSide side, int start);
// Both sides of a pair; only this exit when it leads nowhere or one way.
RoomChanges mapRemoveExit(const RoomBank& bank, int id, ExitSide side);
// All exits of the room (hole and ceiling too) and all exits of other rooms that lead to it.
RoomChanges mapRemoveAllExits(const RoomBank& bank, int id);
// The same, and the room becomes an empty placeholder without exit/object rules or staff checks.
void mapRemoveRoom(RoomBank& bank, int id);

struct MapLink {
    int id = 0;          // the room on the other side of the wall
    std::string problem; // why it cannot be linked; empty = it can
    int first = 0, last = 0;  // map positions an exit could start at
};
std::vector<MapLink> mapLinks(const RoomBank& bank, const std::vector<WorldMapRoom>& rooms, int id, ExitSide side);
RoomChanges mapLinkRooms(const RoomBank& bank, const std::vector<WorldMapRoom>& rooms, int id, ExitSide side, const MapLink& link, int start);

// Rooms that can be added to the map: placeholders and rooms without side exits from or to them.
struct MapCandidate {
    int id = 0;
    bool placeholder = false;
    bool vertical = false;  // has a hole or ceiling exit, or one leads to it
};
std::vector<MapCandidate> mapCandidates(const RoomBank& bank, const std::vector<WorldMapRoom>& shown);

// Contents after a resize that moved the NW wall by `dLo` and the NE wall by `dHi` blocks (positive =
// the room grew there): everything keeps its place on the map. Counts what ends up outside.
struct ResizeLoss {
    int blocks = 0, specials = 0, objects = 0;
    int arrivals = 0;  // one-way teleporters that would lead outside: their pairs go
    bool any() const { return blocks || specials || objects || arrivals; }
};
ResizeLoss mapResizeContents(RoomBank& bank, int id, u8 newSize, int dLo, int dHi);

u8 roomSizeFor(int blocksLo, int blocksHi);  // 3-7 each
ExitSide oppositeSide(ExitSide s);

}  // namespace sol
