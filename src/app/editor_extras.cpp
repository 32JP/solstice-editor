// Tools > Extras: starting & continue values, misc. palettes, the "CSG Imagesoft Inc. presents" screen's
// tilemap and the pause menu cheat (core/extras.hpp); optional game changes (core/patches.hpp).
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <string>

#include "app/editor_app.hpp"
#include "app/widgets.hpp"
#include "core/extras.hpp"
#include "core/patches.hpp"
#include "imgui.h"

namespace sol {

namespace {

const ImVec4 kRed(1, 0.4f, 0.4f, 1), kAmber(1, 0.8f, 0.3f, 1);
constexpr float kLabelW = 170;

// Colours 1-3 of sub-palette `sub` of a 32-byte palette.
bool paletteRow(const char* label, u8* pal, int sub, const char* tip = nullptr) {
    bool changed = false;
    ImGui::PushID(pal);
    ImGui::PushID(sub);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    if (tip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
    ImGui::SameLine(kLabelW);
    for (int k = 1; k <= 3; ++k) {
        if (k > 1) ImGui::SameLine();
        ImGui::PushID(k);
        changed |= ui::nesColorPicker("c", pal[sub * 4 + k]);
        ImGui::PopID();
    }
    ImGui::SameLine();
    ImGui::TextDisabled("$%02X $%02X $%02X", pal[sub * 4 + 1], pal[sub * 4 + 2], pal[sub * 4 + 3]);
    ImGui::PopID();
    ImGui::PopID();
    return changed;
}

// The backdrop colour: byte 0, and byte 16 (its mirror, written last, so the one the PPU keeps).
bool backgroundRow(u8* pal) {
    ImGui::PushID(pal);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Background");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The screen's backdrop colour (bytes 0 and 16 of the table).");
    ImGui::SameLine(kLabelW);
    u8 c = pal[16];
    const bool changed = ui::nesColorPicker("c", c);
    if (changed) pal[0] = pal[16] = c;
    ImGui::SameLine();
    ImGui::TextDisabled("$%02X", c);
    ImGui::PopID();
    return changed;
}

void drawTile(ImDrawList* dl, const Rom& rom, int t, ImVec2 o, float scale, const u8* pal4, bool opaque) {
    std::array<u8, 64> px{};
    if (!presentsGlyph(rom, t, px)) return;
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8;) {
            const u8 p = px[static_cast<std::size_t>(y * 8 + x)];
            int run = 1;
            while (x + run < 8 && px[static_cast<std::size_t>(y * 8 + x + run)] == p) ++run;
            if (p || opaque)
                dl->AddRectFilled(ImVec2(o.x + x * scale, o.y + y * scale), ImVec2(o.x + (x + run) * scale, o.y + (y + 1) * scale),
                                  ImGui::ColorConvertFloat4ToU32(ui::nesColor(pal4[p])));
            x += run;
        }
}

// The presents screen: which sub-palette each nametable row uses (the attributes the game writes:
// $23D8-$23DF = $05, $23E0-$23E7 = $0A, the rest 0).
int presentsSubPalette(int row) {
    if (row == 12 || row == 13) return 1;
    if (row == 16 || row == 17) return 2;
    return 0;
}

int cheatFilter(ImGuiInputTextCallbackData* d) {
    const int c = std::toupper(static_cast<int>(d->EventChar));
    if (c != 'B' && c != 'S' && c != ' ') return 1;
    d->EventChar = static_cast<ImWchar>(c);
    return 0;
}
bool g_cheatActive = false;
char g_cheatBuf[256];

}  // namespace

