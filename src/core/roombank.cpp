#include "core/roombank.hpp"

#include <algorithm>
#include <cstdio>
#include <map>

namespace sol {

namespace {
std::string hex4(unsigned v) {
    char buf[8];
    std::snprintf(buf, sizeof buf, "$%04X", v);
    return buf;
}
}  // namespace

std::vector<int> RoomBank::aliasesOf(int id) const {
    std::vector<int> ids;
    const int idx = idToRoom[static_cast<std::size_t>(id)];
    for (int i = 0; i < RoomBankLayout::kRoomCount; ++i)
        if (idToRoom[static_cast<std::size_t>(i)] == idx) ids.push_back(i);
    return ids;
}

std::size_t RoomBank::dropRawChunks() {
    std::size_t freed = 0;
    layout.erase(std::remove_if(layout.begin(), layout.end(),
                                [&](const Chunk& c) {
                                    if (auto* raw = std::get_if<RawChunk>(&c)) {
                                        freed += raw->bytes.size();
                                        return true;
                                    }
                                    return false;
                                }),
                 layout.end());
    return freed;
}

Room blankRoom() {
    Room r;
    r.palette = {0x27, 0x17, 0x37};
    r.size = 0x18;  // 3x3
    return r;
}

void RoomBank::clearAll() {
    rooms.assign(RoomBankLayout::kRoomCount, blankRoom());
    layout.clear();
    for (int i = 0; i < RoomBankLayout::kRoomCount; ++i) {
        idToRoom[static_cast<std::size_t>(i)] = i;
        layout.emplace_back(RoomChunk{i});
    }
    if (routes.loaded) {
        routes.bodies.assign(kRouteCount, {});
        for (int i = 0; i < kRouteCount; ++i) routes.routeToBody[static_cast<std::size_t>(i)] = i;
    }
    triggers.exits.clear();
    triggers.objects.clear();
    triggers.staff5Room = triggers.staff6Room = kNoRoom;
    clearDemos(demos);
    if (teleporters.loaded) teleporters.entries.clear();
}

std::size_t RoomBank::usedBytes() const {
    std::size_t n = 0;
    for (const auto& c : layout) {
        if (auto* rc = std::get_if<RoomChunk>(&c))
            n += rooms[static_cast<std::size_t>(rc->roomIndex)].encodedSize();
        else
            n += std::get<RawChunk>(c).bytes.size();
    }
    return n;
}

bool decodeRoomBank(const Rom& rom, RoomBank& out, std::string* error) {
    using L = RoomBankLayout;
    const int bank = Rom::kRoomBank;
    out = RoomBank{};

    std::array<u16, L::kRoomCount> ptr{};
    std::map<u16, int> addrToIndex;  // sorted by address
    for (int i = 0; i < L::kRoomCount; ++i) {
        ptr[static_cast<std::size_t>(i)] = static_cast<u16>(rom.read(bank, static_cast<u16>(L::kPtrLo + i)) |
                                                            (rom.read(bank, static_cast<u16>(L::kPtrHi + i)) << 8));
        const u16 p = ptr[static_cast<std::size_t>(i)];
        if (p < L::kRegionStart || p >= L::kRegionEnd) {
            if (error) *error = "room pointer " + std::to_string(i) + " = " + hex4(p) + " outside room region";
            return false;
        }
        addrToIndex.emplace(p, 0);
    }

    u16 cursor = L::kRegionStart;
    for (auto& [addr, index] : addrToIndex) {
        if (addr < cursor) {
            if (error) *error = "overlapping room data at " + hex4(addr);
            return false;
        }
        if (addr > cursor) {
            RawChunk raw;
            raw.originalAddr = cursor;
            for (u16 a = cursor; a < addr; ++a) raw.bytes.push_back(rom.read(bank, a));
            out.layout.emplace_back(std::move(raw));
        }
        u16 end = 0;
        auto room = decodeRoom(rom, bank, addr, &end, error);
        if (!room) return false;
        index = static_cast<int>(out.rooms.size());
        out.rooms.push_back(std::move(*room));
        out.layout.emplace_back(RoomChunk{index});
        cursor = end;
    }
    if (cursor > L::kRegionEnd) {
        if (error) *error = "last room runs past region end (" + hex4(cursor) + ")";
        return false;
    }
    if (cursor < L::kRegionEnd) {
        RawChunk raw;
        raw.originalAddr = cursor;
        for (u16 a = cursor; a < L::kRegionEnd; ++a) raw.bytes.push_back(rom.read(bank, a));
        out.layout.emplace_back(std::move(raw));
    }
    for (int i = 0; i < L::kRoomCount; ++i)
        out.idToRoom[static_cast<std::size_t>(i)] = addrToIndex.at(ptr[static_cast<std::size_t>(i)]);
    out.credits = readCreditTable(rom);
    out.routes = readClimberRoutes(rom);
    out.triggers = readTriggerTables(rom);
    out.demos = readDemos(rom);
    out.teleporters = readTeleporters(rom);
    out.texts = readTexts(rom);
    out.extras = readExtras(rom);
    return true;
}

bool encodeRoomBank(const RoomBank& bank, Rom& rom, std::string* error) {
    using L = RoomBankLayout;
    const int b = Rom::kRoomBank;

    std::vector<u8> blob;
    std::vector<long> roomAddr(bank.rooms.size(), -1);
    for (const auto& c : bank.layout) {
        if (auto* rc = std::get_if<RoomChunk>(&c)) {
            roomAddr[static_cast<std::size_t>(rc->roomIndex)] = static_cast<long>(L::kRegionStart + blob.size());
            auto bytes = encodeRoom(bank.rooms[static_cast<std::size_t>(rc->roomIndex)]);
            blob.insert(blob.end(), bytes.begin(), bytes.end());
        } else {
            const auto& raw = std::get<RawChunk>(c).bytes;
            blob.insert(blob.end(), raw.begin(), raw.end());
        }
    }
    if (blob.size() > L::capacity()) {
        if (error)
            *error = "room data needs " + std::to_string(blob.size()) + " bytes but only " +
                     std::to_string(L::capacity()) + " are available";
        return false;
    }
    for (int i = 0; i < L::kRoomCount; ++i) {
        const long a = roomAddr[static_cast<std::size_t>(bank.idToRoom[static_cast<std::size_t>(i)])];
        if (a < 0) {
            if (error) *error = "room ID " + std::to_string(i) + " refers to a room missing from the layout";
            return false;
        }
    }

    {
        Rom probe = rom;  // check the routes fit before touching the ROM
        if (!writeClimberRoutes(probe, bank.routes, error)) return false;
        if (!writeTriggerTables(probe, bank.triggers, error)) return false;
        if (!writeDemos(probe, bank.demos, error)) return false;
        if (!writeTeleporters(probe, bank.teleporters, error)) return false;
        if (!writeTexts(probe, bank.texts, error)) return false;
        if (!writeExtras(probe, bank.extras, error)) return false;
    }
    writeTexts(rom, bank.texts, nullptr);
    writeExtras(rom, bank.extras, nullptr);
    writeClimberRoutes(rom, bank.routes, nullptr);
    writeTriggerTables(rom, bank.triggers, nullptr);
    writeDemos(rom, bank.demos, nullptr);
    writeTeleporters(rom, bank.teleporters, nullptr);
    for (std::size_t i = 0; i < L::capacity(); ++i)
        rom.write(b, static_cast<u16>(L::kRegionStart + i), i < blob.size() ? blob[i] : 0xFF);
    writeCreditTable(rom, bank.credits);
    for (int i = 0; i < L::kRoomCount; ++i) {
        const auto a = static_cast<u16>(roomAddr[static_cast<std::size_t>(bank.idToRoom[static_cast<std::size_t>(i)])]);
        rom.write(b, static_cast<u16>(L::kPtrLo + i), static_cast<u8>(a & 0xFF));
        rom.write(b, static_cast<u16>(L::kPtrHi + i), static_cast<u8>(a >> 8));
    }
    return true;
}

}  // namespace sol
