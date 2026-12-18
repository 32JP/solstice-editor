#include "core/objects.hpp"

#include <cstdio>

#include "core/climber_routes.hpp"

namespace sol {

#include "core/object_names.inc"

namespace {
int hatNumber(u8 id) { return itemIndex(id) + 1; }
}  // namespace

std::string objectName(u8 id, const ObjectEdits& e) {
    const ObjectEdits& o = originalObjectEdits();
    const std::string name = kObjectNames[id];
    if (isSpikeBall(id)) {
        const auto i = static_cast<std::size_t>(moverIndex(id));
        const ZRange& r = e.ranges[i];
        if (r == o.ranges[i]) return name;
        char buf[80];
        const int d = r.top - r.bottom;
        std::snprintf(buf, sizeof buf, "Moving spike ball (%g block%s, %d-%d Z-pos)", d / 8.0, d == 8 ? "" : "s", r.bottom, r.top);
        return buf;
    }
    if (const int i = itemIndex(id); i >= 0) {
        const ItemKind k = e.items[static_cast<std::size_t>(i)];
        if (k == o.items[static_cast<std::size_t>(i)]) return name;
        return k == ItemKind::Hat ? "Hat " + std::to_string(hatNumber(id)) : itemKindName(k);
    }
    if (const int i = climberIndex(id); i >= 0) {
        const ClimberLook l = e.climbers[static_cast<std::size_t>(i)];
        if (l == o.climbers[static_cast<std::size_t>(i)]) return name;
        return name.substr(0, name.rfind(' ') + 1) + climberLookName(l);  // "(Room specif) Wall climber Troll"
    }
    return name;
}
bool objectPlaceable(u8 id) { return kObjectPlaceable[id]; }

ObjectInfo objectInfo(const Rom& rom, u8 id) { return objectInfo(rom, id, readObjectEdits(rom)); }

ObjectInfo objectInfo(const Rom& rom, u8 id, const ObjectEdits& e) {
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
    if (const int i = moverIndex(id); i >= 0) {
        o.move = ObjMove::UpDown;
        o.zBottom = e.ranges[static_cast<std::size_t>(i)].bottom;
        o.zTop = e.ranges[static_cast<std::size_t>(i)].top;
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
    } else if (const int i = itemIndex(id); i >= 0) {
        const ItemKind k = e.items[static_cast<std::size_t>(i)];
        if (k == ItemKind::Hat) std::snprintf(buf, sizeof buf, "Hat %d", hatNumber(id));
        else std::snprintf(buf, sizeof buf, "Potion %c", itemKindName(k)[0]);
        o.label = buf;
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

std::string objectMapLabel(u8 id, const ObjectEdits& e) {
    auto numbered = [](char c, int n) { return std::string(1, c) + std::to_string(n); };
    if (const int index = itemIndex(id); index >= 0) {
        const ItemKind k = e.items[static_cast<std::size_t>(index)];
        if (k == ItemKind::Hat) return numbered('H', hatNumber(id));  // 15 and 16: the unused hats
        int n = 0;
        for (int step = 0; step < kItemCount; ++step) {
            const int i = (step + 16) % kItemCount;  // $DB-$EA, then $C0-$CF
            n += e.items[static_cast<std::size_t>(i)] == k;
            if (i == index) break;
        }
        return numbered(itemKindName(k)[0], n);  // Yellow, Blue, Green or Purple potion
    }
    if (id == 0xD0) return "MB";
    if (id >= 0xD1 && id <= 0xD4) return numbered('K', id - 0xD1 + 1);
    if (id >= 0xD5 && id <= 0xDA) return numbered('S', id - 0xD5 + 1);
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
