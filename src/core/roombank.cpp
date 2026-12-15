#include "core/roombank.hpp"

#include <algorithm>
#include <cstdio>
#include <map>

#include "core/expand.hpp"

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

std::vector<std::string> RoomBank::tablesNotFound() const {
    std::vector<std::string> out;
    if (!creditsLoaded) out.emplace_back("credit checkpoints");
    if (!routes.loaded) out.emplace_back("climber routes");
    if (!triggers.loaded) out.emplace_back("key/detonator rules");
    if (!demos.loaded) out.emplace_back("gameplay demos");
    if (!teleporters.loaded) out.emplace_back("teleporters");
    if (!texts.loaded) out.emplace_back("texts");
    if (!extras.valuesOk) out.emplace_back("lives and potions");
    if (!extras.palettesOk) out.emplace_back("palettes");
    if (!extras.presentsOk) out.emplace_back("title logo");
    if (!extras.cheatOk) out.emplace_back("cheat code");
    return out;
}

std::vector<RoomRegion> roomRegions(const Rom& rom) {
    std::vector<RoomRegion> out = {{RoomBankLayout::kRegionStart, RoomBankLayout::kRegionEnd}};
    if (tablesInBank4(rom)) out.push_back({kRoomRegion2Start, kRoomRegion2End});
    return out;
}

std::size_t roomDataCapacity(const Rom& rom) {
    std::size_t n = 0;
    for (const auto& r : roomRegions(rom)) n += r.size();
    return n;
}

