#pragma once
// FCEUX input movies (.fm2): the frames' controller 1 input, and the RAM of the savestate a movie
// starts from (when it has one). Format: https://fceux.com/web/help/fm2.html
#include <string>
#include <vector>

#include "core/rom.hpp"

namespace sol {

struct Fm2Movie {
    // Controller 1 per frame, in the game's ram_buttons order: $01 right, $02 left, $04 down,
    // $08 up, $10 Start, $20 Select, $40 B, $80 A.
    std::vector<u8> frames;
    bool fromSavestate = false;
    std::vector<u8> ram;  // 2 KB of the savestate's RAM, when it could be read
    int resets = 0;       // frames with a reset/power command (not supported)
    std::string romFilename;

    bool hasRam() const { return ram.size() == 0x800; }
    // From the savestate RAM (-1 when unknown): room, exit Shadax entered by (1 SW, 2 SE, 4 NE, 8 NW),
    // his X/Y/Z and frames since the room was entered (ram_frm_cnt $21, counts 0-255).
    int room() const { return hasRam() ? ram[0x15] : -1; }
    int exit() const { return hasRam() ? ram[0x0768] : -1; }
    int x() const { return hasRam() ? ram[0x2D] : -1; }
    int y() const { return hasRam() ? ram[0x31] : -1; }
    int z() const { return hasRam() ? ram[0x35] : -1; }
    int framesInRoom() const { return hasRam() ? ram[0x21] : -1; }
};

bool parseFm2(const std::string& text, Fm2Movie& out, std::string* error);
bool readFm2(const std::string& path, Fm2Movie& out, std::string* error);

}  // namespace sol
