// Tools > Edit text: the game's text, the cut-scenes' order and portraits, and the screens' palettes (core/texts.hpp),
// with a preview of each screen drawn by the game itself (RoomRenderer::renderScreen).
#include <algorithm>
#include <cstdio>
#include <string>

#include "app/editor_app.hpp"
#include "app/widgets.hpp"
#include "core/texts.hpp"
#include "imgui.h"

namespace sol {

namespace {

const ImVec4 kRed(1, 0.4f, 0.4f, 1), kAmber(1, 0.8f, 0.3f, 1);

// What a preview shows when the game's own picture is not there: character values on the 32x30 screen, attribute table and palette.
struct TextScreen {
    std::array<int, 32 * 30> cell;
    std::array<u8, 64> attr{};
    std::array<u8, 16> pal{0x0F, 0x00, 0x10, 0x20, 0x0F, 0x00, 0x10, 0x20, 0x0F, 0x00, 0x10, 0x20, 0x0F, 0x00, 0x10, 0x20};
    bool endFont = false;
    int markRow = -1, markCol = 0, markLen = 0;  // the line being edited
    TextScreen() { cell.fill(-1); }
    void put(const TextBlock& b) {
        for (const auto& l : b.lines)
            for (std::size_t i = 0; i < l.chars.size(); ++i) {
                const int a = l.ppu - 0x2000 + static_cast<int>(i);
                if (a >= 0 && a < 32 * 30) cell[static_cast<std::size_t>(a)] = l.chars[i];
            }
    }
    int subPalette(int row, int col) const {
        const u8 a = attr[static_cast<std::size_t>((row / 4) * 8 + col / 4)];
        return (a >> (((row & 2) << 1) | (col & 2))) & 3;
    }
};

// The line being edited.
void drawMark(const TextScreen& s, ImVec2 o, float scale, int first = 0, int rows = 30) {
    if (s.markRow < first || s.markRow >= first + rows) return;
    const float x0 = o.x + s.markCol * 8 * scale, y0 = o.y + (s.markRow - first) * 8 * scale;
    ImGui::GetWindowDrawList()->AddRect(ImVec2(x0 - 1, y0 - 1), ImVec2(x0 + std::max(1, s.markLen) * 8 * scale + 1, y0 + 8 * scale + 1),
                                        IM_COL32(255, 200, 60, 200));
}

// Draws `s` (rows first..first+rows-1) at the cursor, `scale` screen pixels per NES pixel.
void drawTextScreen(const Rom& rom, const TextScreen& s, float scale, int first = 0, int rows = 30) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const ImVec2 size(256 * scale, static_cast<float>(rows) * 8 * scale);
    dl->AddRectFilled(o, ImVec2(o.x + size.x, o.y + size.y), ImGui::ColorConvertFloat4ToU32(ui::nesColor(s.pal[0])));
    std::array<u8, 64> px{};
    for (int r = first; r < first + rows && r < 30; ++r)
        for (int c = 0; c < 32; ++c) {
            const int v = s.cell[static_cast<std::size_t>(r * 32 + c)];
            if (v < 0 || !textGlyph(rom, v, s.endFont, px)) continue;
            const int sp = s.subPalette(r, c);
            const float x0 = o.x + c * 8 * scale, y0 = o.y + (r - first) * 8 * scale;
            for (int y = 0; y < 8; ++y)
                for (int x = 0; x < 8;) {
                    const u8 p = px[static_cast<std::size_t>(y * 8 + x)];
                    int run = 1;
                    while (x + run < 8 && px[static_cast<std::size_t>(y * 8 + x + run)] == p) ++run;
                    if (p)
                        dl->AddRectFilled(ImVec2(x0 + x * scale, y0 + y * scale), ImVec2(x0 + (x + run) * scale, y0 + (y + 1) * scale),
                                          ImGui::ColorConvertFloat4ToU32(ui::nesColor(s.pal[static_cast<std::size_t>(sp * 4 + p)])));
                    x += run;
                }
        }
    drawMark(s, o, scale, first, rows);
    dl->AddRect(o, ImVec2(o.x + size.x, o.y + size.y), IM_COL32(90, 90, 90, 255));
    ImGui::Dummy(size);
}

// A text field for character values. While typing, the text stays as typed even if it cannot be
// encoded yet ("[4" on the way to "[41]"). True when `chars` changed.
std::string g_badChar;
ImGuiID g_editId = 0;
char g_editBuf[256];

int textFilter(ImGuiInputTextCallbackData* d) { return textCharAllowed(d->EventChar) ? 0 : 1; }

bool textField(const char* id, std::vector<u8>& chars, float width, int maxChars = -1) {
    const ImGuiID gid = ImGui::GetID(id);
    char local[256];
    char* buf = g_editId == gid ? g_editBuf : local;
    if (buf == local) std::snprintf(local, sizeof local, "%s", decodeText(chars).c_str());
    ImGui::SetNextItemWidth(width);
    const bool bad = g_editId == gid && !g_badChar.empty();
    if (bad) ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.45f, 0.1f, 0.1f, 1));
    const bool edited = ImGui::InputText(id, buf, 256, ImGuiInputTextFlags_CallbackCharFilter, textFilter);
    if (bad) ImGui::PopStyleColor();
    if (bad && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", g_badChar.c_str());
    if (ImGui::IsItemActive()) {
        if (buf == local) std::snprintf(g_editBuf, sizeof g_editBuf, "%s", local);
        g_editId = gid;
    } else if (g_editId == gid) {
        g_editId = 0;
        g_badChar.clear();
    }
    if (!edited) return false;
    std::string why;
    const auto v = encodeText(buf, &why);
    if (!v) {
        g_badChar = why == ":" || why.size() <= 4 ? "Not in the font: " + why : why;
        return false;
    }
    if (maxChars >= 0 && static_cast<int>(v->size()) > maxChars) {
        g_badChar = "At most " + std::to_string(maxChars) + " characters";
        return false;
    }
    g_badChar.clear();
    if (*v == chars) return false;
    chars = *v;
    return true;
}

