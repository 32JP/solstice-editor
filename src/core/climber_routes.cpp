#include "core/climber_routes.hpp"

#include <algorithm>
#include <cstdlib>

#include <map>
#include <set>
#include <tuple>

#include "core/expand.hpp"
#include "core/room.hpp"

namespace sol {

bool operator==(const RouteEntry& a, const RouteEntry& b) { return a.dir == b.dir && a.value == b.value; }

bool ClimberRoutes::operator==(const ClimberRoutes& o) const {
    if (loaded != o.loaded) return false;
    if (!loaded) return true;
    for (int r = 0; r < kRouteCount; ++r)
        if (!(route(r) == o.route(r))) return false;
    return routeToBody == o.routeToBody;
}

std::vector<int> ClimberRoutes::sharedWith(int r) const {
    std::vector<int> out;
    for (int k = 0; k < kRouteCount; ++k)
        if (routeToBody[static_cast<std::size_t>(k)] == routeToBody[static_cast<std::size_t>(r)]) out.push_back(k);
    return out;
}

int ClimberRoutes::bytesUsed() const {
    std::vector<bool> used(bodies.size(), false);
    for (int b : routeToBody) used[static_cast<std::size_t>(b)] = true;
    int n = 0;
    for (std::size_t i = 0; i < bodies.size(); ++i)
        if (used[i]) n += static_cast<int>(bodies[i].size()) + 1;
    return n;
}

int RouteSimulation::firstSegmentOf(int entry) const {
    for (std::size_t i = 0; i < segments.size(); ++i)
        if (segments[i].entry == entry) return static_cast<int>(i);
    return -1;
}

RouteSimulation simulateClimberRoute(const std::vector<RouteEntry>& route, int startDir, int x, int y, int maxX, int maxY) {
    RouteSimulation sim;
    for (std::size_t i = 0; i < route.size(); ++i)
        if (route[i].dir == startDir) {
            sim.start = static_cast<int>(i);
            break;
        }
    if (sim.start < 0) return sim;
    const int n = static_cast<int>(route.size());
    std::set<std::tuple<int, int, int>> seen;
    int idx = sim.start;
    for (int guard = 0; guard < 64 + 2 * n; ++guard) {
        if (!seen.insert({sim.segments.empty() ? -1 - idx : idx, x, y}).second) {  // the first step differs
            sim.closed = true;
            break;
        }
        const RouteEntry& e = route[static_cast<std::size_t>(idx)];
        const bool alongX = e.dir & 1;
        const int sign = (e.dir == 0 || e.dir == 1) ? 1 : -1;
        // Every game step first checks the turn ($E5F2: (pos AND $FC) == value, then the next
        // entry's direction) and then moves 2 pixels. So the check only sees the starting position
        // before the very first step; after a turn the climber always moves once before the next
        // check. Walking towards smaller coordinates the turn is at value + 2.
        const int limit = sign > 0 ? (alongX ? maxX : maxY) : 4;
        int first = alongX ? x : y;  // first position checked
        if (!sim.segments.empty()) first += 2 * sign;
        const bool pastWall = sign > 0 ? first > limit : first < limit;
        const int cur = first & ~3;
        const bool reachable = !pastWall && (cur == e.value || (sign > 0 ? e.value > cur : e.value < cur));
        RouteSegment seg;
        seg.entry = idx;
        seg.dir = e.dir;
        seg.x0 = x;
        seg.y0 = y;
        const int end = !reachable ? limit : cur == e.value ? first : sign > 0 ? e.value : e.value + 2;
        (alongX ? x : y) = end;
        seg.x1 = x;
        seg.y1 = y;
        seg.stuck = !reachable;
        seg.loops = reachable && idx == n - 1;
        sim.segments.push_back(seg);
        if (!reachable) {
            sim.stuck = true;
            break;
        }
        idx = (idx + 1) % n;
    }
    return sim;
}

RouteExtension extendRouteTo(const std::vector<RouteEntry>& route, int startDir, int startX, int startY, int maxX, int maxY,
                             int x, int y) {
    RouteExtension out;
    out.startDir = startDir;
    int px = startX, py = startY, last = -1;
    if (!route.empty()) {
        if (std::none_of(route.begin(), route.end(), [&](const RouteEntry& e) { return e.dir == startDir; }))
            out.startDir = route.front().dir;
        const RouteSimulation sim = simulateClimberRoute(route, out.startDir, startX, startY, maxX, maxY);
        const int si = sim.firstSegmentOf(static_cast<int>(route.size()) - 1);
        if (si >= 0) {
            px = sim.segments[static_cast<std::size_t>(si)].x1;
            py = sim.segments[static_cast<std::size_t>(si)].y1;
        } else {  // not reached (yet): where the values say it is
            for (const RouteEntry& e : route) ((e.dir & 1) ? px : py) = e.value;
        }
        last = route.back().dir;
    }
    // Walking towards smaller coordinates it turns 2 pixels early; the game compares multiples of 4.
    const int dx = x - (px & ~3), dy = y - (py & ~3);
    const RouteEntry alongX{dx > 0 ? 1 : 3, x}, alongY{dy > 0 ? 0 : 2, y};
    const bool walkX = std::abs(dx) > 4, walkY = std::abs(dy) > 4;
    if (walkX && walkY) {
        // The longer way first, but not straight back where it came from.
        bool xFirst = std::abs(dx) >= std::abs(dy);
        const int opposite = last < 0 ? -1 : last ^ 2;
        if ((xFirst ? alongX : alongY).dir == opposite) xFirst = !xFirst;
        out.entries = xFirst ? std::vector<RouteEntry>{alongX, alongY} : std::vector<RouteEntry>{alongY, alongX};
    } else if (walkX) {
        out.entries = {alongX};
    } else if (walkY) {
        out.entries = {alongY};
    }
    if (route.empty() && !out.entries.empty()) out.startDir = out.entries.front().dir;
    return out;
}

namespace {

// Collision as the game does it (bank 0): the room's blocks are entered in a map of 8x8-pixel
// cells holding one bit per Z level. In editor terms an object at game X/Y covers [X-8, X) and
// [Y-8, Y), block cell n covers [16n, 16n+16) and block level b covers game Z [8b+8, 8b+16).
// Climbers are 3 levels tall (tbl_9CA3_object_height = $17 -> tbl_A549_height_level_mask = $07); from Z $38 up the game only
// tests level 6 (sub_A54C_object_level_mask).
constexpr int kClimberLevels = 3;

struct Terrain {
    const Room& room;
    bool blockAt(int x, int y, int level) const {
        auto hit = [&](u8 xy, int b) {
            const int bx = (xy >> 4) * 16, by = (xy & 0x0F) * 16;
            return b == level && x - 8 < bx + 16 && x > bx && y - 8 < by + 16 && y > by;
        };
        for (const auto& b : room.blocks)
            if (hit(b.xy, b.z)) return true;
        for (const auto& b : room.specials)  // appearing blocks are not there yet
            if ((b.type & 7) != kSpecialAppearing && hit(b.xy, b.z)) return true;
        return false;
    }
    // A block in the space the climber needs at height z (sub_A37C_move_object fails -> it climbs).
    bool blocked(int x, int y, int z) const {
        if (z >= 0x38) return blockAt(x, y, 6);
        for (int l = (z - 8) / 8; l <= (z - 8 + 8 * kClimberLevels - 1) / 8; ++l)
            if (blockAt(x, y, l)) return true;
        return false;
    }
    // Standing on something (sub_A6EF_check_solid_below): only at whole levels below $40.
    bool supported(int x, int y, int z) const {
        if (z >= 0x40 || (z & 7)) return false;
        return z == 8 || blockAt(x, y, z / 8 - 2);
    }
};

// One run of the climber handler ($9FEF) after it moved: gravity (sub_A4EF_object_gravity). gravLo/gravHi are
// ram_gravity_lo/hi.
void fall(const Terrain& t, int x, int y, int& z, int& gravLo, int& gravHi) {
    if (z < 9) return;
    if (t.supported(x, y, z)) {
        gravHi = 0xFF;
        return;
    }
    int v = gravHi - 0x0A;  // falls faster every call, down to -100
    if (v < 0) v += 0x100;
    if (v >= 0x80 && v < 0x9C) v = 0x9C;
    gravHi = v;
    for (int i = 0; i < 10; ++i) {
        const int sum = gravLo + gravHi;
        gravLo = sum & 0xFF;
        if (sum > 0xFF) continue;  // carry: no pixel this time
        --z;
        if (t.supported(x, y, z) || z <= 8) {
            gravHi = 0xFF;
            return;
        }
    }
}

void addPoint(std::vector<RoutePoint3>& path, int x, int y, int z) {
    if (!path.empty() && path.back().x == x && path.back().y == y && path.back().z == z) return;
    // Drop the middle one of three points on a straight line.
    if (path.size() >= 2) {
        const auto& a = path[path.size() - 2];
        const auto& b = path.back();
        const int dx1 = b.x - a.x, dy1 = b.y - a.y, dz1 = b.z - a.z;
        const int dx2 = x - b.x, dy2 = y - b.y, dz2 = z - b.z;
        if (dx1 * dy2 == dy1 * dx2 && dx1 * dz2 == dz1 * dx2 && dy1 * dz2 == dz1 * dy2 &&
            dx1 * dx2 + dy1 * dy2 + dz1 * dz2 > 0)
            path.pop_back();
    }
    path.push_back({x, y, z});
}

}  // namespace

int climberRestZ(const Room& room, int x, int y, int z) {
    const Terrain t{room};
    int lo = 0xFF, hi = 0xFF;
    for (int guard = 0; guard < 400 && z > 8 && !t.supported(x, y, z); ++guard) fall(t, x, y, z, lo, hi);
    return z;
}

void followClimberTerrain(RouteSimulation& sim, const Room& room, int startZ) {
    if (sim.segments.empty()) return;
    const Terrain t{room};
    int x = sim.segments[0].x0, y = sim.segments[0].y0, z = startZ;
    int gravLo = 0xFF, gravHi = 0xFF;
    for (auto& seg : sim.segments) {
        seg.z0 = z;
        seg.path.clear();
        addPoint(seg.path, x, y, z);
        const bool alongX = seg.dir & 1;
        const int target = alongX ? seg.x1 : seg.y1;
        int& pos = alongX ? x : y;
        const int step = target > pos ? 2 : -2;
        for (int guard = 0; pos != target && guard < 2000; ++guard) {
            const int next = std::abs(target - pos) < 2 ? target : pos + step;
            if (t.blocked(alongX ? next : x, alongX ? y : next, z)) {
                if (z >= 0xF0) break;
                ++z;  // climbs instead of moving
            } else {
                pos = next;
                fall(t, x, y, z, gravLo, gravHi);
            }
            addPoint(seg.path, x, y, z);
        }
        // Still falling at the turn: finish the fall in place for drawing purposes only.
        seg.z1 = z;
    }
}

RouteSites routeSites(const Rom& rom) {
    if (tablesInBank4(rom)) {
        const int b = kTablesBank;
        return {b, addrOf(b, kBank4RoutePtrLo), addrOf(b, kBank4RoutePtrHi), addrOf(b, kBank4RoutePool), endOf(b, kBank4RoutePoolEnd)};
    }
    return {Rom::kRoomBank, kRoutePtrLo, kRoutePtrHi, kRoutePoolStart, kRoutePoolEnd};
}

int routePoolSize(const Rom& rom) {
    const RouteSites s = routeSites(rom);
    return s.poolEnd - s.pool;
}

ClimberRoutes readClimberRoutes(const Rom& rom) {
    const RouteSites s = routeSites(rom);
    const int b = s.bank;
    ClimberRoutes out;
    // The climber code ($E5F5/$E5FA, LDA tbl_E648_climber_route_lo/hi,Y) must use the tables where they are
    // expected, and every route must lie in the pool; otherwise (code moved, a hack opened without its
    // disassembly) the routes are left alone. (In the expanded ROM the code is the expanded ROM's, which
    // tablesInBank4() checks.)
    auto op = [&](u16 originalPc, u16 table) {
        const u16 pc = addrOfVerified(b, originalPc);
        return rom.read(b, pc) == 0xB9 && rom.read16(b, static_cast<u16>(pc + 1)) == table;
    };
    if (b != kTablesBank && (!op(0xE5F5, kRoutePtrLo) || !op(0xE5FA, kRoutePtrHi))) return ClimberRoutes{};
    const u16 poolStart = s.pool, poolEnd = s.poolEnd;
    std::map<u16, int> bodyAt;
    for (int r = 0; r < kRouteCount; ++r) {
        const u16 addr = static_cast<u16>(rom.read(b, static_cast<u16>(s.ptrLo + r)) |
                                          (rom.read(b, static_cast<u16>(s.ptrHi + r)) << 8));
        if (addr < poolStart || addr >= poolEnd) return ClimberRoutes{};
        auto it = bodyAt.find(addr);
        if (it == bodyAt.end()) {
            std::vector<RouteEntry> body;
            for (u16 a = addr;; ++a) {
                if (a >= poolEnd) return ClimberRoutes{};  // no $FF before the pool ends
                const u8 v = rom.read(b, a);
                if (v == 0xFF) break;
                body.push_back(decodeRouteEntry(v));
            }
            it = bodyAt.emplace(addr, static_cast<int>(out.bodies.size())).first;
            out.bodies.push_back(std::move(body));
        }
        out.routeToBody[static_cast<std::size_t>(r)] = it->second;
    }
    out.poolSize = routePoolSize(rom);
    out.loaded = true;
    return out;
}

bool writeClimberRoutes(Rom& rom, const ClimberRoutes& routes, std::string* error) {
    if (!routes.loaded) return true;
    const int need = routes.bytesUsed();
    if (need > routePoolSize(rom)) {
        if (error)
            *error = "climber routes need " + std::to_string(need) + " bytes but only " +
                     std::to_string(routePoolSize(rom)) + " are available";
        return false;
    }
    // Bodies in order of first use, so the original data packs back byte for byte.
    const RouteSites s = routeSites(rom);
    const int b = s.bank;
    std::vector<int> addrOf(routes.bodies.size(), -1);
    u16 cursor = s.pool;
    for (int r = 0; r < kRouteCount; ++r) {
        const int body = routes.routeToBody[static_cast<std::size_t>(r)];
        if (addrOf[static_cast<std::size_t>(body)] < 0) {
            addrOf[static_cast<std::size_t>(body)] = cursor;
            for (const auto& e : routes.bodies[static_cast<std::size_t>(body)]) rom.write(b, cursor++, encodeRouteEntry(e));
            rom.write(b, cursor++, 0xFF);
        }
        const u16 a = static_cast<u16>(addrOf[static_cast<std::size_t>(body)]);
        rom.write(b, static_cast<u16>(s.ptrLo + r), static_cast<u8>(a & 0xFF));
        rom.write(b, static_cast<u16>(s.ptrHi + r), static_cast<u8>(a >> 8));
    }
    while (cursor < s.poolEnd) rom.write(b, cursor++, 0xFF);
    return true;
}

}  // namespace sol
