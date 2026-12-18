// World map overlay of the canvas (layout and checks: core/worldmap.hpp).
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "app/editor_app.hpp"
#include "app/widgets.hpp"
#include "imgui_internal.h"
#include "core/names.hpp"
#include "core/teleporters.hpp"
#include "core/triggers.hpp"

namespace sol {

namespace {

constexpr float kZooms[] = {0.5f, 0.75f, 1.f, 1.5f, 2.f, 3.f, 4.f, 6.f, 8.f, 12.f, 16.f};  // pixels per half block (both axes)
constexpr int kZoomCount = static_cast<int>(std::size(kZooms));
constexpr float kLabelZoom = 6.f;  // from here labels fit a floor tile
constexpr ImU32 kWall = IM_COL32(64, 64, 64, 255);
constexpr ImU32 kWallVertical = IM_COL32(125, 125, 125, 255);  // rooms with a hole or ceiling exit
constexpr ImU32 kLine = IM_COL32(0, 0, 0, 255);
constexpr ImU32 kFaintLine = IM_COL32(0, 0, 0, 110);  // zoomed out: full lines would hide the walls

ImU32 scaled(ImVec4 c, float f) { return ImGui::ColorConvertFloat4ToU32(ImVec4(c.x * f, c.y * f, c.z * f, 1.f)); }

}  // namespace

int EditorApp::mapZoomCount() { return kZoomCount; }
float EditorApp::mapZoomScale(int index) { return kZooms[std::clamp(index, 0, kZoomCount - 1)] / 2.f; }

void EditorApp::setMapZoom(int index, ImVec2 anchor) {
    index = std::clamp(index, 0, kZoomCount - 1);
    const float f = kZooms[index] / kZooms[mapZoom_];
    // The map point under `anchor` (relative to the view's centre) stays where it is.
    mapPan_ = ImVec2(anchor.x - (anchor.x - mapPan_.x) * f, anchor.y - (anchor.y - mapPan_.y) * f);
    if (index != mapZoom_) {
        mapZoom_ = index;
        saveSettings();
    }
}

void EditorApp::updateWorldMap() {
    if (inCutscene()) return;  // not on the map, which is hidden there
    const int root = mapRoomId(doc_.bank(), current_);
    const bool sameRoom = map_.root == root || mapEdit_;
    WorldMap m;
    if (mapEdit_) {
        mapLayout_.sync(doc_.bank(), root);
        if (root != mapEditRoot_ && !mapLayout_.find(root)) {  // another room was opened that is not on this map
            mapEdit_ = false;
            mapPan_ = {};
            enterMapEdit();
        }
        mapEditRoot_ = root;
        const std::vector<WorldMapProblem> before = std::move(map_.problems);
        syncMapLayout();
        m = std::move(map_);
        map_.problems = before;
    } else {
        m = buildWorldMap(doc_.bank(), root);
    }
    if (sameRoom) {
        for (const auto& p : m.problems) {  // an edit caused a new one: say so
            if (p.kind == WorldMapProblem::Kind::NoWayBack) continue;  // normal while rooms are being linked
            const bool known = std::any_of(map_.problems.begin(), map_.problems.end(), [&](const auto& o) { return o.text == p.text; });
            if (known) continue;
            setStatus("World map: " + p.text, true);
            break;
        }
    } else {
        mapPan_ = {};
    }
    map_ = std::move(m);

    // Checks panel. "No exit back" is already listed there for the current room.
    int shown = 0, more = 0;
    auto list = [&](bool own) {
        for (const auto& p : map_.problems) {
            if (p.kind == WorldMapProblem::Kind::NoWayBack || own != (p.a == root || p.b == root)) continue;
            if (shown < 8) issues_.push_back({LintIssue::Level::Warning, "World map: " + p.text}), ++shown;
            else ++more;
        }
    };
    list(true);
    list(false);
    if (more) issues_.push_back({LintIssue::Level::Warning, "World map: " + std::to_string(more) + " more problem(s), see the world map's list."});
}

// Teleporters ("T1" = the first pair of the teleporter table) at their table X/Y, and when `full`, room IDs and
// collectibles/detonators on the floor tiles.
void EditorApp::drawMapLabels(ImDrawList* dl, ImVec2 v0, ImVec2 v1, ImVec2 o, float cLo, float cHi, float u, bool full) {
    ImFont* font = ImGui::GetFont();
    const float fs = ImGui::GetFontSize() * (u >= 16 ? 2.f : 1.f);  // whole steps keep the pixel font sharp
    struct Box {
        ImVec2 a, b;
    };
    const RoomBank& bank = doc_.bank();
    const Teleporters& tele = bank.teleporters;
    std::vector<Box> teleUsed;  // zoomed out, the labels of neighbouring rooms would cover each other
    for (const auto& m : mapShown_) {
        // Centre of a floor position given in half blocks.
        auto at = [&](float lo, float hi) {
            const float l = static_cast<float>(m.lo) + lo - cLo, h = static_cast<float>(m.hi) + hi - cHi;
            return ImVec2(o.x + (l - h) * u, o.y + (l + h) * u);
        };
        const float wl = static_cast<float>(m.lenLo), wh = static_cast<float>(m.lenHi);
        if (at(wl, 0).x < v0.x - 40 || at(0, wh).x > v1.x + 40 || at(wl, wh).y < v0.y - 20 || at(0, 0).y > v1.y + 20) continue;
        const Room& r = mapRoom(m.id);
        std::vector<Box> used;
        auto boxAt = [&](ImVec2 c, const std::string& t) {
            const ImVec2 s = font->CalcTextSizeA(fs, 1000.f, 0.f, t.c_str());
            const ImVec2 a(std::floor(c.x - s.x / 2), std::floor(c.y - s.y / 2));
            return Box{ImVec2(a.x - 2, a.y), ImVec2(a.x + s.x + 1, a.y + s.y)};
        };
        auto free = [&](const Box& b) {
            return std::none_of(used.begin(), used.end(), [&](const Box& k) { return b.a.x < k.b.x && k.a.x < b.b.x && b.a.y < k.b.y && k.a.y < b.b.y; });
        };
        // Working teleporters: the room has a teleporter block, this entry's pair is the first one with the room
        // (the one the game uses) and the other entry is a room. The entry's X/Y is where Shadax stands on the
        // block, 4 units past its middle.
        if (teleporterCount(r)) {
            const std::vector<int> ids = bank.aliasesOf(m.id);
            for (std::size_t i = 0; i < tele.entries.size(); ++i) {
                const TeleporterEntry& e = tele.entries[i];
                const std::size_t other = i ^ 1;
                if (std::find(ids.begin(), ids.end(), e.room) == ids.end() || other >= tele.entries.size()) continue;
                if (teleporterPairOf(bank, tele, e.room) != static_cast<int>(i / 2)) continue;
                if (tele.entries[other].room >= RoomBankLayout::kRoomCount) continue;
                const std::string t = "T" + std::to_string(i / 2 + 1);
                Box b = boxAt(at((static_cast<float>(e.y) - 4) / 8, (static_cast<float>(e.x) - 4) / 8), t);
                b.a.x -= 1, b.b.x += 1;
                auto overlaps = [&](const Box& k) { return b.a.x < k.b.x && k.a.x < b.b.x && b.a.y < k.b.y && k.a.y < b.b.y; };
                while (std::any_of(teleUsed.begin(), teleUsed.end(), overlaps)) b.a.y += fs + 1, b.b.y += fs + 1;
                teleUsed.push_back(b);
                used.push_back(b);
                dl->AddRectFilled(b.a, b.b, IM_COL32(200, 25, 25, 255), 2);
                dl->AddText(font, fs, ImVec2(b.a.x + 3, b.a.y), IM_COL32(255, 255, 255, 255), t.c_str());
            }
        }
        if (!full) continue;
        for (const auto& s : r.sprites) {
            const std::string t = objectMapLabel(s.id, doc_.bank().objectEdits);
            if (t.empty()) continue;
            // An object at nibble 2n stands in the middle of block n.
            Box b = boxAt(at(static_cast<float>(s.xy & 0x0F) + 1, static_cast<float>(s.xy >> 4) + 1), t);
            while (!free(b)) b.a.y += fs + 1, b.b.y += fs + 1;  // several in one place: below each other
            used.push_back(b);
            dl->AddRectFilled(b.a, b.b, IM_COL32(0, 0, 0, 225), 2);
            dl->AddText(font, fs, ImVec2(b.a.x + 2, b.a.y), IM_COL32(255, 255, 255, 255), t.c_str());
        }
        // Room ID on the first tile from X 0, Y 0 that has no label.
        char idText[4];
        std::snprintf(idText, sizeof idText, "%02X", m.id);
        Box b = boxAt(at(1, 1), idText);
        bool placed = false;
        for (float hi = 1; hi < wh && !placed; hi += 2)
            for (float lo = 1; lo < wl && !placed; lo += 2) {
                b = boxAt(at(lo, hi), idText);
                placed = free(b);
            }
        const ImVec4 c = ui::nesColor(r.palette[0]);
        const bool bright = 0.3f * c.x + 0.59f * c.y + 0.11f * c.z > 0.45f;
        dl->AddText(font, fs, ImVec2(b.a.x + 2, b.a.y), bright ? IM_COL32(0, 0, 0, 255) : IM_COL32(255, 255, 255, 255), idText);
    }
}

// Where the room's teleporter block leads; -1 = it has none or it is not linked.
int EditorApp::teleportRoom(int id) const {
    if (!teleporterCount(doc_.bank().room(id))) return -1;
    for (int a : doc_.bank().aliasesOf(id))
        if (const auto t = teleporterDestination(doc_.bank().teleporters.entries, a); t && t->room < RoomBankLayout::kRoomCount) return t->room;
    return -1;
}

void EditorApp::drawWorldMap() {
    if (mapEdit_ && (!showWorldMap_ || mapMinimized_)) leaveMapEdit();  // nothing to edit on
    if (!showWorldMap_ || current_ < 0 || inCutscene()) return;
    const ImVec2 area = mapAreaPos_, areaSize = mapAreaSize_;
    const float btn = 22, gap = 4, barW = 8 * btn + 8 * gap;  // three room buttons, a gap, five view buttons
    // "Edit mode" / "View mode" left of the buttons, and "Add room..." left of it in edit mode.
    const ImVec2 modeW(ImGui::CalcTextSize("Edit mode").x + 16, btn), addW(ImGui::CalcTextSize("Add room...").x + 16, btn);
    const float modeBarW = barW + gap * 3 + modeW.x, editBarW = modeBarW + gap + addW.x;
    if (areaSize.x < barW + 8 || areaSize.y < btn + 8) return;
    const float minW = modeBarW + 8, minH = btn + 60;
    ImVec2 size(std::clamp(mapW_, std::min(minW, areaSize.x), areaSize.x), std::clamp(mapH_, std::min(minH, areaSize.y), areaSize.y));
    if (mapEdit_) size.x = std::clamp(size.x, std::min(editBarW + 8, areaSize.x), areaSize.x);
    if (mapMaximized_) size = areaSize;
    if (mapMinimized_) size = ImVec2(size.x, btn);
    const bool wasMaximized = mapMaximized_ && !mapMinimized_;

    ImGui::SetNextWindowPos(area);
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1, 1));
    ImGui::Begin("##worldmap", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground);
    ImGui::PopStyleVar(3);
    // The map stays below every other window (tool windows, popups, modal dialogs), also when it is clicked;
    // only the main window is below it.
    {
        ImGuiWindow* self = ImGui::GetCurrentWindow();
        ImGuiWindow* main = ImGui::FindWindowByName("##main");
        const ImVector<ImGuiWindow*> windows = GImGui->Windows;  // a copy: reordering changes the list
        for (ImGuiWindow* w : windows)
            if (w != self && w != main && w->Active && w->RootWindow == w && ImGui::IsWindowAbove(self, w))
                ImGui::BringWindowToDisplayBehind(self, w);
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(area, ImVec2(area.x + size.x, area.y + btn), IM_COL32(0, 0, 0, 255));

    // --- Buttons -------------------------------------------------------------------------------
    const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text);
    auto button = [&](int i, const char* id, const char* tip) {
        ImGui::SetCursorScreenPos(ImVec2(area.x + size.x - barW + static_cast<float>(i + 3) * (btn + gap) + (i < 0 ? 0 : gap), area.y));
        const bool hit = ImGui::Button(id, ImVec2(btn, btn));
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s", tip);
        return hit;
    };
    auto centre = [&]() {
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        return ImVec2(std::floor((a.x + b.x) / 2), std::floor((a.y + b.y) / 2));
    };
    auto bar = [&](ImVec2 c, float x0, float y0, float x1, float y1) {
        dl->AddRectFilled(ImVec2(c.x + x0, c.y + y0), ImVec2(c.x + x1, c.y + y1), ink);
    };
    if (!mapMinimized_ && size.x >= modeBarW) {
        const char* label = mapEdit_ ? "View mode" : "Edit mode";
        ImGui::SetCursorScreenPos(ImVec2(area.x + size.x - modeBarW, area.y));
        if (ImGui::Button(label, modeW)) {
            setMapEdit(!mapEdit_);
            mapEditAuto_ = false;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip(mapEdit_ ? "Back to viewing mode (rooms not linked to the map disappear from it)" : "Edit rooms and exits on the map");
        float left = size.x - modeBarW;  // free space left of the buttons
        if (mapEdit_ && size.x >= editBarW) {
            // The same as right-clicking empty space > Add room...
            const std::vector<MapCandidate> candidates = mapCandidates(doc_.bank(), map_.rooms);
            ImGui::SetCursorScreenPos(ImVec2(area.x + size.x - editBarW, area.y));
            ImGui::BeginDisabled(candidates.empty() || mapPlacing_ >= 0);
            if (ImGui::Button("Add room...", addW)) {
                mapCandidates_ = candidates;
                mapPick_ = -1;
                openMapAdd_ = true;
            }
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip(candidates.empty() ? "No placeholder rooms or rooms without side exits are left."
                                                     : "Pick a placeholder room or a room without side exits, then click where it goes");
            left = size.x - editBarW;
        }
        if (mapEdit_) {
            const char* hint = mapEditHint();
            const ImVec2 t = ImGui::CalcTextSize(hint);
            const float x = std::floor(area.x + (left - t.x) / 2);
            if (x > area.x + 110 && x + t.x < area.x + left - 20)
                dl->AddText(ImVec2(x, area.y + std::floor((btn - t.y) / 2)), IM_COL32(60, 220, 255, 255), hint);
        }
    }
    // Where the current room's teleporter, hole and ceiling lead.
    int jump = -1;
    {
        const Room& r = doc_.bank().room(current_);
        auto go3 = [&](int i, const char* id, int dest, const char* what, auto icon) {
            char tip[80];
            if (dest >= 0) std::snprintf(tip, sizeof tip, "Go to the room %s leads to ($%02X)", what, dest);
            else std::snprintf(tip, sizeof tip, "Room $%02X: no %s", current_, what + 4);  // without "the "
            ImGui::BeginDisabled(dest < 0);
            if (button(i, id, tip)) jump = dest;
            const ImU32 col = ImGui::GetColorU32(ImGuiCol_Text);
            ImGui::EndDisabled();
            if (dest < 0 && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tip);
            icon(centre(), col);
        };
        auto exitTo = [&](ExitSide s) {
            const Exit& e = r.exits[static_cast<std::size_t>(s)];
            return e.present && e.destination < RoomBankLayout::kRoomCount ? static_cast<int>(e.destination) : -1;
        };
        auto arrow = [&](float dir) {
            return [&, dir](ImVec2 c, ImU32 col) {
                dl->AddRectFilled(ImVec2(c.x - 1, c.y - 5), ImVec2(c.x + 1, c.y + 5), col);
                dl->AddTriangleFilled(ImVec2(c.x - 5, c.y), ImVec2(c.x + 5, c.y), ImVec2(c.x, c.y + dir * 6), col);
            };
        };
        go3(-3, "##tele", teleportRoom(current_), "the teleporter", [&](ImVec2 c, ImU32 col) {
            dl->AddRectFilled(ImVec2(c.x - 4, c.y - 5), ImVec2(c.x + 4, c.y - 3), col);
            dl->AddRectFilled(ImVec2(c.x - 1, c.y - 5), ImVec2(c.x + 1, c.y + 5), col);
        });
        go3(-2, "##down", exitTo(ExitSide::Hole), "the hole", arrow(1));
        go3(-1, "##up", exitTo(ExitSide::Ceiling), "the ceiling exit", arrow(-1));
    }
    if (button(0, "##out", "Zoom out")) setMapZoom(mapZoom_ - 1);
    bar(centre(), -4, -1, 4, 1);
    if (button(1, "##in", "Zoom in")) setMapZoom(mapZoom_ + 1);
    bar(centre(), -4, -1, 4, 1);
    bar(centre(), -1, -4, 1, 4);
    if (button(2, "##min", mapMinimized_ ? "Restore" : "Minimize")) {
        mapMinimized_ = !mapMinimized_;
        saveSettings();
    }
    bar(centre(), -4, 3, 4, 5);
    if (button(3, "##max", mapMaximized_ && !mapMinimized_ ? "Restore" : "Maximize")) {
        mapMaximized_ = mapMinimized_ || !mapMaximized_;
        mapMinimized_ = false;
        saveSettings();
    }
    // Maximizing the map starts edit mode; restoring it ends edit mode again if maximizing started it.
    if (const bool maximized = mapMaximized_ && !mapMinimized_; maximized != wasMaximized) {
        if (maximized && !mapEdit_) {
            enterMapEdit();
            mapEditAuto_ = true;
        } else if (!maximized && mapEditAuto_) {
            leaveMapEdit();
            mapEditAuto_ = false;
        }
    }
    {
        const ImVec2 c = centre();
        if (mapMaximized_ && !mapMinimized_) {
            dl->AddRect(ImVec2(c.x - 2, c.y - 5), ImVec2(c.x + 5, c.y + 2), ink);
            dl->AddRectFilled(ImVec2(c.x - 5, c.y - 2), ImVec2(c.x + 2, c.y + 5), ImGui::GetColorU32(ImGuiCol_Button));
            dl->AddRect(ImVec2(c.x - 5, c.y - 2), ImVec2(c.x + 2, c.y + 5), ink);
        } else {
            dl->AddRect(ImVec2(c.x - 5, c.y - 5), ImVec2(c.x + 5, c.y + 5), ink, 0, 0, 1.5f);
        }
    }
    if (button(4, "##close", "Close (View > World map shows it again)")) {
        showWorldMap_ = false;
        saveSettings();
    }
    {
        const ImVec2 c = centre();
        dl->AddLine(ImVec2(c.x - 4, c.y - 4), ImVec2(c.x + 4, c.y + 4), ink, 1.5f);
        dl->AddLine(ImVec2(c.x - 4, c.y + 4), ImVec2(c.x + 4, c.y - 4), ink, 1.5f);
    }
    if (!map_.problems.empty()) {
        ImGui::SetCursorScreenPos(ImVec2(area.x + 4, area.y + 4));
        const bool narrow = size.x - barW < 110;
        ImGui::TextColored(ImVec4(1, 0.4f, 0.35f, 1), narrow ? "!%d" : "! %d problem%s", static_cast<int>(map_.problems.size()),
                           map_.problems.size() == 1 ? "" : "s");
        if (ImGui::IsItemHovered()) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(520);
            ImGui::TextDisabled("These make the in-game minimap look wrong:");
            std::size_t n = 0;
            for (const auto& p : map_.problems) {
                if (++n > 20) {
                    ImGui::Text("... and %d more", static_cast<int>(map_.problems.size()) - 20);
                    break;
                }
                ImGui::Bullet();
                ImGui::TextWrapped("%s", p.text.c_str());
            }
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    }
    if (mapMinimized_) {
        ImGui::End();
        if (jump >= 0) selectRoom(jump);
        return;
    }

    // Resize grip (small map only); before the view so it gets the clicks in its corner, drawn
    // last so it shows over the map.
    ImU32 gripCol = 0;
    const float g = 14;
    const ImVec2 gc(area.x + size.x, area.y + size.y);
    auto drawGrip = [&] {
        if (gripCol) dl->AddTriangleFilled(ImVec2(gc.x - 1, gc.y - g), ImVec2(gc.x - 1, gc.y - 1), ImVec2(gc.x - g, gc.y - 1), gripCol);
    };
    if (!mapMaximized_) {
        ImGui::SetCursorScreenPos(ImVec2(gc.x - g, gc.y - g));
        ImGui::InvisibleButton("##resize", ImVec2(g, g));
        const bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
        if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNWSE);
        if (ImGui::IsItemActive()) {
            const ImVec2 m = ImGui::GetIO().MousePos;
            mapW_ = std::clamp(m.x - area.x + g / 2, minW, areaSize.x);
            mapH_ = std::clamp(m.y - area.y + g / 2, minH, areaSize.y);
        }
        if (ImGui::IsItemDeactivated()) saveSettings();
        gripCol = ImGui::IsItemActive() ? IM_COL32(255, 255, 255, 230) : hot ? IM_COL32(230, 230, 230, 200) : IM_COL32(200, 200, 200, 120);
    }

    // --- View ----------------------------------------------------------------------------------
    const ImVec2 v0(area.x, area.y + btn + 2), v1(area.x + size.x, area.y + size.y);
    const ImVec2 vc((v0.x + v1.x) / 2, (v0.y + v1.y) / 2);
    ImGui::SetCursorScreenPos(v0);
    ImGui::InvisibleButton("##view", ImVec2(v1.x - v0.x, v1.y - v0.y),
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    const bool activated = ImGui::IsItemActivated(), deactivated = ImGui::IsItemDeactivated();
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    const bool panning = active && ImGui::IsMouseDown(ImGuiMouseButton_Middle);
    if (panning) {
        mapPan_.x += io.MouseDelta.x;
        mapPan_.y += io.MouseDelta.y;
    }
    if (hovered && io.MouseWheel != 0 && !panning) {
        mapWheel_ += io.MouseWheel;
        const int steps = static_cast<int>(mapWheel_);
        mapWheel_ -= static_cast<float>(steps);
        if (steps) setMapZoom(mapZoom_ + steps, ImVec2(mouse.x - vc.x, mouse.y - vc.y));
    }

    const float u = kZooms[mapZoom_];
    const WorldMapRoom* cur = map_.find(map_.root);
    if (!cur && !mapEdit_) {
        drawGrip();
        ImGui::End();
        return;
    }
    const float cLo = mapEdit_ ? mapEditLo_ : static_cast<float>(cur->lo) + static_cast<float>(cur->lenLo) / 2;
    const float cHi = mapEdit_ ? mapEditHi_ : static_cast<float>(cur->hi) + static_cast<float>(cur->lenHi) / 2;
    const ImVec2 o(std::floor(vc.x + mapPan_.x), std::floor(vc.y + mapPan_.y));
    auto at = [&](float lo, float hi) { return ImVec2(o.x + ((lo - cLo) - (hi - cHi)) * u, o.y + ((lo - cLo) + (hi - cHi)) * u); };
    auto quad = [&](float lo, float hi, float lenLo, float lenHi, ImU32 col) {
        dl->AddQuadFilled(at(lo, hi), at(lo + lenLo, hi), at(lo + lenLo, hi + lenHi), at(lo, hi + lenHi), col);
    };
    auto outline = [&](const WorldMapRoom& m, ImU32 col, float thick) {
        const float l = static_cast<float>(m.lo) - 1, h = static_cast<float>(m.hi) - 1, w = static_cast<float>(m.lenLo) + 2, t = static_cast<float>(m.lenHi) + 2;
        dl->AddQuad(at(l, h), at(l + w, h), at(l + w, h + t), at(l, h + t), col, thick);
    };

    // Room under the mouse (walls included).
    int hit = -1;
    const float mx = (mouse.x - o.x) / u, my = (mouse.y - o.y) / u;
    const float mouseLo = (mx + my) / 2 + cLo, mouseHi = (my - mx) / 2 + cHi;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8, 8));
    if (mapEdit_) {
        mapShown_ = map_.rooms;
        mapEditInput(mouseLo, mouseHi, u, hovered && !panning, activated, deactivated);
        drawMapEditMenu();
        cur = map_.find(map_.root);
        mapMain_ = mapLayout_.mainGroup(doc_.bank(), map_.root);
    }
    ImGui::PopStyleVar();
    mapShown_ = map_.rooms;
    if (mapEdit_)
        for (const auto& k : mapMoved_) {
            const auto it = std::find_if(mapShown_.begin(), mapShown_.end(), [&](const auto& r) { return r.id == k.id; });
            if (it != mapShown_.end()) *it = k;
            else mapShown_.push_back(k);
        }
    if (hovered && !panning && mapDrag_ == MapDrag::None && mapPlacing_ < 0) {
        const float lo = mouseLo, hi = mouseHi;
        for (const auto& m : map_.rooms)
            if (lo >= static_cast<float>(m.lo - 1) && lo < static_cast<float>(m.lo + m.lenLo + 1) && hi >= static_cast<float>(m.hi - 1) &&
                hi < static_cast<float>(m.hi + m.lenHi + 1))
                hit = m.id;
    }
    if (hit != mapHover_) {
        mapHover_ = hit;
        mapHoverTime_ = ImGui::GetTime();
    }

    dl->AddRectFilled(v0, v1, IM_COL32(0, 0, 0, 255));
    dl->PushClipRect(v0, v1, true);
    const TriggerTables& triggers = doc_.bank().triggers;
    for (const auto& m : mapShown_) {
        const float lo = static_cast<float>(m.lo), hi = static_cast<float>(m.hi), wl = static_cast<float>(m.lenLo), wh = static_cast<float>(m.lenHi);
        if (at(lo + wl + 1, hi - 1).x < v0.x || at(lo - 1, hi + wh + 1).x > v1.x || at(lo + wl + 1, hi + wh + 1).y < v0.y || at(lo - 1, hi - 1).y > v1.y)
            continue;
        const Room& r = mapRoom(m.id);
        const bool vertical = r.exits[static_cast<std::size_t>(ExitSide::Hole)].present || r.exits[static_cast<std::size_t>(ExitSide::Ceiling)].present;
        const ImVec4 nes = ui::nesColor(r.palette[0]);
        quad(lo - 1, hi - 1, wl + 2, wh + 2, vertical ? kWallVertical : kWall);
        quad(lo, hi, wl, wh, scaled(nes, 1));
        outline(m, kLine, 1);
        unsigned hidden = 0;
        for (int id : doc_.bank().aliasesOf(m.id)) hidden |= conditionalExits(triggers, id);
        for (ExitSide s : {ExitSide::NW, ExitSide::NE, ExitSide::SE, ExitSide::SW}) {
            if (!r.exits[static_cast<std::size_t>(s)].present) continue;
            const MapRect e = mapExitRect(r, s);
            quad(lo + static_cast<float>(e.lo), hi + static_cast<float>(e.hi), static_cast<float>(e.lenLo), static_cast<float>(e.lenHi),
                 scaled(nes, (hidden & exitBit(s)) ? 0.45f : 1.f));
        }
        if (u >= 1.5f) {  // one floor tile per block; the walls are half a block thick
            for (float k = 0; k <= wl; k += 2) dl->AddLine(at(lo + k, hi - 1), at(lo + k, hi + wh + 1), u < 3 ? kFaintLine : kLine, 1);
            for (float k = 0; k <= wh; k += 2) dl->AddLine(at(lo - 1, hi + k), at(lo + wl + 1, hi + k), u < 3 ? kFaintLine : kLine, 1);
        }
    }
    drawMapLabels(dl, v0, v1, o, cLo, cHi, u, u >= kLabelZoom);
    for (const auto& p : map_.problems) {
        if (p.kind == WorldMapProblem::Kind::NoWayBack) continue;
        for (int id : {p.a, p.b})
            if (const WorldMapRoom* m = mapShown(id)) outline(*m, IM_COL32(255, 70, 60, 255), 1.5f);
    }
    if (cur) cur = mapShown(cur->id);
    if (cur) outline(*cur, IM_COL32(255, 255, 255, 255), 1.5f);
    if (mapEdit_) drawMapEditOverlay(dl, MapView{o, cLo, cHi, u}, mouseLo, mouseHi);
    if (const WorldMapRoom* h = hit >= 0 && !mapEdit_ ? map_.find(hit) : nullptr) {
        quad(static_cast<float>(h->lo) - 1, static_cast<float>(h->hi) - 1, static_cast<float>(h->lenLo) + 2, static_cast<float>(h->lenHi) + 2,
             IM_COL32(255, 255, 255, 60));
        outline(*h, IM_COL32(255, 255, 0, 255), 1.5f);
    }
    dl->PopClipRect();
    dl->AddRect(v0, v1, ImGui::GetColorU32(ImGuiCol_Border));

    // --- Mouse ---------------------------------------------------------------------------------
    int go = jump;
    if (!mapEdit_ && hit >= 0 && hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && deactivated) go = hit;
    if (!mapEdit_ && hit >= 0 && hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right) && deactivated) {
        mapMenuRoom_ = hit;
        ImGui::OpenPopup("##mapmenu");
    }
    const bool menuOpen = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    if (hit >= 0 && !active && !menuOpen && ImGui::GetTime() - mapHoverTime_ > 0.4) {
        const Room& r = doc_.bank().room(hit);
        ImGui::BeginTooltip();
        if (mapEdit_ && mapHit_.part == MapHit::Part::Exit)
            ImGui::Text("%s exit of room $%02X to $%02X", exitSideName(mapHit_.side), mapHit_.room,
                        mapRoom(mapHit_.room).exits[static_cast<std::size_t>(mapHit_.side)].destination);
        ImGui::Text("Room $%02X", hit);
        if (mapEdit_ && std::find(mapMain_.begin(), mapMain_.end(), hit) == mapMain_.end())
            ImGui::TextColored(ImVec4(1, 0.67f, 0.16f, 1), "Not linked to the map");
        for (const auto& s : r.sprites) {
            ImGui::Bullet();
            ImGui::Text("$%02X %s", s.id, objectName(s.id, doc_.bank().objectEdits).c_str());
        }
        ImGui::EndTooltip();
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8, 8));
    if (ImGui::BeginPopup("##mapmenu")) {
        const Room& r = doc_.bank().room(mapMenuRoom_);
        ImGui::TextDisabled("Room $%02X", mapMenuRoom_);
        ImGui::Separator();
        bool any = false;
        for (ExitSide s : {ExitSide::Hole, ExitSide::Ceiling}) {
            const Exit& e = r.exits[static_cast<std::size_t>(s)];
            if (!e.present) continue;
            any = true;
            char label[64];
            std::snprintf(label, sizeof label, "Go to %s exit's room $%02X", exitSideName(s), e.destination);
            if (ImGui::MenuItem(label, nullptr, false, e.destination < RoomBankLayout::kRoomCount)) go = e.destination;
        }
        if (const int to = teleportRoom(mapMenuRoom_); to >= 0) {
            any = true;
            char label[64];
            std::snprintf(label, sizeof label, "Go to teleporter's room $%02X", to);
            if (ImGui::MenuItem(label)) go = to;
        }
        if (!any) ImGui::TextDisabled("No hole, ceiling exit or teleporter");
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    drawGrip();
    ImGui::End();
    if (go >= 0) {
        mapPan_ = {};
        if (go != current_) selectRoom(go);
    }
}

}  // namespace sol