void EditorApp::drawExtrasWindow() {
    if (!showExtras_) return;
    ui::firstUseWindow(ImVec2(220, 70), ImVec2(980, 720));
    if (!ImGui::Begin("Extras", &showExtras_)) {
        ImGui::End();
        return;
    }
    GameExtras e = doc_.bank().extras;
    const Rom& rom = doc_.baseRom();
    bool changed = false;
    auto tabFlags = [&](int i) { return extrasTabRequest_ == i ? ImGuiTabItemFlags_SetSelected : 0; };
    auto unknownCode = [] {
        ui::textWrappedColored(kAmber, "This ROM's code here differs from the original game, so these values cannot be edited.");
    };
    auto note = [](const char* s) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 620);
        ImGui::TextDisabled("%s", s);
        ImGui::PopTextWrapPos();
    };
    auto field = [&](const char* label, u8& v, int lo, int hi, const char* tip) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);
        ImGui::SameLine(kLabelW + 60);
        ImGui::PushID(&v);
        const bool c = ui::intField("##v", v, lo, hi, 100);
        ImGui::PopID();
        if (tip) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", tip);
        }
        return c;
    };
    if (!extrasMessage_.empty()) ui::textWrappedColored(kRed, "%s", extrasMessage_.c_str());

    if (ImGui::BeginTabBar("extrastabs")) {
        // --- Starting & continue values
        if (ImGui::BeginTabItem("Starting & continue item values", nullptr, tabFlags(0))) {
            if (!e.valuesOk) {
                unknownCode();
            } else {
                ImGui::SeparatorText("New game");
                changed |= field("Potions", e.startPotions, 0, kPotionMax, "of each of the four potions (0-4)");
                changed |= field("Lives (hats)", e.startLives, 1, 99, "(1-99)");
                ImGui::SeparatorText("After a continue");
                changed |= field("Potions added", e.continuePotions, 0, kPotionMax, "to each potion, up to 4 (0-4)");
                changed |= field("Lives (hats)", e.continueLives, 1, 99, "(1-99)");
                ImGui::Spacing();
                note("The game adds the same number of potions when all six staff pieces are collected, so \"Potions added\" "
                     "changes that bonus too. A potion never goes above 4.");
                ui::textWrappedDisabled("Bank 0: $8D1B, $8D46 (sub_8D17_set_default_player_stats), $814C (sub_8145), $812B.");
            }
            ImGui::EndTabItem();
        }
        // --- Misc. palettes
        if (ImGui::BeginTabItem("Misc. palettes", nullptr, tabFlags(1))) {
            if (!e.palettesOk) {
                unknownCode();
            } else {
                ImGui::SeparatorText("Shadax (bank 0 tbl_B7D9)");
                changed |= paletteRow("Shadax", e.playerPal.data(), 4);
                note("The rest of this table (the room and other sprite palettes) is replaced by each room's own palette.");
                ImGui::SeparatorText("Pause menu (bank 0 tbl_B7F9)");
                changed |= backgroundRow(e.pausePal.data());
                static const char* const kPause[8] = {"Map", "Hats", "Staff pieces", "Green boxes",
                                                      "Blue potion", "Purple potion", "Yellow potion", "Green potion"};
                for (int s = 0; s < 8; ++s) changed |= paletteRow(kPause[s], e.pausePal.data(), s, s >= 4 ? "Sprite palette" : "Background palette");
                ImGui::SeparatorText("Intro & ending rooms (bank 0 tbl_86D5_intro_ending_room_palette)");
                note("Used instead of the room's own palette in the rooms of the opening and the ending.");
                changed |= backgroundRow(e.introPal.data());
                changed |= paletteRow("Room", e.introPal.data(), 0);
                static const char* const kIntro[4] = {"Demons", "Princess", "Shadax", "Teleport magic"};
                for (int s = 0; s < 4; ++s) changed |= paletteRow(kIntro[s], e.introPal.data(), 4 + s, "Sprite palette");
            }
            ImGui::EndTabItem();
        }
        // --- Presents screen
        if (ImGui::BeginTabItem("Presents screen tilemap", nullptr, tabFlags(2))) {
            if (!e.presentsOk) {
                unknownCode();
            } else {
                const float scale = 2.f;
                const auto& pal = extrasPresentsPal_ ? e.presentsPalAfter : e.presentsPal;
                ImGui::BeginGroup();
                ImGui::TextDisabled("Left click places the chosen tile, right click picks one. Shift + drag moves the sprite.");
                if (ImGui::RadioButton("Before \"presents\" fades in", extrasPresentsPal_ == 0)) extrasPresentsPal_ = 0;
                ImGui::SameLine();
                if (ImGui::RadioButton("After it (palettes below)", extrasPresentsPal_ == 1)) extrasPresentsPal_ = 1;
                ImDrawList* dl = ImGui::GetWindowDrawList();
                const ImVec2 o = ImGui::GetCursorScreenPos();
                const ImVec2 size(256 * scale, 240 * scale);
                dl->AddRectFilled(o, ImVec2(o.x + size.x, o.y + size.y), ImGui::ColorConvertFloat4ToU32(ui::nesColor(pal[16])));
                std::array<int, 32 * 30> cell;
                cell.fill(0);  // the game fills the nametable with tile 0
                for (const PresentsMap* m : {&e.logo, &e.presents})
                    for (int r = 0; r < m->rows; ++r)
                        for (int c = 0; c < m->width; ++c) {
                            const int a = m->ppu - 0x2000 + r * 32 + c;
                            if (a >= 0 && a < 32 * 30) cell[static_cast<std::size_t>(a)] = m->tiles[static_cast<std::size_t>(r * m->width + c)];
                        }
                for (int r = 0; r < 30; ++r)
                    for (int c = 0; c < 32; ++c) {
                        u8 p4[4];
                        const int sp = presentsSubPalette(r);
                        for (int k = 0; k < 4; ++k) p4[k] = k ? pal[static_cast<std::size_t>(sp * 4 + k)] : pal[16];
                        drawTile(dl, rom, cell[static_cast<std::size_t>(r * 32 + c)], ImVec2(o.x + c * 8 * scale, o.y + r * 8 * scale), scale, p4, false);
                    }
                // Outline the two tilemaps.
                for (const PresentsMap* m : {&e.logo, &e.presents}) {
                    const int r0 = (m->ppu - 0x2000) / 32, c0 = (m->ppu - 0x2000) % 32;
                    dl->AddRect(ImVec2(o.x + c0 * 8 * scale - 1, o.y + r0 * 8 * scale - 1),
                                ImVec2(o.x + (c0 + m->width) * 8 * scale + 1, o.y + (r0 + m->rows) * 8 * scale + 1), IM_COL32(255, 200, 60, 140));
                }
                // The sprite (one line below its OAM Y; sprite palette 0, colour 0 transparent).
                const bool spriteShown = e.spriteY < 0xEF;
                const ImVec2 sp0(o.x + e.spriteX * scale, o.y + (e.spriteY + 1) * scale);
                if (spriteShown) {
                    const u8 p4[4] = {pal[16], pal[17], pal[18], pal[19]};
                    dl->PushClipRect(o, ImVec2(o.x + size.x, o.y + size.y), true);
                    drawTile(dl, rom, e.spriteTile, sp0, scale, p4, false);
                    dl->AddRect(ImVec2(sp0.x - 1, sp0.y - 1), ImVec2(sp0.x + 8 * scale + 1, sp0.y + 8 * scale + 1), IM_COL32(90, 200, 255, 160));
                    dl->PopClipRect();
                }
                ImGui::InvisibleButton("screen", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
                {
                    const ImVec2 mp = ImGui::GetMousePos();
                    const int px = static_cast<int>((mp.x - o.x) / scale), py = static_cast<int>((mp.y - o.y) / scale);
                    static bool dragging = false;
                    static int grabX = 0, grabY = 0;
                    if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && ImGui::GetIO().KeyShift) {
                        dragging = true;
                        const bool onSprite = spriteShown && px >= e.spriteX && px < e.spriteX + 8 && py >= e.spriteY + 1 && py < e.spriteY + 9;
                        grabX = onSprite ? px - e.spriteX : 4;
                        grabY = onSprite ? py - (e.spriteY + 1) : 4;
                    }
                    if (dragging && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) dragging = false;
                    if (dragging) {
                        const u8 nx = static_cast<u8>(std::clamp(px - grabX, 0, 255)), ny = static_cast<u8>(std::clamp(py - grabY - 1, 0, 0xEE));
                        if (nx != e.spriteX || ny != e.spriteY) {
                            e.spriteX = nx;
                            e.spriteY = ny;
                            changed = true;
                        }
                        ImGui::SetTooltip("Sprite: X $%02X, Y $%02X", e.spriteX, e.spriteY);
                    } else if (ImGui::IsItemHovered()) {
                        const int c = std::clamp(px / 8, 0, 31), r = std::clamp(py / 8, 0, 29);
                        PresentsMap* hit = nullptr;
                        int idx = 0;
                        for (PresentsMap* m : {&e.logo, &e.presents}) {
                            const int mr = r - (m->ppu - 0x2000) / 32, mc = c - (m->ppu - 0x2000) % 32;
                            if (mr >= 0 && mr < m->rows && mc >= 0 && mc < m->width) hit = m, idx = mr * m->width + mc;
                        }
                        if (hit) {
                            u8& t = hit->tiles[static_cast<std::size_t>(idx)];
                            ImGui::SetTooltip("%s, row %d column %d: tile $%02X", hit == &e.logo ? "CSG Imagesoft Inc." : "presents", r, c, t);
                            const float x0 = o.x + c * 8 * scale, y0 = o.y + r * 8 * scale;
                            dl->AddRect(ImVec2(x0, y0), ImVec2(x0 + 8 * scale, y0 + 8 * scale), IM_COL32(255, 255, 255, 220));
                            if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::GetIO().KeyShift && t != extrasTile_) {
                                t = static_cast<u8>(extrasTile_);
                                changed = true;
                            }
                            if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) extrasTile_ = t;
                        } else {
                            ImGui::SetTooltip("Row %d column %d: outside the tilemaps (tile $00)", r, c);
                        }
                    }
                }
                dl->AddRect(o, ImVec2(o.x + size.x, o.y + size.y), IM_COL32(90, 90, 90, 255));
                ImGui::EndGroup();

                ImGui::SameLine();
                ImGui::BeginGroup();
                // Tiles.
                ImGui::SeparatorText("Tiles");
                {
                    const float ts = 3.f, cellW = 8 * ts + 4;
                    const int perRow = 11;
                    const ImVec2 to = ImGui::GetCursorScreenPos();
                    const u8 p4[4] = {pal[16], pal[5], pal[6], pal[7]};
                    for (int t = 0; t < kPresentsTiles; ++t) {
                        const ImVec2 p(to.x + (t % perRow) * cellW, to.y + (t / perRow) * cellW);
                        drawTile(dl, rom, t, ImVec2(p.x + 2, p.y + 2), ts, p4, true);
                        if (t == extrasTile_) dl->AddRect(p, ImVec2(p.x + cellW, p.y + cellW), IM_COL32(255, 200, 60, 255), 0, 0, 2);
                    }
                    const ImVec2 gs(perRow * cellW, ((kPresentsTiles + perRow - 1) / perRow) * cellW);
                    ImGui::InvisibleButton("tiles", gs);
                    if (ImGui::IsItemHovered()) {
                        const ImVec2 mp = ImGui::GetMousePos();
                        const int t = static_cast<int>((mp.y - to.y) / cellW) * perRow + static_cast<int>((mp.x - to.x) / cellW);
                        if (t >= 0 && t < kPresentsTiles) {
                            ImGui::SetTooltip("Tile $%02X", t);
                            if (ImGui::IsItemClicked()) extrasTile_ = t;
                        }
                    }
                    ImGui::Text("Chosen tile: $%02X", extrasTile_);
                    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + gs.x);
                    ImGui::TextDisabled("bank 2 tbl_B058_presents_chr (incbin/chr/02___B058_B2E7.chr), drawn with the \"CSG Imagesoft Inc.\" colours. "
                                        "Edit the graphics in the .chr file with a tile editor.");
                    ImGui::PopTextWrapPos();
                }
                // The sprite.
                ImGui::SeparatorText("Sprite");
                {
                    const u8 one = 1;
                    auto hexField = [&](const char* label, u8& v, int maxValue, const char* tip) {
                        ImGui::AlignTextToFramePadding();
                        ImGui::TextUnformatted(label);
                        ImGui::SameLine(80);
                        ImGui::SetNextItemWidth(100);
                        ImGui::PushID(label);
                        u8 x = v;
                        const bool c = ImGui::InputScalar("##v", ImGuiDataType_U8, &x, &one, &one, "%02X", ImGuiInputTextFlags_CharsHexadecimal);
                        ImGui::PopID();
                        if (ImGui::IsItemHovered() && tip) ImGui::SetTooltip("%s", tip);
                        x = static_cast<u8>(std::min<int>(x, maxValue));
                        if (c && x != v) {
                            v = x;
                            return true;
                        }
                        return false;
                    };
                    changed |= hexField("X", e.spriteX, 0xFF, "Left edge in pixels (bank 2 $B035)");
                    changed |= hexField("Y", e.spriteY, 0xFF, "Top edge in pixels, minus one (bank 2 $B026). $EF and up hide the sprite.");
                    changed |= hexField("Tile", e.spriteTile, kPresentsTiles - 1, "Which tile the sprite shows (bank 2 $B02B)");
                    ImGui::SameLine();
                    if (ImGui::Button("Use chosen tile") && e.spriteTile != extrasTile_) {
                        e.spriteTile = static_cast<u8>(extrasTile_);
                        changed = true;
                    }
                    if (!spriteShown) ImGui::TextColored(kAmber, "Y $%02X: the sprite is hidden.", e.spriteY);
                    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 300);
                    ImGui::TextDisabled("The game draws it over the tilemap with the \"Sprite\" colours below (originally tile $28 at X $8A, Y $64).");
                    ImGui::PopTextWrapPos();
                }
                ImGui::EndGroup();

                ImGui::SeparatorText("Palettes");
                note("The game shows the first palette, then switches to the second once \"presents\" has faded in. "
                     "The first one is also the palette of the game over and continue screens.");
                if (ImGui::BeginTable("pals", 2, ImGuiTableFlags_SizingStretchSame)) {
                    for (int k = 0; k < 2; ++k) {
                        ImGui::TableNextColumn();
                        ImGui::PushID(k);
                        auto& p = k ? e.presentsPalAfter : e.presentsPal;
                        ImGui::TextUnformatted(k ? "After (bank 0 tbl_BC50_presents_palette_after)" : "Before (bank 0 tbl_BC30_presents_palette_before)");
                        changed |= backgroundRow(p.data());
                        changed |= paletteRow("Lines", p.data(), 0, "Rows outside the logo's middle: the lines above and below it");
                        changed |= paletteRow("CSG Imagesoft Inc.", p.data(), 1);
                        changed |= paletteRow("presents", p.data(), 2);
                        changed |= paletteRow("Sprite", p.data(), 4, "The sprite the game puts over the tilemap");
                        ImGui::PopID();
                    }
                    ImGui::EndTable();
                }
                note("Which rows use which colours is set by the game's code: rows 12-13 use \"CSG Imagesoft Inc.\", rows 16-17 "
                     "\"presents\" and every other row \"Lines\". The tiles themselves can be edited in the .chr file with a tile editor.");
            }
            ImGui::EndTabItem();
        }
        // --- Cheat code
        if (ImGui::BeginTabItem("Cheat code", nullptr, tabFlags(3))) {
            if (!e.cheatOk) {
                unknownCode();
            } else {
                note("Entered on the pause menu: B and Start presses in this order. A wrong press starts it again.");
                ImGui::SeparatorText("What it gives");
                changed |= field("Lives (hats)", e.cheatLives, 1, 99, "lives are set to this (1-99; originally 90)");
                changed |= field("Potions", e.cheatPotions, 0, kPotionMax, "each potion is set to this (0-4)");
                ImGui::SeparatorText("Button sequence");
                if (!g_cheatActive) std::snprintf(g_cheatBuf, sizeof g_cheatBuf, "%s", cheatText(e.cheatSequence).c_str());
                ImGui::SetNextItemWidth(620);
                if (ImGui::InputText("##seq", g_cheatBuf, sizeof g_cheatBuf, ImGuiInputTextFlags_CallbackCharFilter, cheatFilter)) {
                    std::vector<u8> seq;
                    if (parseCheat(g_cheatBuf, seq)) {
                        if (seq.empty()) {
                            extrasMessage_ = "The sequence needs at least one press.";
                        } else if (seq.size() > static_cast<std::size_t>(e.cheatCapacity)) {
                            extrasMessage_ = "The sequence can have at most " + std::to_string(e.cheatCapacity) + " presses.";
                        } else if (seq != e.cheatSequence) {
                            e.cheatSequence = seq;
                            changed = true;
                        }
                    }
                }
                g_cheatActive = ImGui::IsItemActive();
                ui::textWrappedDisabled("B = B button, S = Start. %zu presses (1-%d). Spaces are only for reading.", e.cheatSequence.size(), e.cheatCapacity);
                // The same as buttons: click to swap a press.
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4, 2));
                for (std::size_t i = 0; i < e.cheatSequence.size(); ++i) {
                    if (i % 3) ImGui::SameLine(0, 2);
                    else if (i % 24) ImGui::SameLine(0, 10);
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::Button(e.cheatSequence[i] ? "S" : "B", ImVec2(22, 0))) {
                        e.cheatSequence[i] ^= 1;
                        changed = true;
                    }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Press %zu: %s (click to swap)", i + 1, e.cheatSequence[i] ? "Start" : "B");
                    ImGui::PopID();
                }
                ImGui::PopStyleVar();
                ImGui::Spacing();
                if (ImGui::Button("Add press") && e.cheatSequence.size() < static_cast<std::size_t>(e.cheatCapacity)) {
                    e.cheatSequence.push_back(0);
                    changed = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("Remove last") && e.cheatSequence.size() > 1) {
                    e.cheatSequence.pop_back();
                    changed = true;
                }
                ImGui::Spacing();
                note("The original sequence has 32 presses. Longer ones use the unused bytes after the table (bank 2 $BC5F onwards); "
                     "the length is the CMP at bank 2 $BC1B.");
            }
            ImGui::EndTabItem();
        }
        // --- Extra: optional changes to the game's code, like Edit > Game fixes
        if (ImGui::BeginTabItem("Extra", nullptr, tabFlags(4))) {
            note("Optional changes to how the game works. They are saved with the ROM and can be turned off again, like Edit > "
                 "Game fixes. Undo does not change them.");
            ImGui::SeparatorText("Game over & continue");
            const CodePatch& p = keepItemsPatch();
            bool keep = doc_.keepItemsPatchEnabled();
            ImGui::BeginDisabled(!doc_.canToggleKeepItemsPatch());
            if (ImGui::Checkbox(p.title, &keep)) {
                doc_.setKeepItemsPatch(keep);
                setStatus(keep ? "Items are kept after a continue (bank 0 $9626, saved with the ROM)."
                               : "Items are lost after a continue, as in the original game (saved with the ROM).");
            }
            ImGui::EndDisabled();
            if (!doc_.canToggleKeepItemsPatch()) unknownCode();
            note(p.description);
            ImGui::Spacing();
            note("Continuing still uses up a credit. Without credits, or when the countdown on the continue screen runs out, the "
                 "game goes back to the title screen and everything is lost. Lives and the potions added after a continue are "
                 "on the first tab.");
            ui::textWrappedDisabled("Bank 0: $9626 (sub_957D_use_credit), 3 bytes. Listed in _misc/GAME_CODE_CHANGES.md #5.");

            ImGui::Spacing();
            ImGui::SeparatorText("Going to another room");
            const CodePatch& v = visibleBuildPatch();
            bool visible = doc_.visibleBuildPatchEnabled();
            ImGui::BeginDisabled(!doc_.canToggleVisibleBuildPatch());
            if (ImGui::Checkbox(v.title, &visible)) {
                doc_.setVisibleBuildPatch(visible);
                setStatus(visible ? "Rooms are shown while they are built (saved with the ROM)."
                                  : "The screen is black while a room is built, as in the original game (saved with the ROM).");
            }
            ImGui::EndDisabled();
            if (!doc_.expanded())
                ui::textWrappedColored(kAmber, "Needs the 256 KB ROM: its code does not fit in the original one. File > Expand ROM to 256 KB makes it.");
            else if (!doc_.canToggleVisibleBuildPatch()) unknownCode();
            note(v.description);
            ImGui::Spacing();
            note("The room and everything in it stay the same. The rooms in this editor are drawn without it, as they come out the "
                 "same.");
            ui::textWrappedDisabled("Banks 0 and 5. Listed in _misc/GAME_CODE_CHANGES.md #6.");
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
        extrasTabRequest_ = -1;
    }
    if (changed) {
        extrasMessage_.clear();
        doc_.beginChange((ImGui::IsAnyItemActive() && ImGui::GetIO().WantTextInput) || ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0));
        doc_.bank().extras = e;
    }
    ImGui::End();
}

}  // namespace sol
