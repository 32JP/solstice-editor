// The editor's view of the starting room: Shadax stays where the game starts him (X 8, Y 8, the
// corner block), also when the room has exits next to him (the cleared room bank, then exits added).
// Usage: start_room_test <rom>
#include <cstdio>
#include <string>

#include "app/document.hpp"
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

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    Document doc;
    RoomRenderer rr;
    std::string err;
    if (!doc.open(argv[1], &err) || !rr.init(doc.baseRom().bytes(), &err)) {
        std::printf("%s\n", err.c_str());
        return 1;
    }
    rr.setHidePlayer(true);
    for (int side = -1; side < kExitSideCount; ++side) {
        for (int along = 0; along <= 4; along += 2) {
            RoomBank b = doc.bank();
            b.clearAll();
            if (side >= 0) {
                Exit& e = b.room(0).exits[static_cast<std::size_t>(side)];
                e.present = true;
                e.destination = 1;
                e.position = static_cast<u8>(along);
            }
            Rom out = doc.baseRom();
            if (!encodeRoomBank(b, out, &err)) {
                std::printf("%s\n", err.c_str());
                return 1;
            }
            const std::vector<u8> prg(out.bytes().begin() + Rom::kHeaderSize, out.bytes().end());
            const RoomRender r = rr.render(0, prg);
            std::printf("exit %-7s along %d: Shadax at %3d,%3d,%3d\n", side < 0 ? "none" : exitSideName(static_cast<ExitSide>(side)), along,
                        r.player[0], r.player[1], r.player[2]);
            CHECK(r.ok && r.player[0] == 8 && r.player[1] == 8);
            if (side < 0) break;
        }
    }
    std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
