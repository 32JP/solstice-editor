#pragma once
// Wall-climber waypoint routes (bank 3 tbl_E648_climber_route_lo / tbl_E65A_climber_route_hi, data at $E66C-$E6E3, used by the
// climber handler ofs_out_0x01E602_1A_climber_route_step). See _misc/editor_research/OBJECTS.md.
//
// A route is a list of one-byte entries ending with $FF:
//   bits 6-5 = direction (0 SE +Y, 1 SW +X, 2 NW -Y, 3 NE -X), bits 4-0 = coordinate / 4.
// The climber walks in its direction; while it moves in the direction of entry i and its X (SW/NE)
// or Y (SE/NW), rounded down to a multiple of 4, equals entry i's coordinate, it turns to the
// direction of entry i+1 ($FF: back to entry 0). On entering the room it starts at the first entry
// whose direction equals its room-data direction.
//
// Several route numbers can point to the same data (routes $05/$07 and $0E/$0F in the original);
// that sharing is kept, like rooms that share their data.
#include <array>
#include <string>
#include <vector>

#include "core/layout.hpp"
#include "core/rom.hpp"

namespace sol {

struct Room;

constexpr int kRouteCount = 18;
constexpr RomAddr kRoutePtrLo{3, 0xE648};
constexpr RomAddr kRoutePtrHi{3, 0xE65A};
constexpr RomAddr kRoutePoolStart{3, 0xE66C};
constexpr RomEnd kRoutePoolEnd{3, 0xE6E4};  // exclusive; CHR data follows
// Where the tables are in `rom`: bank 3 as above (120 bytes of route data), or bank 4 in the expanded ROM
// (core/expand.hpp: 428 bytes).
struct RouteSites {
    int bank = 3;
    u16 ptrLo = 0, ptrHi = 0, pool = 0, poolEnd = 0;
};
RouteSites routeSites(const Rom& rom);
int routePoolSize(const Rom& rom);
constexpr int kRouteMaxCoordinate = 0x1F * 4;                     // 124

struct RouteEntry {
    int dir = 0;    // 0 SE, 1 SW, 2 NW, 3 NE
    int value = 0;  // game coordinate, multiple of 4 (X for SW/NE, Y for SE/NW)
};
inline u8 encodeRouteEntry(const RouteEntry& e) {
    return static_cast<u8>(((e.dir & 3) << 5) | ((e.value / 4) & 0x1F));
}
inline RouteEntry decodeRouteEntry(u8 b) { return {(b >> 5) & 3, (b & 0x1F) * 4}; }

struct ClimberRoutes {
    bool loaded = false;                        // false: leave the ROM's routes alone when writing
    std::array<int, kRouteCount> routeToBody{};  // route number -> index into bodies
    std::vector<std::vector<RouteEntry>> bodies;
    int poolSize = 0xE6E4 - 0xE66C;              // route bytes the ROM it was read from has (routePoolSize())

    std::vector<RouteEntry>& route(int r) { return bodies[static_cast<std::size_t>(routeToBody[static_cast<std::size_t>(r)])]; }
    const std::vector<RouteEntry>& route(int r) const {
        return bodies[static_cast<std::size_t>(routeToBody[static_cast<std::size_t>(r)])];
    }
    std::vector<int> sharedWith(int r) const;  // route numbers using the same data (including r)
    int bytesUsed() const;                      // packed size: entries + one $FF per body in use
    bool operator==(const ClimberRoutes& o) const;
};
bool operator==(const RouteEntry& a, const RouteEntry& b);

// The path a climber takes from where it is placed (flat: climbing is not modelled).
struct RoutePoint3 {
    int x = 0, y = 0, z = 0;  // game coordinates (z: 8 = floor)
};
struct RouteSegment {
    int entry = 0;              // route entry this segment ends at (its turning point)
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;  // game coordinates
    int dir = 0;                // walking direction
    bool stuck = false;         // the coordinate lies behind it: walks into the wall (and climbs)
    bool loops = false;         // after this turn the route reads $FF and starts again at entry 0
    // Filled by followClimberTerrain: height at both ends and the corners where it climbs/falls
    // (first = start, last = end).
    int z0 = 8, z1 = 8;
    std::vector<RoutePoint3> path;
};
struct RouteSimulation {
    int start = -1;             // first entry used (first with the object's direction); -1 = none
    std::vector<RouteSegment> segments;
    bool closed = false;        // reaches a state it was in before (repeats forever)
    bool stuck = false;
    int firstSegmentOf(int entry) const;  // -1 = entry never reached
};
// x/y: the climber's game coordinates; maxX/maxY: the far walls (room size * 16 - 4).
RouteSimulation simulateClimberRoute(const std::vector<RouteEntry>& route, int startDir, int x, int y, int maxX, int maxY);

// The entries to add at the end of `route` so that the climber walks on from its last turning point (from where it
// is placed while the route is empty) to game x/y (multiples of 4): one, or two when the point is off to the side.
// Offsets of 4 or less are left out; no entries: it is there already.
struct RouteExtension {
    std::vector<RouteEntry> entries;
    int startDir = 0;  // the direction the climber must be placed with to start on the route
};
RouteExtension extendRouteTo(const std::vector<RouteEntry>& route, int startDir, int startX, int startY, int maxX, int maxY,
                             int x, int y);

// Adds heights to a simulated route: the climber falls onto whatever is below it, and climbs
// (Z+1 per frame, bank 0 $9FEF) while a block is in its way. startZ: placed game Z.
void followClimberTerrain(RouteSimulation& sim, const Room& room, int startZ);
// Height a climber standing at game x/y at height z settles to without moving (falls onto the
// floor or a block below).
int climberRestZ(const Room& room, int x, int y, int z);

ClimberRoutes readClimberRoutes(const Rom& rom);
// Packs the routes into the pool and rewrites the pointer tables. Fails (ROM untouched) if they
// do not fit in the 120 bytes.
bool writeClimberRoutes(Rom& rom, const ClimberRoutes& routes, std::string* error);

}  // namespace sol
