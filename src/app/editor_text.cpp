// Tools > Edit text: the game's text and its palettes (core/texts.hpp), with a preview drawn with the
// game's own font.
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

// What a preview shows: character values on the 32x30 screen, attribute table and palette.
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
    if (s.markRow >= first && s.markRow < first + rows) {
        const float x0 = o.x + s.markCol * 8 * scale, y0 = o.y + (s.markRow - first) * 8 * scale;
        dl->AddRect(ImVec2(x0 - 1, y0 - 1), ImVec2(x0 + std::max(1, s.markLen) * 8 * scale + 1, y0 + 8 * scale + 1), IM_COL32(255, 200, 60, 200));
    }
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
bool paletteRow(const char* label, u8* pal, int sub) {
    bool changed = false;
    ImGui::PushID(label);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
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

const char* const kCutSpeaker[kCutsceneTexts] = {"Princess", "Shadax", "Morbius", "Shadax", "Morbius", "Princess", "Morbius", "Shadax", "Morbius"};

}  // namespace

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
    auto preview = [&] {
        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::TextDisabled("Preview (the game's font and colours):");
        drawTextScreen(rom, screen, scale);
        ImGui::EndGroup();
    };
    if (ImGui::BeginTabBar("texttabs")) {
        // --- Cut-scenes
        auto tabFlags = [&](int i) { return textTabRequest_ == i ? ImGuiTabItemFlags_SetSelected : 0; };
        if (ImGui::BeginTabItem("Cut-scenes", nullptr, tabFlags(0))) {
            ImGui::BeginChild("edit", ImVec2(editW, 0));
            static const int kOrder[] = {0, 1, 2, 3, 4, -1, 5, 1, 6, 7, 8};  // -1: "Ending"
            ImGui::SeparatorText("Opening");
            int n = 0;
            for (int k : kOrder) {
                if (k < 0) {
                    ImGui::SeparatorText("Ending");
                    continue;
                }
                char label[160];
                std::snprintf(label, sizeof label, "%-8s %s##%d", kCutSpeaker[k], firstLine(t.cutscene[static_cast<std::size_t>(k)]).c_str(), n++);
                if (ImGui::Selectable(label, textCut_ == k)) textCut_ = k;
            }
            ImGui::Spacing();
            const auto k = static_cast<std::size_t>(textCut_);
            ImGui::SeparatorText((std::string(kCutSpeaker[k]) + "'s text" + (textCut_ == 1 ? " (opening and ending)" : "")).c_str());
            changed |= blockEditor("cut", t.cutscene[k], &screen);
            auto& pal = t.cutscenePals[static_cast<std::size_t>(t.cutscenePalOf[k])];
            ImGui::SeparatorText("Palette");
            changed |= paletteRow("Text & border", pal.data(), 1);
            std::string shared;
            for (int i = 0; i < kCutsceneTexts; ++i)
                if (t.cutscenePalOf[static_cast<std::size_t>(i)] == t.cutscenePalOf[k] && i != textCut_)
                    shared += std::string(shared.empty() ? "" : ", ") + kCutSpeaker[i] + " " + firstLine(t.cutscene[static_cast<std::size_t>(i)]);
            if (!shared.empty()) ui::textWrappedDisabled("Shared with: %s", shared.c_str());
            ui::textWrappedDisabled("The portrait and its frame are drawn by the game; the preview shows the text only.");
            ImGui::EndChild();
            std::copy(pal.begin(), pal.begin() + 16, screen.pal.begin());
            t.cutscene[k].attributes(screen.attr);
            screen.put(t.cutscene[k]);
            preview();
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
            ui::textWrappedDisabled("Palette: not part of this text (the preview uses white).");
            ImGui::EndChild();
            screen.put(b);
            preview();
            ImGui::EndTabItem();
        }
        // --- Staff message
        if (ImGui::BeginTabItem("Staff pieces collected", nullptr, tabFlags(2))) {
            ImGui::BeginChild("edit", ImVec2(editW, 0));
            ImGui::TextWrapped("Shown when all the staff pieces have been collected.");
            changed |= blockEditor("staff", t.staffMessage, &screen);
            ui::textWrappedDisabled("Palette: not part of this text (the preview uses white).");
            ImGui::EndChild();
            screen.put(t.staffMessage);
            preview();
            ImGui::EndTabItem();
        }
        // --- Big picture
        if (ImGui::BeginTabItem("Big picture", nullptr, tabFlags(3))) {
            ImGui::BeginChild("edit", ImVec2(editW, 0));
            ImGui::TextWrapped("The text under the big picture shown when an item is picked up.");
            textBig_ = std::clamp(textBig_, 0, static_cast<int>(t.bigText.size()) - 1);
            for (int i = 0; i < static_cast<int>(t.bigText.size()); ++i) {
                std::string ids;
                for (int id = 0; id < kBigPictureItems; ++id)
                    if (t.bigTextOf[static_cast<std::size_t>(id)] == i) {
                        char b[8];
                        std::snprintf(b, sizeof b, "$%02X", 0xC0 + id);
                        ids += (ids.empty() ? "" : " ") + std::string(b);
                    }
                char label[256];
                std::snprintf(label, sizeof label, "%-18s %s%s##%d", firstLine(t.bigText[static_cast<std::size_t>(i)]).c_str(), ids.empty() ? "not used" : "objects ", ids.c_str(), i);
                if (ImGui::Selectable(label, textBig_ == i)) textBig_ = i;
            }
            const auto bi = static_cast<std::size_t>(textBig_);
            ImGui::Spacing();
            ImGui::SeparatorText("Text");
            changed |= blockEditor("big", t.bigText[bi], &screen);
            // The palette of the first object that shows this text.
            int first = 0;
            while (first < kBigPictureItems && t.bigTextOf[static_cast<std::size_t>(first)] != textBig_) ++first;
            if (first < kBigPictureItems) {
                const int p = t.bigPalOf[static_cast<std::size_t>(first)];
                auto& bp = t.bigPals[static_cast<std::size_t>(p)];
                for (int r = 0; r < 5; ++r)
                    for (int c = 0; c < 5; ++c) screen.attr[static_cast<std::size_t>((1 + r) * 8 + 2 + c)] = bp[static_cast<std::size_t>(r * 5 + c)];
                std::copy(bp.begin() + 25, bp.end(), screen.pal.begin());
                const TextLine* l = t.bigText[bi].lines.empty() ? nullptr : &t.bigText[bi].lines.front();
                const int sub = l ? screen.subPalette(l->row(), l->col()) : 3;
                ImGui::SeparatorText("Palette");
                if (paletteRow("Text", bp.data() + 25, sub)) changed = true;
                std::string shared;
                for (int i = 0; i < static_cast<int>(t.bigText.size()); ++i) {
                    if (i == textBig_) continue;
                    int f = 0;
                    while (f < kBigPictureItems && t.bigTextOf[static_cast<std::size_t>(f)] != i) ++f;
                    if (f < kBigPictureItems && t.bigPalOf[static_cast<std::size_t>(f)] == p)
                        shared += (shared.empty() ? "" : ", ") + firstLine(t.bigText[static_cast<std::size_t>(i)]);
                }
                if (!shared.empty()) ui::textWrappedDisabled("Shared with: %s", shared.c_str());
                std::copy(bp.begin() + 25, bp.end(), screen.pal.begin());
            } else {
                ui::textWrappedDisabled("No item shows this text now (Tools > Edit objects).");
            }
            ui::textWrappedDisabled("The picture itself is drawn by the game; the preview shows the text only.");
            ImGui::EndChild();
            screen.put(t.bigText[bi]);
            preview();
            ImGui::EndTabItem();
        }
        // --- Title credits
        if (ImGui::BeginTabItem("Title screen credits", nullptr, tabFlags(4))) {
            ImGui::BeginChild("edit", ImVec2(editW, 0));
            if (ImGui::RadioButton("Page 1", textTitlePage_ == 0)) textTitlePage_ = 0;
            ImGui::SameLine();
            if (ImGui::RadioButton("Page 2", textTitlePage_ == 1)) textTitlePage_ = 1;
            TextBlock& b = t.title[static_cast<std::size_t>(textTitlePage_)];
            changed |= blockEditor("title", b, &screen);
            ImGui::SeparatorText("Palette (both pages)");
            changed |= paletteRow("Logo", t.titlePal.data(), 0);
            changed |= paletteRow("First text rows", t.titlePal.data(), 1);
            changed |= paletteRow("Second text rows", t.titlePal.data(), 2);
            changed |= paletteRow("Third text rows", t.titlePal.data(), 3);
            ui::textWrappedDisabled("Which rows use which colours is set by the page's attribute table (kept as it is).");
            ImGui::EndChild();
            screen.pal = t.titlePal;
            b.attributes(screen.attr);
            screen.put(b);
            preview();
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
                preview();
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
        }
    }
    ImGui::End();
}

}  // namespace sol
