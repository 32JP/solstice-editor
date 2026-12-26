// RoomRenderer::renderScreen: the game's still screens (cut-scenes, game over, item pictures, title credits ...), drawn by
// the game's own routines from the room-entry snapshot.
#include "core/patches.hpp"
#include "core/roombank.hpp"
#include "render/room_renderer.hpp"

namespace sol {

namespace {
// Bank 0: where each screen starts, and where it waits once it is drawn and faded in.
constexpr RomAddr kCutsceneScreen{0, 0x86F5}, kCutsceneShown{0, 0x8769};     // sub_86F5_show_static_screen, X = the screen
constexpr RomAddr kGameOverScreen{0, 0xBF12}, kGameOverShown{0, 0xBF3A};     // sub_BF12_game_over_screen
constexpr RomAddr kContinueScreen{0, 0xBF5E}, kContinueShown{0, 0xBF88};     // sub_BF5E_continue_screen (after the game over screen)
constexpr RomAddr kPickedItem{0, 0x8A7D}, kItemShown{0, 0x8AF4};             // the big picture, and the whole staff
constexpr RomAddr kTitleScreen{0, 0xBD0E}, kTitleShown{0, 0xBDCF};           // sub_BD0E_title_screen
constexpr RomAddr kTheEndScreen{0, 0x833D}, kTheEndShown{0, 0x837D};         // after the ending's last scene
}  // namespace

ScreenRender RoomRenderer::renderScreen(GameScreen screen, int index, const std::vector<std::uint8_t>& prg) const {
    ScreenRender out;
    if (!ready_ || (!prg.empty() && prg.size() != snapshot_.prg().size())) return out;
    emu::Nes nes = snapshot_;
    if (!prg.empty()) {
        nes.prg() = prg;
        removeVisibleBuild(nes.prg());
    }
    nes.poke(0x07A9, 1);  // ram_07A9_fade_delay: fade in quickly
    auto runTo = [&](u16 from, u16 shown) {
        nes.cpu().pc = from;
        nes.setBreakpoint(0, shown);
        for (int f = 0; f < 300 && !nes.breakpointHit(); ++f)
            if (!nes.runFrame() && !nes.breakpointHit()) return false;
        const bool hit = nes.breakpointHit();
        nes.clearBreakpoint();
        return hit;
    };
    bool ok = false;
    switch (screen) {
        case GameScreen::Cutscene:
            nes.cpu().x = static_cast<std::uint8_t>(index);
            ok = runTo(kCutsceneScreen, kCutsceneShown);
            break;
        case GameScreen::GameOver: ok = runTo(kGameOverScreen, kGameOverShown); break;
        case GameScreen::Continue:
            nes.poke(0x079F, 0x07);  // ram_credits: three left
            nes.poke(0x07B9, 0x00);  // ram_07B9_used_credits
            ok = runTo(kGameOverScreen, kGameOverShown) && runTo(kContinueScreen, kContinueShown);
            break;
        case GameScreen::Item:
        case GameScreen::Staff: {
            int pieces = 0;
            if (screen == GameScreen::Staff) index = 0x1A, pieces = 6;
            else if (index >= 0x15 && index <= 0x19) pieces = index - 0x14;  // the picture goes by how many there are
            nes.poke(0x0795, static_cast<std::uint8_t>((1 << pieces) - 1));  // ram_staff_pieces
            nes.poke(0x078A, static_cast<std::uint8_t>(0xC0 + index));       // ram_078A_picked_item
            ok = runTo(kPickedItem, kItemShown);
            break;
        }
        case GameScreen::Title:
            nes.poke(0x07A7, static_cast<std::uint8_t>(index));  // ram_07A7_title_page
            ok = runTo(kTitleScreen, kTitleShown);
            break;
        case GameScreen::TheEnd: ok = runTo(kTheEndScreen, kTheEndShown); break;
    }
    if (!ok) return out;
    for (int f = 0; f < 4; ++f)
        if (!nes.runFrame()) return out;
    nes.frameToRgba(out.image);
    out.ppu = nes.ppu();
    out.ntPage = nes.ntPage();
    // The same picture with every palette entry a colour of its own ($0100: the buffer the game copies to the PPU each
    // frame) tells which entries are visible.
    for (int k = 0; k < 32; ++k) nes.poke(static_cast<std::uint16_t>(0x0100 + k), static_cast<std::uint8_t>(k % 16 ? k : 0));
    for (int f = 0; f < 3; ++f)
        if (!nes.runFrame()) return out;
    for (std::uint8_t c : nes.ppu().frameBuffer) out.coloursUsed |= 1u << (c & 31);
    // The sprite and tile the screen split is timed with are a dot in colour 3 of a palette the picture does not use.
    if (screen == GameScreen::Cutscene || screen == GameScreen::Title || screen == GameScreen::TheEnd)
        for (int sub = 0; sub < 8; ++sub)
            if (((out.coloursUsed >> (sub * 4 + 1)) & 7) == 4) out.coloursUsed &= ~(7u << (sub * 4 + 1));
    out.ok = (out.ppu.mask & 0x18) != 0;
    return out;
}

}  // namespace sol
