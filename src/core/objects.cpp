#include "core/objects.hpp"

#include <cstring>

#include "core/climber_routes.hpp"

namespace sol {

#include "core/object_names.inc"

const char* objectName(u8 id) { return kObjectNames[id]; }
bool objectPlaceable(u8 id) { return kObjectPlaceable[id]; }

ObjectInfo objectInfo(const Rom& rom, u8 id) {
    ObjectInfo o;
    auto is = [&](std::initializer_list<int> ids) {
        for (int i : ids)
            if (i == id) return true;
        return false;
    };
    // Movement (handlers tbl_9EA3/9EE5, bank 0).
    if (is({0x04, 0x05, 0x0A, 0x0B, 0x26, 0x2F, 0x32, 0x35})) o.move = ObjMove::Random, o.label = "?";
    else if (id == 0x03) o.move = ObjMove::RandomOnWall, o.label = "?";
    else if (id == 0x01) o.move = ObjMove::TurnCW;
    else if (id == 0x02) o.move = ObjMove::TurnCCW;
    else if (is({0x0C, 0x0D, 0x0E, 0x27, 0x30, 0x33, 0x36, 0x06})) o.move = ObjMove::BackForth;
    else if (id == 0x1A) o.move = ObjMove::BackForth, o.zGravity = true;
    else if (is({0x0F, 0x10, 0x11, 0x12, 0x28, 0x31, 0x34, 0x37})) o.move = ObjMove::Chase, o.label = "!";
    else if ((id >= 0x1C && id <= 0x23) || (id >= 0x38 && id <= 0x41)) o.move = ObjMove::Climber;
    else if (id == 0x07) o.move = ObjMove::FallWhenStood, o.zGravity = true;
    else if (id == 0x09) o.move = ObjMove::FallWhenStood, o.zGravity = true, o.movesBackForthToo = true;
    else if (id == 0x13 || id == 0x1B) o.move = ObjMove::Pushable, o.label = "push", o.zGravity = id == 0x1B;
    else if (id == 0x25) o.move = ObjMove::Spinner;

    // Up/down movers: Z limits loaded by the handlers before bra_A046_up_down_ai (LDA top / LDY bottom).
    struct Range {
        int id, bottom, top;
    };
    static constexpr Range kRanges[] = {
        {0x14, 0x10, 0x24}, {0x15, 0x20, 0x38}, {0x17, 0x10, 0x20}, {0x18, 0x20, 0x30},
        {0x19, 0x30, 0x40}, {0x08, 0x08, 0x40}, {0x16, 0x08, 0x2C}, {0x24, 0x14, 0x2C},
    };
    for (const auto& r : kRanges)
        if (r.id == id) {
            o.move = ObjMove::UpDown;
            o.zBottom = r.bottom;
            o.zTop = r.top;
        }

    if (o.move == ObjMove::Climber) o.route = rom.read(0, static_cast<u16>(addrOf(0, 0x9C21) - 1 + id));

    // Items.
    char buf[32];
    if (id >= 0xD5 && id <= 0xDA) {
        std::snprintf(buf, sizeof buf, "Staff %d", id - 0xD5 + 1);
        o.label = buf;
        o.unique = ObjUnique::Item;
    } else if (id >= 0xD1 && id <= 0xD4) {
        static const char* const kKeys[] = {"Key TL", "Key TR", "Key BL", "Key BR"};
        o.label = kKeys[id - 0xD1];
    } else if (id == 0x29 || id == 0x2B || id == 0x2D) {
        std::snprintf(buf, sizeof buf, "Det %d", (id - 0x29) / 2 + 1);
        o.label = buf;
    } else if (id == 0x2A || id == 0x2C || id == 0x2E) {
        std::snprintf(buf, sizeof buf, "Det %d used", (id - 0x2A) / 2 + 1);
        o.label = buf;
    } else if (id >= 0xEB && id <= 0xF2) {
        o.creditIndex = id - 0xEB;
        std::snprintf(buf, sizeof buf, "Credit %d", o.creditIndex + 1);
        o.label = buf;
        o.unique = ObjUnique::Credit;
    } else if (id >= 0xC0 && id <= 0xCF) {
        std::snprintf(buf, sizeof buf, "Hat %d", id - 0xC0 + 1);
        o.label = buf;
        o.unique = ObjUnique::Item;
    } else if (id >= 0xDB && id <= 0xEA) {
        const char* n = objectName(id);
        o.label = std::strstr(n, "ellow") ? "Potion Y" : std::strstr(n, "lue") ? "Potion B"
                : std::strstr(n, "reen") ? "Potion G" : "Potion P";
        o.unique = ObjUnique::Item;
    } else if (id == 0xD0) {
        o.label = "Boots";
        o.unique = ObjUnique::Item;
    } else if (id >= 0x80 && id <= 0x84) {
        o.label = "Pick-up";
    }

    // Items, blocks, crystal balls, spike balls and moving blocks: the direction is not used.
    o.showDirection = !(is({0x07, 0x13, 0x1B, 0xD0}) || (id >= 0x80 && id <= 0x84) || (id >= 0x29 && id <= 0x2E) ||
                        (id >= 0xC0 && id <= 0xCF) || (id >= 0xD1 && id <= 0xF2) || o.move == ObjMove::UpDown);
    return o;
}

std::string objectMapLabel(u8 id) {
    auto numbered = [](char c, int n) { return std::string(1, c) + std::to_string(n); };
    if (id >= 0xC0 && id <= 0xCF) return numbered('H', id - 0xC0 + 1);  // 15 and 16: the unused hats
    if (id == 0xD0) return "MB";
    if (id >= 0xD1 && id <= 0xD4) return numbered('K', id - 0xD1 + 1);
    if (id >= 0xD5 && id <= 0xDA) return numbered('S', id - 0xD5 + 1);
    if (id >= 0xDB && id <= 0xEA) {
        auto colour = [](int i) {
            const char* n = objectName(static_cast<u8>(i));
            return n[0];  // Yellow, Blue, Green or Purple potion
        };
        const char c = colour(id);
        int n = 0;
        for (int i = 0xDB; i <= id; ++i) n += colour(i) == c;
        return numbered(c, n);
    }
    if (id >= 0xEB && id <= 0xF2) return numbered('C', id - 0xEB + 1);
    if (id == 0x29 || id == 0x2B || id == 0x2D) return numbered('D', (id - 0x29) / 2 + 1);
    return {};
}

std::vector<RouteStep> climberRoute(const Rom& rom, int route) {
    std::vector<RouteStep> steps;
    if (route < 0 || route >= 0x12) return steps;
    const RouteSites s = routeSites(rom);
    const int b = s.bank;
    const u16 addr = static_cast<u16>(rom.read(b, static_cast<u16>(s.ptrLo + route)) |
                                      (rom.read(b, static_cast<u16>(s.ptrHi + route)) << 8));
    for (int k = 0; k < 32; ++k) {
        const u8 v = rom.read(b, static_cast<u16>(addr + k));
        if (v == 0xFF) break;
        steps.push_back({(v >> 5) & 3, (v & 0x1F) * 4});
    }
    return steps;
}

}  // namespace sol