// Lines of a block: row, column, text; add/remove. `mark` gets the line being edited (or hovered).
bool blockEditor(const char* id, TextBlock& b, TextScreen* mark, const char* note = nullptr) {
    bool changed = false;
    ImGui::PushID(id);
    if (ImGui::BeginTable("lines", 4, ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("Row");
        ImGui::TableSetupColumn("Col");
        ImGui::TableSetupColumn("Text", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("");
        ImGui::TableHeadersRow();
        for (std::size_t i = 0; i < b.lines.size(); ++i) {
            TextLine& l = b.lines[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            int row = l.row(), col = l.col();
            ImGui::SetNextItemWidth(70);
            bool active = false;
            if (ImGui::InputInt("##r", &row, 1, 1)) changed = true;
            active |= ImGui::IsItemActive() || ImGui::IsItemHovered();
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(70);
            if (ImGui::InputInt("##c", &col, 1, 1)) changed = true;
            active |= ImGui::IsItemActive() || ImGui::IsItemHovered();
            row = std::clamp(row, 0, 29);
            col = std::clamp(col, 0, 31);
            l.ppu = static_cast<u16>(0x2000 + row * 32 + col);
            ImGui::TableNextColumn();
            if (textField("##t", l.chars, -1)) changed = true;
            active |= ImGui::IsItemActive() || ImGui::IsItemHovered();
            if (col + static_cast<int>(l.chars.size()) > 32) {
                ImGui::SameLine();
                ImGui::TextColored(kAmber, "(!)");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Runs past the right edge: the rest continues on the next row.");
            }
            ImGui::TableNextColumn();
            if (ImGui::SmallButton("x")) {
                b.lines.erase(b.lines.begin() + static_cast<std::ptrdiff_t>(i));
                changed = true;
                ImGui::PopID();
                break;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Remove this line");
            if (active && mark) {
                mark->markRow = row;
                mark->markCol = col;
                mark->markLen = static_cast<int>(l.chars.size());
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (ImGui::SmallButton("Add line")) {
        const int row = b.lines.empty() ? 10 : std::min(29, b.lines.back().row() + 1);
        const int col = b.lines.empty() ? 4 : b.lines.back().col();
        b.lines.push_back({static_cast<u16>(0x2000 + row * 32 + col), {}});
        changed = true;
    }
    if (note) {
        ImGui::SameLine();
        ImGui::TextDisabled("(?)");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", note);
    }
    ImGui::PopID();
    return changed;
}

// Colours 1-3 of sub-palette `sub` in `pal`.
bool paletteRow(const char* label, u8* pal, int sub, const char* tip = nullptr) {
    bool changed = false;
    ImGui::PushID(label);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    if (tip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
    ImGui::SameLine(150);
    for (int k = 1; k <= 3; ++k) {
        if (k > 1) ImGui::SameLine();
        ImGui::PushID(k);
        changed |= ui::nesColorPicker("c", pal[sub * 4 + k]);
        ImGui::PopID();
    }
    ImGui::SameLine();
    ImGui::TextDisabled("$%02X $%02X $%02X", pal[sub * 4 + 1], pal[sub * 4 + 2], pal[sub * 4 + 3]);
    ImGui::PopID();
    return changed;
}

std::string firstLine(const TextBlock& b) {
    for (const auto& l : b.lines)
        if (!l.chars.empty()) return decodeText(l.chars);
    return "(empty)";
}

// Who is on a portrait.
const char* speaker(const GameTexts& t, int entry) {
    static const char* const kOriginal[kCutsceneTexts] = {"Princess", "Shadax", "Morbius", "Shadax", "Morbius", "Princess", "Morbius", "Shadax", "Morbius"};
    static const char* const kNames[kPortraits] = {"Princess", "Princess", "Shadax", "Morbius", "Morbius"};
    if (!t.cutsceneScenesOk) return kOriginal[entry];
    const int p = t.cutscenePortrait[static_cast<std::size_t>(entry)];
    return p >= 0 ? kNames[p] : "?";
}

// What each sub-palette (4 background, 4 sprite) of the portraits' palettes colours.
const char* portraitPaletteLabel(u16 originalAddr, int sub) {
    static const char* const kPrincess[8] = {"Dress & skin", "Text & frame", "Demons", "Face & lips", "Demons' eyes", "Demons' teeth, hand", "Hair", "Sprites 4"};
    static const char* const kCaged[8] = {"Dress & skin", "Text & frame", "Walls & arm", "Face & lips", "Jail bars", "Eyes", "Hair", "Sprites 4"};
    static const char* const kShadax[8] = {"Hat, sky & moon", "Text & frame", "Background 3", "Face", "Beard", "Hat brim", "Face details", "Eyes & moon"};
    static const char* const kMorbius[8] = {"Hand & face", "Text & frame", "Background 3", "Background 4", "Magic smoke", "Eyes", "Teeth", "Sprites 4"};
    static const char* const kOther[8] = {"Background 1", "Text & frame", "Background 3", "Background 4", "Sprites 1", "Sprites 2", "Sprites 3", "Sprites 4"};
    switch (originalAddr) {
        case 0x8AF7: return kPrincess[sub];
        case 0x8B17: return kCaged[sub];
        case 0x8B37: return kShadax[sub];
        case 0x8AD7: return kMorbius[sub];
        default: return kOther[sub];
    }
}

}  // namespace

const ScreenRender& EditorApp::textScreen(GameScreen screen, int index) {
    // The ROM as last built: an edit made in this frame shows in the next one.
    if (screenKind_ == static_cast<int>(screen) && screenIndex_ == index && screenVersion_ == renderedVersion_) return screen_;
    screenKind_ = static_cast<int>(screen);
    screenIndex_ = index;
    screenVersion_ = renderedVersion_;
    screen_ = renderer_.renderScreen(screen, index, doc_.builtPrg());
    if (!screen_.ok) return screen_;
    if (!screenTex_) {
        screenTex_ = SDL_CreateTexture(sdl_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, 256, 240);
        SDL_SetTextureScaleMode(screenTex_, SDL_ScaleModeNearest);
    }
    SDL_UpdateTexture(screenTex_, nullptr, screen_.image.data(), 256 * 4);
    return screen_;
}

void EditorApp::drawTextWindow() {
    if (!showTexts_) return;
    ui::firstUseWindow(ImVec2(200, 60), ImVec2(1120, 780));
    if (!ImGui::Begin("Edit text", &showTexts_)) {
        ImGui::End();
        return;
    }
    if (!doc_.bank().texts.loaded) {
        ui::textWrappedColored(kAmber, "This ROM's text routines differ from the original game; its text cannot be edited here.");
        ImGui::End();
        return;
    }
    GameTexts t = doc_.bank().texts;
    GameExtras extras = doc_.bank().extras;  // some screens use palettes that Tools > Extras has too
    const Rom& rom = doc_.baseRom();
    bool changed = false;
    const float avail = ImGui::GetContentRegionAvail().x;
    const float scale = avail > 1000 ? 2.f : 1.5f;
    const float editW = avail - 256 * scale - 16;

    // Space: each part has a fixed amount, and the original game fills all of it.
    const auto space = textSpace(t);
    ImGui::TextDisabled("Space (bytes): ");
    for (const auto& s : space) {
        char item[64];
        std::snprintf(item, sizeof item, "%s %d/%d ", s.what, s.used, s.capacity);
        ImGui::SameLine();
        if (ImGui::GetCursorPosX() + ImGui::CalcTextSize(item).x > ImGui::GetContentRegionMax().x) ImGui::NewLine();
        ImGui::TextColored(s.used > s.capacity ? kRed : s.used == s.capacity ? ImVec4(0.7f, 0.7f, 0.7f, 1) : ImVec4(0.5f, 0.9f, 0.5f, 1),
                           "%s", item);
    }
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Every part has a fixed space in the ROM, and the original text fills each one completely:\n"
                          "to make a text longer, shorten another one in the same part. Edits that would not fit are not taken.\n"
                          "Characters: letters, digits, space . ! ? , \" (becomes an opening or closing quote) and ©.\n"
                          "Other tile numbers can be written as [XX] (hex).");
    if (!textMessage_.empty()) ui::textWrappedColored(kRed, "%s", textMessage_.c_str());

    TextScreen screen;
    auto preview = [&](const ScreenRender& game) {
        ImGui::SameLine();
        ImGui::BeginGroup();
        if (game.ok) {
            ImGui::TextDisabled("Preview (drawn by the game):");
            const ImVec2 o = ImGui::GetCursorScreenPos();
            ImGui::Image(static_cast<ImTextureID>(reinterpret_cast<intptr_t>(screenTex_)), ImVec2(256 * scale, 240 * scale));
            drawMark(screen, o, scale);
            ImGui::GetWindowDrawList()->AddRect(o, ImVec2(o.x + 256 * scale, o.y + 240 * scale), IM_COL32(90, 90, 90, 255));
        } else {
            ImGui::TextDisabled("Preview (text only: this ROM's code differs):");
            drawTextScreen(rom, screen, scale);
        }
        ImGui::EndGroup();
    };
    if (ImGui::BeginTabBar("texttabs")) {
        // --- Cut-scenes
        auto tabFlags = [&](int i) { return textTabRequest_ == i ? ImGuiTabItemFlags_SetSelected : 0; };
        if (ImGui::BeginTabItem("Cut-scenes", nullptr, tabFlags(0))) {
            ImGui::BeginChild("edit", ImVec2(editW, 0));
            // Opening: entries 0, 1, 2 ... in that order, in two parts. Ending: what its five places show.
            std::array<int, kEndingCutscenes> ending = {5, 1, 6, 7, 8};
            if (t.cutsceneScenesOk) ending = t.endingCutscenes;
            // What a click asks for; done after the list is drawn.
            enum { kNothing, kUp, kDown, kRemove, kAdd } action = kNothing;
            bool inEnding = false;
            int target = 0, added = 0;  // opening: the entry; ending: the place
            auto entryLabel = [&](int entry, const char* id) {
                std::string s = speaker(t, entry);
                s.resize(9, ' ');
                return s + firstLine(t.cutscene[static_cast<std::size_t>(entry)]) + id;
            };
            auto button = [&](int what, int at, bool end, bool enabled, const char* tip) {
                ImGui::BeginDisabled(!enabled);
                const bool pressed = what == kUp     ? ImGui::ArrowButton("up", ImGuiDir_Up)
                                     : what == kDown ? ImGui::ArrowButton("down", ImGuiDir_Down)
                                                     : ImGui::Button("x", ImVec2(ImGui::GetFrameHeight(), 0));
                ImGui::EndDisabled();
                if (pressed) action = static_cast<decltype(action)>(what), target = at, inEnding = end;
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tip);
                ImGui::SameLine(0, 2);
            };
            // One screen in the list.
            auto place = [&](int at, int entry, bool end, bool canUp, bool canDown) {
                ImGui::PushID(at + (end ? 100 : 0));
                if (t.cutsceneScenesOk) {
                    button(kUp, at, end, canUp, "Show it earlier");
                    button(kDown, at, end, canDown, "Show it later");
                    button(kRemove, at, end, true, end ? "Do not show a screen here" : "Take it out of the opening");
                    ImGui::SameLine();
                    ImGui::AlignTextToFramePadding();
                }
                if (ImGui::Selectable(entryLabel(entry, "###s").c_str(), textCut_ == entry)) textCut_ = entry;
                ImGui::PopID();
            };
            // A button with a list of the screens from `first` on.
            auto addButton = [&](const char* label, int at, bool end, int first) {
                ImGui::PushID(at + (end ? 100 : 0));
                ImGui::BeginDisabled(first >= kCutsceneTexts);
                if (ImGui::Button(label)) ImGui::OpenPopup("add");
                ImGui::EndDisabled();
                if (first >= kCutsceneTexts && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("All %d screens are in the opening already.", kCutsceneTexts);
                if (ImGui::BeginPopup("add")) {
                    for (int e = first; e < kCutsceneTexts; ++e)
                        if (ImGui::Selectable(entryLabel(e, ("##" + std::to_string(e)).c_str()).c_str())) action = kAdd, target = at, inEnding = end, added = e;
                    ImGui::EndPopup();
                }
                ImGui::PopID();
            };
            const std::array<int, 2> parts = t.cutsceneScenesOk ? t.openingCutscenes : std::array<int, 2>{2, 3};
            const int openingTotal = parts[0] + parts[1];
            ImGui::SeparatorText("Opening");
            ImGui::TextDisabled("(room: the demons take the princess)");
            for (int i = 0; i <= openingTotal; ++i) {
                if (i == parts[0]) ImGui::TextDisabled("(room: they disappear)");
                if (i < openingTotal) place(i, i, false, i > 0 || parts[0] == 0, i < openingTotal - 1 || parts[1] == 0);
            }
            if (t.cutsceneScenesOk) addButton("Add screen...", 99, false, openingTotal);
            ImGui::SeparatorText("Ending");
            for (int i = 0; i < kEndingCutscenes; ++i) {
                if (i == 0 || i == 3 || i == 4) ImGui::TextDisabled("(room scene)");
                const int e = ending[static_cast<std::size_t>(i)];
                if (e >= 0) place(i, e, true, i > 0, i < kEndingCutscenes - 1);
                else addButton("No screen: add...", i, true, 0);
            }
            ImGui::TextDisabled("(room scene)");
            // Screens nothing shows.
            bool unusedHeader = false;
            for (int i = openingTotal; i < kCutsceneTexts; ++i) {
                if (std::find(ending.begin(), ending.end(), i) != ending.end()) continue;
                if (!unusedHeader) ImGui::SeparatorText("Not shown");
                unusedHeader = true;
                if (ImGui::Selectable(entryLabel(i, ("##u" + std::to_string(i)).c_str()).c_str(), textCut_ == i)) textCut_ = i;
            }
            if (unusedHeader) ui::textWrappedDisabled("Their texts still take space: remove their lines to make room for longer texts elsewhere.");
            if (action != kNothing && !inEnding) {
                // Entries are renumbered: the selection stays on its screen (texts keep their place in the ROM).
                const auto rom = std::find(t.cutsceneOrder.begin(), t.cutsceneOrder.end(), textCut_) - t.cutsceneOrder.begin();
                const int now = action == kAdd ? addToOpening(t, added) : action == kRemove ? removeFromOpening(t, target) : moveInOpening(t, target, action == kDown);
                changed |= now >= 0;
                textCut_ = action == kAdd && now >= 0 ? now : t.cutsceneOrder[static_cast<std::size_t>(rom)];
            } else if (action != kNothing) {
                auto& e = t.endingCutscenes;
                const auto at = static_cast<std::size_t>(target);
                if (action == kAdd) e[at] = textCut_ = added;
                else if (action == kRemove) e[at] = -1;
                else std::swap(e[at], e[action == kUp ? at - 1 : at + 1]);
                changed = true;
            }
            if (t.cutsceneScenesOk) ending = t.endingCutscenes;
            ImGui::Spacing();
            const auto k = static_cast<std::size_t>(textCut_);
            const bool inOpening = textCut_ < (t.cutsceneScenesOk ? t.openingTotal() : openingTotal);
            const bool shownInEnding = std::find(ending.begin(), ending.end(), textCut_) != ending.end();
            const bool both = inOpening && shownInEnding;
            ImGui::SeparatorText((std::string(speaker(t, textCut_)) + (both ? " (opening and ending)" : inOpening || shownInEnding ? "" : " (not shown)")).c_str());
            if (t.cutsceneScenesOk) {
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted("Portrait");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(200);
                if (ImGui::BeginCombo("##portrait", portraitName(t.cutscenePortrait[k]))) {
                    for (int p = 0; p < kPortraits; ++p)
                        if (ImGui::Selectable(portraitName(p), t.cutscenePortrait[k] == p) && t.cutscenePortrait[k] != p)
                            changed |= setCutscenePortrait(t, textCut_, p);
                    ImGui::EndCombo();
                }
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted("Time");
                ImGui::SameLine(ImGui::CalcTextSize("Portrait").x + ImGui::GetStyle().ItemSpacing.x);
                ImGui::SetNextItemWidth(200);
                // The game counts 2-frame steps (0 would be 256 of them).
                const int steps = t.cutsceneTime[k] ? t.cutsceneTime[k] : 256;
                int time = steps;
                if (ImGui::InputInt("##time", &time, 5, 15) && time != steps) {
                    t.cutsceneTime[k] = static_cast<u8>(std::clamp(time, 1, 255));
                    changed |= t.cutsceneTime[k] != steps;
                }
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("How long the screen stays between fading in and fading out, in steps of 2 frames (30 = 1 second).\n1-255: at most 8.5 seconds.");
                ImGui::SameLine();
                ImGui::TextDisabled("%.1f seconds", steps * kCutsceneTimeFrames / 60.0988);
                if (both) ui::textWrappedDisabled("The opening and the ending show the same screen: changes here are in both.");
            } else {
                ui::textWrappedDisabled("This ROM's cut-scene code differs from the original game: the order and portraits cannot be changed here.");
            }
            changed |= blockEditor("cut", t.cutscene[k], &screen);
            auto& pal = t.cutscenePals[static_cast<std::size_t>(t.cutscenePalOf[k])];
            const ScreenRender& game = textScreen(GameScreen::Cutscene, textCut_ + 1);
            ImGui::SeparatorText("Palettes");
            const u16 palAddr = t.cutscenePalAddr[static_cast<std::size_t>(t.cutscenePalOf[k])];
            for (int s = 0; s < 8; ++s)
                if (game.ok ? game.usesPalette(s) : s == 1)
                    changed |= paletteRow(portraitPaletteLabel(palAddr, s), pal.data(), s,
                                          s < 4 ? "Background palette" : s < 7 ? "Sprite palette"
                                                : "Sprite palette. Keep the third colour $0F: the dot the game times the screen split with uses it too.");
            std::string shared;
            for (int i = 0; i < kCutsceneTexts; ++i)
                if (t.cutscenePalOf[static_cast<std::size_t>(i)] == t.cutscenePalOf[k] && i != textCut_)
                    shared += std::string(shared.empty() ? "" : ", ") + speaker(t, i) + " " + firstLine(t.cutscene[static_cast<std::size_t>(i)]);
            if (!shared.empty()) ui::textWrappedDisabled("Shared with: %s", shared.c_str());
            else ui::textWrappedDisabled("Only this screen uses these palettes.");
            ImGui::EndChild();
            std::copy(pal.begin(), pal.begin() + 16, screen.pal.begin());
            t.cutscene[k].attributes(screen.attr);
            screen.put(t.cutscene[k]);
            preview(game);
            ImGui::EndTabItem();
        }
        // --- Game over & continue
        if (ImGui::BeginTabItem("Game over & continue", nullptr, tabFlags(1))) {
            ImGui::BeginChild("edit", ImVec2(editW, 0));
            if (ImGui::RadioButton("Game over", textGameOverPage_ == 0)) textGameOverPage_ = 0;
            ImGui::SameLine();
            if (ImGui::RadioButton("Continue", textGameOverPage_ == 1)) textGameOverPage_ = 1;
            TextBlock& b = textGameOverPage_ == 0 ? t.gameOver : t.continues;
            changed |= blockEditor("go", b, &screen,
                                   textGameOverPage_ == 0
                                       ? "The game writes the rooms visited at row 13, column 11 (three digits) and the percentage\n"
                                         "at row 16, columns 9-10 and 12-13 itself, over the 0s here."
                                       : "The game writes the number of credits where the last (empty) line starts (row 8, column 16),\n"
                                         "and with one credit left it blanks the 7th character after it (the s of credits).");
            ImGui::SeparatorText("Palette");
            if (extras.presentsOk) {
                changed |= paletteRow("Text", extras.presentsPal.data(), 0);
                std::copy(extras.presentsPal.begin(), extras.presentsPal.begin() + 16, screen.pal.begin());
                ui::textWrappedDisabled("Shared by the game over and continue screens and the lines of the \"CSG Imagesoft Inc. presents\" screen "
                                        "before \"presents\" fades in (Tools > Extras > Presents screen tilemap).");
            } else {
                ui::textWrappedDisabled("This ROM's palette code differs from the original game.");
            }
            ImGui::EndChild();
            screen.put(b);
            preview(textScreen(textGameOverPage_ == 0 ? GameScreen::GameOver : GameScreen::Continue, 0));
            ImGui::EndTabItem();
        }
        // --- Staff message
        if (ImGui::BeginTabItem("Staff pieces collected", nullptr, tabFlags(2))) {
            ImGui::BeginChild("edit", ImVec2(editW, 0));
            ImGui::TextWrapped("Shown when all the staff pieces have been collected.");
            changed |= blockEditor("staff", t.staffMessage, &screen);
            const ScreenRender& game = textScreen(GameScreen::Staff, 0);
            ImGui::SeparatorText("Palettes");
            if (t.staffPalOk) {
                std::array<u8, 4> pal = {0x0F, t.staffPal[0], t.staffPal[1], t.staffPal[2]};
                if (paletteRow("Text", pal.data(), 0)) {
                    std::copy(pal.begin() + 1, pal.end(), t.staffPal.begin());
                    changed = true;
                }
                std::copy(pal.begin(), pal.end(), screen.pal.begin());
                ui::textWrappedDisabled("Only this message uses the text's colours.");
            }
            if (extras.palettesOk) {
                static const char* const kStaff[8] = {nullptr, "Background 2", "Staff", "Background 4", "Ring's edge", "Sprites 2", "Sprites 3", "Green stones"};
                static const char* const kPause[8] = {"Map", "Hats", "Staff pieces", "Green boxes", "Blue potion", "Purple potion", "Yellow potion", "Green potion"};
                std::string shared;
                for (int s = 1; s < 8; ++s) {
                    if (game.ok ? !game.usesPalette(s) : s != 2) continue;
                    changed |= paletteRow(kStaff[s], extras.pausePal.data(), s, s < 4 ? "Background palette" : "Sprite palette");
                    shared += (shared.empty() ? "" : ", ") + std::string(kPause[s]);
                }
                ui::textWrappedDisabled("The staff's palettes are the pause menu's: %s (Tools > Extras > Misc. palettes).", shared.c_str());
            }
            ImGui::EndChild();
            screen.put(t.staffMessage);
            preview(game);
            ImGui::EndTabItem();
        }
        // --- Big picture
        if (ImGui::BeginTabItem("Big picture", nullptr, tabFlags(3))) {
            ImGui::BeginChild("edit", ImVec2(editW, 0));
            ImGui::TextWrapped("The text under the big picture shown when an item is picked up.");
            textBig_ = std::clamp(textBig_, 0, static_cast<int>(t.bigText.size()) - 1);
            for (int i = 0; i < static_cast<int>(t.bigText.size()); ++i) {
                std::string ids;
                auto shows = [&](int id) { return id < kBigPictureItems && t.bigTextOf[static_cast<std::size_t>(id)] == i; };
                for (int id = 0; id < kBigPictureItems; ++id) {
                    if (!shows(id)) continue;
                    int last = id;
                    while (shows(last + 1)) ++last;
                    char b[16];
                    if (last > id + 1) std::snprintf(b, sizeof b, "$%02X-$%02X", 0xC0 + id, 0xC0 + last);
                    else std::snprintf(b, sizeof b, "$%02X", 0xC0 + (last = id));
                    ids += (ids.empty() ? "" : " ") + std::string(b);
                    id = last;
                }
                char label[256];
                std::snprintf(label, sizeof label, "%-18s %s%s##%d", firstLine(t.bigText[static_cast<std::size_t>(i)]).c_str(), ids.empty() ? "not used" : "objects ", ids.c_str(), i);
                if (ImGui::Selectable(label, textBig_ == i)) textBig_ = i;
            }
            const auto bi = static_cast<std::size_t>(textBig_);
            ImGui::Spacing();
            ImGui::SeparatorText("Text");
            changed |= blockEditor("big", t.bigText[bi], &screen);
            const ScreenRender none;
            const ScreenRender* game = &none;
            // The objects that show this text; the picture and palette of one of them. The sixth staff piece ($DA) is
            // not one: the game goes straight to the whole staff.
            std::vector<int> objects;
            for (int id = 0; id < kBigPictureItems; ++id)
                if (id != 0x1A && t.bigTextOf[static_cast<std::size_t>(id)] == textBig_) objects.push_back(id);
            if (!objects.empty()) {
                if (std::find(objects.begin(), objects.end(), textBigObject_) == objects.end()) textBigObject_ = objects.front();
                const int first = textBigObject_;
                if (first >= 0x15 && first <= 0x19) {  // the only ones with pictures of their own: by how many there are, not which
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted("Picture for piece");
                    for (int id : objects) {
                        ImGui::SameLine();
                        if (ImGui::RadioButton(std::to_string(id - 0x14).c_str(), id == first)) textBigObject_ = id;
                    }
                    ui::textWrappedDisabled("In the order they are collected. The sixth shows the whole staff (Staff pieces collected).");
                }
                game = &textScreen(GameScreen::Item, first);
                const int p = t.bigPalOf[static_cast<std::size_t>(first)];
                auto& bp = t.bigPals[static_cast<std::size_t>(p)];
                for (int r = 0; r < 5; ++r)
                    for (int c = 0; c < 5; ++c) screen.attr[static_cast<std::size_t>((1 + r) * 8 + 2 + c)] = bp[static_cast<std::size_t>(r * 5 + c)];
                std::copy(bp.begin() + 25, bp.end(), screen.pal.begin());
                const TextLine* l = t.bigText[bi].lines.empty() ? nullptr : &t.bigText[bi].lines.front();
                const int sub = l ? screen.subPalette(l->row(), l->col()) : 3;
                ImGui::SeparatorText("Palettes");
                // Potions and keys: three for the picture from the top down; the others: one.
                static const char* const kPart[4] = {"Picture: top", "Picture: middle", "Picture: bottom", "Picture"};
                int parts = 0;
                for (int s = 0; s < 4; ++s) parts += s != sub && game->usesPalette(s);
                for (int s = 0; s < 4; ++s)
                    if (s == sub || game->usesPalette(s))
                        changed |= paletteRow(s == sub ? "Text" : parts > 1 ? kPart[std::min(s, 2)] : kPart[3], bp.data() + 25, s);
                std::string shared;
                for (int i = 0; i < static_cast<int>(t.bigText.size()); ++i) {
                    if (i == textBig_) continue;
                    int f = 0;
                    while (f < kBigPictureItems && t.bigTextOf[static_cast<std::size_t>(f)] != i) ++f;
                    if (f < kBigPictureItems && t.bigPalOf[static_cast<std::size_t>(f)] == p)
                        shared += (shared.empty() ? "" : ", ") + firstLine(t.bigText[static_cast<std::size_t>(i)]);
                }
                if (!shared.empty()) ui::textWrappedDisabled("Shared with: %s", shared.c_str());
                else ui::textWrappedDisabled("Only this item's screen uses these palettes.");
                std::copy(bp.begin() + 25, bp.end(), screen.pal.begin());
            } else {
                ui::textWrappedDisabled("No item shows this text now (Tools > Edit objects).");
            }
            ImGui::EndChild();
            screen.put(t.bigText[bi]);
            preview(*game);
            ImGui::EndTabItem();
        }
        // --- Title credits
        if (ImGui::BeginTabItem("Title screen credits", nullptr, tabFlags(4))) {
            ImGui::BeginChild("edit", ImVec2(editW, 0));
            if (ImGui::RadioButton("Title picture", textTitlePage_ == 2)) textTitlePage_ = 2;
            ImGui::SameLine();
            if (ImGui::RadioButton("Page 1", textTitlePage_ == 0)) textTitlePage_ = 0;
            ImGui::SameLine();
            if (ImGui::RadioButton("Page 2", textTitlePage_ == 1)) textTitlePage_ = 1;
            if (textTitlePage_ == 2) {
                static const char* const kLabels[7] = {"Logo", "Shadax", "Blocks & border", "Blocks", "Face & beard", "Potion", "Potion smoke"};
                ImGui::SeparatorText("Palettes");
                if (t.titlePicturePalOk) {
                    for (int s = 0; s < 7; ++s)
                        changed |= paletteRow(kLabels[s], t.titlePicturePal.data(), s, s < 4 ? "Background palette" : "Sprite palette");
                    ui::textWrappedDisabled("Only the title picture uses these palettes: the logo on the two credits pages has its own.");
                    ui::textWrappedDisabled("This screen has no text. The marks in the top row are the original game's, too (most TVs do not show that row).");
                } else {
                    ui::textWrappedDisabled("This ROM's title picture uses another palette than the original game's: it cannot be edited here.");
                }
                std::copy(t.titlePicturePal.begin(), t.titlePicturePal.begin() + 16, screen.pal.begin());
            } else {
                TextBlock& b = t.title[static_cast<std::size_t>(textTitlePage_)];
                changed |= blockEditor("title", b, &screen);
                ImGui::SeparatorText("Palette (both pages)");
                changed |= paletteRow("Logo", t.titlePal.data(), 0);
                changed |= paletteRow("First text rows", t.titlePal.data(), 1);
                changed |= paletteRow("Second text rows", t.titlePal.data(), 2);
                changed |= paletteRow("Third text rows", t.titlePal.data(), 3);
                ui::textWrappedDisabled("Which rows use which colours is set by the page's attribute table (kept as it is).");
                ui::textWrappedDisabled("Only the two credits pages use these palettes: the title picture with Shadax has its own logo colours.");
                ui::textWrappedDisabled("The marks in the top row are the original game's, too (most TVs do not show that row).");
                screen.pal = t.titlePal;
                b.attributes(screen.attr);
                screen.put(b);
            }
            ImGui::EndChild();
            preview(textScreen(GameScreen::Title, textTitlePage_ == 2 ? 0 : 2 - textTitlePage_));
            ImGui::EndTabItem();
        }
        // --- Ending credits
        if (ImGui::BeginTabItem("Ending credits", nullptr, tabFlags(5))) {
            ImGui::BeginChild("edit", ImVec2(editW, 0));
            if (ImGui::RadioButton("Scrolling credits", textEndPage_ == 0)) textEndPage_ = 0;
            ImGui::SameLine();
            if (ImGui::RadioButton("\"The end\" screen", textEndPage_ == 1)) textEndPage_ = 1;
            ImGui::SeparatorText("Palette (both)");
            changed |= paletteRow("Text", t.endPal.data(), 0);
            ui::textWrappedDisabled("Shared by the scrolling credits and \"The end\"; nothing else uses it.");
            if (textEndPage_ == 0) {
                ImGui::SeparatorText("Lines (24 characters; a blank line takes 1 byte, a text line 24)");
                ImGui::BeginChild("lines", ImVec2(0, 0), ImGuiChildFlags_Borders);
                for (std::size_t i = 0; i < t.credits.size(); ++i) {
                    ImGui::PushID(static_cast<int>(i));
                    auto& l = t.credits[i];
                    ImGui::Text("%3zu", i + 1);
                    ImGui::SameLine();
                    if (l.empty()) {
                        ImGui::TextDisabled("%-24s", "(blank)");
                        ImGui::SameLine(0, 12);
                        if (ImGui::SmallButton("To text")) {
                            l = {0x00};
                            changed = true;
                        }
                    } else {
                        if (textField("##l", l, 24 * 8.f + 16, kCreditsLineWidth)) {
                            while (l.size() > 1 && l.back() == 0) l.pop_back();
                            changed = true;
                        }
                        if (ImGui::IsItemActive() || ImGui::IsItemHovered()) textCreditLine_ = static_cast<int>(i);
                        ImGui::SameLine();
                        if (ImGui::SmallButton("Center")) {
                            std::vector<u8> s(l);
                            while (!s.empty() && s.front() == 0) s.erase(s.begin());
                            while (!s.empty() && s.back() == 0) s.pop_back();
                            std::vector<u8> c(static_cast<std::size_t>((kCreditsLineWidth - static_cast<int>(s.size())) / 2), 0);
                            c.insert(c.end(), s.begin(), s.end());
                            if (c.empty()) c.push_back(0);
                            if (c != l) l = c, changed = true;
                        }
                        ImGui::SameLine();
                        if (ImGui::SmallButton("To blank")) {
                            l.clear();
                            changed = true;
                        }
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("+")) {
                        t.credits.insert(t.credits.begin() + static_cast<std::ptrdiff_t>(i) + 1, std::vector<u8>{});
                        changed = true;
                    }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Add a blank line after this one");
                    ImGui::SameLine();
                    if (ImGui::SmallButton("x")) {
                        t.credits.erase(t.credits.begin() + static_cast<std::ptrdiff_t>(i));
                        changed = true;
                        ImGui::PopID();
                        break;
                    }
                    ImGui::PopID();
                }
                ImGui::EndChild();
            } else {
                ImGui::SeparatorText("\"The end\" screen");
                changed |= blockEditor("end", t.endScreen, &screen,
                                       "[49]-[5E] are the big \"The end\" letters. The game writes the rooms visited at row 15,\n"
                                       "column 11 and the percentage at row 18, columns 9-10 and 12-13 itself.");
            }
            ImGui::EndChild();
            screen.pal = t.endPal;
            if (textEndPage_ == 1) {
                screen.endFont = true;
                screen.put(t.endScreen);
                preview(textScreen(GameScreen::TheEnd, 0));
            } else {
                // The credits scroll up from the bottom: shown here as one long column (from column 4).
                ImGui::SameLine();
                ImGui::BeginChild("creditsPreview", ImVec2(0, 0), ImGuiChildFlags_None);
                ImGui::TextDisabled("Scrolls up from the bottom of the screen:");
                const int total = static_cast<int>(t.credits.size());
                for (int start = 0; start < total; start += 30) {
                    TextScreen s;
                    s.pal = t.endPal;
                    for (int r = 0; r < 30 && start + r < total; ++r) {
                        const auto& l = t.credits[static_cast<std::size_t>(start + r)];
                        for (std::size_t c = 0; c < l.size(); ++c) s.cell[static_cast<std::size_t>(r * 32 + 4) + c] = l[c];
                        if (start + r == textCreditLine_) s.markRow = r, s.markCol = 4, s.markLen = kCreditsLineWidth;
                    }
                    drawTextScreen(rom, s, scale, 0, std::min(30, total - start));
                    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - ImGui::GetStyle().ItemSpacing.y);
                }
                ImGui::EndChild();
            }
            ImGui::EndTabItem();
        }
        // --- Hidden message
        if (ImGui::BeginTabItem("Hidden message", nullptr, tabFlags(6))) {
            ImGui::TextWrapped("Plain text at the start of bank 2 ($8000), never shown by the game: only seen when the ROM is opened in a "
                               "hex editor. 7 rows of 16 characters.");
            for (int r = 0; r < kHiddenMessageSize / 16; ++r) {
                char buf[17];
                for (int c = 0; c < 16; ++c) {
                    const u8 v = t.hidden[static_cast<std::size_t>(r * 16 + c)];
                    buf[c] = v >= 0x20 && v < 0x7F ? static_cast<char>(v) : '.';
                }
                buf[16] = 0;
                ImGui::PushID(r);
                ImGui::SetNextItemWidth(16 * 8.f + 16);
                if (ImGui::InputText("##h", buf, sizeof buf, ImGuiInputTextFlags_CallbackCharFilter, [](ImGuiInputTextCallbackData* d) {
                        return d->EventChar >= 0x20 && d->EventChar < 0x7F ? 0 : 1;
                    })) {
                    std::size_t n = std::char_traits<char>::length(buf);
                    for (int c = 0; c < 16; ++c) t.hidden[static_cast<std::size_t>(r * 16 + c)] = static_cast<u8>(static_cast<std::size_t>(c) < n ? buf[c] : ' ');
                    changed = true;
                }
                ImGui::PopID();
            }
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
        textTabRequest_ = -1;
    }
    if (changed) {
        bool fits = true;
        for (const auto& s : textSpace(t))
            if (s.used > s.capacity && s.used > [&] {
                    for (const auto& o : space)
                        if (std::string(o.what) == s.what) return o.used;
                    return 0;
                }()) {
                textMessage_ = std::string("Does not fit: ") + s.what + " would need " + std::to_string(s.used) + " of " +
                               std::to_string(s.capacity) + " bytes. Shorten another text in the same part first.";
                fits = false;
            }
        if (fits) {
            textMessage_.clear();
            doc_.beginChange(ImGui::IsAnyItemActive() && ImGui::GetIO().WantTextInput);  // typing: one undo step
            doc_.bank().texts = t;
            doc_.bank().extras = extras;
        }
    }
    ImGui::End();
}

}  // namespace sol
