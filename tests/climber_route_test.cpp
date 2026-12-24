// Routes made by clicking points (extendRouteTo) must take the climber through those points in the game, and a
// climber without a route must be reported.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "app/document.hpp"
#include "core/climber_routes.hpp"
#include "core/lint.hpp"
#include "core/objects.hpp"
#include "render/room_renderer.hpp"

using namespace sol;

static int failures = 0;
#define CHECK(c) \
    do { \
        if (!(c)) { \
            std::printf("FAILED line %d: %s\n", __LINE__, #c); \
            ++failures; \
        } \
    } while (0)

struct Point {
    int x, y;
};

static bool routeProblem(const Document& d, int room) {
    for (const auto& i : lintRoom(d.bank(), room, &d.baseRom()))
        if (i.level == LintIssue::Level::Error && i.text.find("climber route") != std::string::npos) return true;
    return false;
}

// Like soltool climbcheck: in some rooms Shadax can not be kept in the air.
static auto trace(const RoomRenderer& rr, int room, const Document& d, int frames) {
    const auto& file = d.builtRom().bytes();
    const std::vector<std::uint8_t> prg(file.begin() + Rom::kHeaderSize, file.end());
    auto t = rr.traceObjects(room, prg, frames);
    if (static_cast<int>(t.size()) < frames / 2) t = rr.traceObjects(room, prg, frames, false);
    return t;
}

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    Document doc;
    std::string err;
    RoomRenderer rr;
    if (!doc.open(argv[1], &err) || !rr.init(doc.baseRom().bytes(), &err)) {
        std::printf("%s\n", err.c_str());
        return 1;
    }
    // No original climber is without an entry for its direction.
    int withClimber = -1;
    for (int r = 0; r < RoomBankLayout::kRoomCount; ++r) {
        CHECK(!routeProblem(doc, r));
        const Room& room = doc.bank().room(r);
        const RoomDims d = roomDims(room.size);
        if (r != 0x3A && withClimber < 0 && !room.sprites.empty() && d.x >= 7 && d.y >= 7 &&
            objectInfo(doc.baseRom(), room.sprites[0].id).move == ObjMove::Climber)
            withClimber = r;
    }
    CHECK(withClimber >= 0);
    if (withClimber < 0) return 1;

    // The climber alone on an empty floor, its route cleared.
    doc.beginChange();
    Room& room = doc.bank().room(withClimber);
    room.blocks.clear();
    room.specials.clear();
    room.sprites.resize(1);
    for (Exit& e : room.exits) e.present = false;  // Shadax stays
    std::printf("room $%02X, object $%02X\n", withClimber, room.sprites[0].id);
    Sprite& s = room.sprites[0];
    s.xy = 0x44;
    s.dirZ = 0x00;
    const int number = objectInfo(doc.baseRom(), s.id).route;
    ClimberRoutes& routes = doc.bank().routes;
    for (auto& body : routes.bodies)
        if (&body != &routes.route(number)) body.resize(1);  // room for the longer tours in the original 120 bytes
    routes.route(number).clear();
    CHECK(routeProblem(doc, withClimber));
    CHECK(doc.rebuild(&err, nullptr));

    const RoomDims d = roomDims(room.size);
    const int maxX = d.x * 16 - 4, maxY = d.y * 16 - 4, sx = objectGameX(s.xy), sy = objectGameY(s.xy);
    const std::vector<std::vector<Point>> tours = {
        {{sx, sy + 24}, {sx + 32, sy + 24}, {sx + 32, sy}, {sx, sy}},      // a rectangle, one entry per click
        {{sx + 32, sy + 16}, {sx - 16, sy + 32}, {sx, sy}},                // off to the side: two entries
        {{sx - 32, sy}, {sx + 32, sy}, {sx, sy}},                          // to and fro on one line
        {{sx + 8, sy}, {sx + 8, sy - 8}, {sx, sy - 8}, {sx, sy}},          // the smallest steps
        {{sx - 24, sy - 16}, {sx - 24, sy + 32}, {sx + 24, sy - 24}, {sx, sy}},
    };
    for (std::size_t k = 0; k < tours.size(); ++k) {
        std::vector<RouteEntry> played;
        int playedDir = 0;
        for (int dir = 0; dir < 4; ++dir) {  // whatever direction it had before
            auto& route = routes.route(number);
            route.clear();
            s.dirZ = static_cast<u8>(dir << 4);
            for (const Point& p : tours[k]) {
                const RouteExtension e = extendRouteTo(route, s.dirZ >> 4, sx, sy, maxX, maxY, p.x, p.y);
                CHECK(!e.entries.empty() && e.entries.size() <= 2);
                route.insert(route.end(), e.entries.begin(), e.entries.end());
                s.dirZ = static_cast<u8>(e.startDir << 4);
                CHECK(extendRouteTo(route, s.dirZ >> 4, sx, sy, maxX, maxY, p.x, p.y).entries.empty());
            }
            CHECK(!simulateClimberRoute(route, s.dirZ >> 4, sx, sy, maxX, maxY).stuck);
            CHECK(!routeProblem(doc, withClimber));
            if (dir > 0) {  // the same route as the one played for direction 0
                CHECK(route == played && s.dirZ >> 4 == playedDir);
                continue;
            }
            played = route;
            playedDir = s.dirZ >> 4;
            if (!doc.rebuild(&err, nullptr)) {
                std::printf("%s\n", err.c_str());
                ++failures;
                continue;
            }
            const auto t = trace(rr, withClimber, doc, 1500);
            std::size_t next = 0;
            const std::size_t n = tours[k].size();
            for (const auto& f : t)
                for (int q = 1; q < 4; ++q) {
                    const auto& o = f[static_cast<std::size_t>(q)];
                    const Point& p = tours[k][next % n];
                    if (o.active && o.id == s.id && std::abs(o.x - p.x) <= 2 && std::abs(o.y - p.y) <= 2) {
                        ++next;
                        break;
                    }
                }
            std::printf("tour %zu from direction %d (%zu entries): %zu points in %zu frames\n", k + 1, dir, route.size(), next, t.size());
            CHECK(next >= 2 * n);  // round at least twice, in order
        }
    }
    std::printf("%s\n", failures ? "FAILED" : "ok");
    return failures ? 1 : 0;
}
