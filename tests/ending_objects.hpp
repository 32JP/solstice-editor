#pragma once
// Document leaves the ending room's unused objects out when it opens a ROM (RoomBank::dropCutsceneObjects), so a ROM it
// builds without any edits is not the opened one but this.
#include "core/roombank.hpp"

inline sol::Rom withoutEndingObjects(const sol::Rom& rom) {
    sol::Rom out = rom;
    sol::RoomBank bank;
    if (sol::decodeRoomBank(rom, bank, nullptr)) {
        bank.dropCutsceneObjects();
        sol::encodeRoomBank(bank, out, nullptr);
    }
    return out;
}