bool decodeRoomBank(const Rom& rom, RoomBank& out, std::string* error) {
    using L = RoomBankLayout;
    const int bank = Rom::kRoomBank;
    out = RoomBank{};

    // The game must read the rooms where the editor writes them: the pointer tables at $8000/$80FD (used at
    // $FECC/$FED1, which never move), and the region ending where the intro room starts: bank 0
    // sub_A73E_load_intro_room (LDA #<$E56F, STA $16, LDA #>$E56F, STA $17), looked for in the whole bank
    // because other code may have moved it. A ROM whose code differs there is refused rather than written over.
    {
        const bool ptrs = rom.read(bank, 0xFECC) == 0xBD && rom.read16(bank, 0xFECD) == L::kPtrLo &&
                          rom.read(bank, 0xFED1) == 0xBD && rom.read16(bank, 0xFED2) == L::kPtrHi;
        const u8 introLoader[] = {0xA9, lo(L::kRegionEnd), 0x85, 0x16, 0xA9, hi(L::kRegionEnd), 0x85, 0x17};
        bool end = false;
        long introAt = -1;  // where this ROM's loader has the intro room, for the message
        for (unsigned a = 0x8000; !end && a + sizeof introLoader <= 0x10000; ++a) {
            end = true;
            for (unsigned k = 0; k < sizeof introLoader; ++k) {
                const u8 v = rom.read(0, static_cast<u16>(a + k));
                if (v == introLoader[k]) continue;
                end = false;
                if (k != 1 && k != 5) break;  // the operands may differ
            }
            if (!end && introAt < 0 && rom.read(0, static_cast<u16>(a)) == 0xA9 && rom.read(0, static_cast<u16>(a + 2)) == 0x85 &&
                rom.read(0, static_cast<u16>(a + 3)) == 0x16 && rom.read(0, static_cast<u16>(a + 4)) == 0xA9 &&
                rom.read(0, static_cast<u16>(a + 6)) == 0x85 && rom.read(0, static_cast<u16>(a + 7)) == 0x17)
                introAt = rom.read(0, static_cast<u16>(a + 1)) | (rom.read(0, static_cast<u16>(a + 5)) << 8);
        }
        if (!ptrs || !end) {
            if (error)
                *error = std::string("the room data is not where the original game has it (") +
                         (!ptrs ? "the room pointer code at bank 3 $FECC differs"
                                : "the intro room is " + (introAt >= 0 ? "at " + hex4(static_cast<unsigned>(introAt)) : std::string("not found")) +
                                      ", the original game has it at " + hex4(L::kRegionEnd) + " in bank 3, where the rooms end") +
                         "). This ROM's code was changed, so the editor does not open it: rooms written into it would "
                         "overwrite other data. If it was built from a disassembly, open that folder instead (File > Open "
                         "disassembly folder)";
            return false;
        }
    }

    const std::vector<RoomRegion> regions = roomRegions(rom);
    std::array<u16, L::kRoomCount> ptr{};
    std::map<u16, int> addrToIndex;  // sorted by address
    for (int i = 0; i < L::kRoomCount; ++i) {
        ptr[static_cast<std::size_t>(i)] = static_cast<u16>(rom.read(bank, static_cast<u16>(L::kPtrLo + i)) |
                                                            (rom.read(bank, static_cast<u16>(L::kPtrHi + i)) << 8));
        const u16 p = ptr[static_cast<std::size_t>(i)];
        bool inside = false;
        for (const auto& r : regions) inside = inside || (p >= r.start && p < r.end);
        if (!inside) {
            if (error) *error = "room pointer " + std::to_string(i) + " = " + hex4(p) + " outside room region";
            return false;
        }
        addrToIndex.emplace(p, 0);
    }

    // Each region in address order: rooms, the bytes between them, and its rest. The first region's rest is kept
    // (byte for byte, as before there was a second); the second's only when it is not all $FF.
    for (std::size_t ri = 0; ri < regions.size(); ++ri) {
        const RoomRegion& reg = regions[ri];
        u16 cursor = reg.start;
        for (auto it = addrToIndex.lower_bound(reg.start); it != addrToIndex.end() && it->first < reg.end; ++it) {
            const u16 addr = it->first;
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
            it->second = static_cast<int>(out.rooms.size());
            out.rooms.push_back(std::move(*room));
            out.layout.emplace_back(RoomChunk{it->second});
            cursor = end;
        }
        if (cursor > reg.end) {
            if (error) *error = "last room runs past region end (" + hex4(cursor) + ")";
            return false;
        }
        if (cursor < reg.end) {
            RawChunk raw;
            raw.originalAddr = cursor;
            bool allFF = true;
            for (u16 a = cursor; a < reg.end; ++a) {
                raw.bytes.push_back(rom.read(bank, a));
                allFF = allFF && raw.bytes.back() == 0xFF;
            }
            if (ri == 0 || !allFF) out.layout.emplace_back(std::move(raw));
        }
    }
    out.capacity = roomDataCapacity(rom);
    for (int i = 0; i < L::kRoomCount; ++i)
        out.idToRoom[static_cast<std::size_t>(i)] = addrToIndex.at(ptr[static_cast<std::size_t>(i)]);
    out.creditsLoaded = creditTableFound(rom);
    if (out.creditsLoaded) out.credits = readCreditTable(rom);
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

    // Each piece into the first region with room for it.
    const std::vector<RoomRegion> regions = roomRegions(rom);
    std::vector<std::vector<u8>> blob(regions.size());
    std::vector<long> roomAddr(bank.rooms.size(), -1);
    for (const auto& c : bank.layout) {
        const RoomChunk* rc = std::get_if<RoomChunk>(&c);
        const std::vector<u8> bytes = rc ? encodeRoom(bank.rooms[static_cast<std::size_t>(rc->roomIndex)]) : std::get<RawChunk>(c).bytes;
        std::size_t ri = 0;
        while (ri < regions.size() && blob[ri].size() + bytes.size() > regions[ri].size()) ++ri;
        if (ri == regions.size()) {
            if (error) {
                const std::size_t cap = roomDataCapacity(rom), used = bank.usedBytes();
                *error = used > cap ? "room data needs " + std::to_string(used) + " bytes but only " + std::to_string(cap) + " are available"
                                    : "room data does not fit: " + std::to_string(cap - used) +
                                          " bytes are free, but split between the room data regions";
            }
            return false;
        }
        if (rc) roomAddr[static_cast<std::size_t>(rc->roomIndex)] = static_cast<long>(regions[ri].start + blob[ri].size());
        blob[ri].insert(blob[ri].end(), bytes.begin(), bytes.end());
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
    for (std::size_t ri = 0; ri < regions.size(); ++ri)
        for (std::size_t i = 0; i < regions[ri].size(); ++i)
            rom.write(b, static_cast<u16>(regions[ri].start + i), i < blob[ri].size() ? blob[ri][i] : 0xFF);
    if (bank.creditsLoaded) writeCreditTable(rom, bank.credits);
    for (int i = 0; i < L::kRoomCount; ++i) {
        const auto a = static_cast<u16>(roomAddr[static_cast<std::size_t>(bank.idToRoom[static_cast<std::size_t>(i)])]);
        rom.write(b, static_cast<u16>(L::kPtrLo + i), static_cast<u8>(a & 0xFF));
        rom.write(b, static_cast<u16>(L::kPtrHi + i), static_cast<u8>(a >> 8));
    }
    return true;
}

}  // namespace sol
