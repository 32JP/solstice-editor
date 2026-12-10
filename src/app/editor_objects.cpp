// Objects on the canvas: selection, placement, ID rules and behaviour indicators.
#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>

#include <nlohmann/json.hpp>

#include "app/editor_app.hpp"
#include "app/widgets.hpp"
#include "core/credits.hpp"
#include "core/objects.hpp"
#include "core/teleporters.hpp"
#include "render/tile_solver.hpp"
#include "imgui.h"

#include "core/original_defaults.hpp"

namespace sol {

namespace {

constexpr ImU32 kObjHover = IM_COL32(255, 255, 0, 255);
constexpr ImU32 kObjSelect = IM_COL32(0, 255, 255, 255);
constexpr ImU32 kObjGhost = IM_COL32(120, 255, 120, 230);
constexpr ImU32 kEnemyCol = IM_COL32(255, 210, 60, 255);
constexpr ImU32 kItemCol = IM_COL32(120, 230, 255, 255);
constexpr ImU32 kMoveCol = IM_COL32(255, 140, 40, 255);
constexpr ImU32 kDirCol = IM_COL32(255, 255, 255, 255);
constexpr ImU32 kRouteCol = IM_COL32(255, 110, 200, 230);

// Screen direction (NES pixels) of the game's directions 0-3 (SE, SW, NW, NE), from measurements.
const Vec2 kDirVec[4] = {{2, 1}, {-2, 1}, {-2, -1}, {2, -1}};

Vec2 unit(Vec2 v) {
    const float l = std::sqrt(v.x * v.x + v.y * v.y);
    return {v.x / l, v.y / l};
}

}  // namespace

// ---------------------------------------------------------------------------------------------
// Geometry and selection
// ---------------------------------------------------------------------------------------------

Vec2 EditorApp::objectBox(int index) const {
    const Sprite& s = work_.sprites[static_cast<std::size_t>(index)];
    return iso_.objectBoxOrigin(work_.size, s.xy & 0x0F, s.xy >> 4, s.dirZ & 0x0F);
}

EditorApp::Pick EditorApp::hitTestObjects(Vec2 p) const {
    for (const auto& a : arrivals()) {  // drawn on top
        if (!roomIndicators().arrivals) break;
        const Vec2 o = arrivalBox(a.entry);
        if (a.movable && p.x >= o.x && p.x < o.x + 16 && p.y >= o.y && p.y < o.y + 32) return {Kind::Arrival, a.entry};
    }
    for (int i = static_cast<int>(work_.sprites.size()) - 1; i >= 0; --i) {
        if (objectHiddenInEditor(i)) continue;  // follows its detonator
        const Vec2 o = objectBox(i);
        if (p.x >= o.x && p.x < o.x + 16 && p.y >= o.y && p.y < o.y + 32) return {Kind::Object, i};
    }
    return {};
}

std::vector<int> EditorApp::roomsWithObject(u8 id, int room, int sprite) const {
    std::vector<int> out;
    const RoomBank& bank = doc_.bank();
    const int currentIndex = bank.idToRoom[static_cast<std::size_t>(current_)];
    std::vector<bool> seen(bank.rooms.size(), false);
    for (int r = 0; r < RoomBankLayout::kRoomCount; ++r) {
        const int idx = bank.idToRoom[static_cast<std::size_t>(r)];
        if (seen[static_cast<std::size_t>(idx)]) continue;
        seen[static_cast<std::size_t>(idx)] = true;
        const Room& body = idx == currentIndex ? work_ : bank.rooms[static_cast<std::size_t>(idx)];
        const bool same = idx == bank.idToRoom[static_cast<std::size_t>(room)];
        for (std::size_t i = 0; i < body.sprites.size(); ++i)
            if (body.sprites[i].id == id && !(same && static_cast<int>(i) == sprite)) {
                out.push_back(r);
                break;
            }
    }
    return out;
}

bool EditorApp::objectIdAllowed(u8 id, int room, int sprite, std::string* why) const {
    const ObjectInfo info = objectInfo(doc_.baseRom(), id);
    if (info.unique != ObjUnique::Credit) return true;
    const auto rooms = roomsWithObject(id, room, sprite);
    if (rooms.empty()) return true;
    if (why) {
        char buf[160];
        std::snprintf(buf, sizeof buf, "%s is already placed in room $%02X; each credit can exist only once.",
                      info.label.c_str(), rooms.front());
        *why = buf;
    }
    return false;
}

void EditorApp::noteObjectIdChange(u8 id, int sprite) {
    const ObjectInfo info = objectInfo(doc_.baseRom(), id);
    if (info.unique != ObjUnique::Item || !warnDuplicateItems_) return;
    const auto rooms = roomsWithObject(id, current_, sprite);
    if (rooms.empty()) return;
    std::string list;
    for (int r : rooms) {
        char b[8];
        std::snprintf(b, sizeof b, "%s$%02X", list.empty() ? "" : ", ", r);
        list += b;
    }
    char buf[600];
    std::snprintf(buf, sizeof buf,
                  "%s ($%02X) is also placed in room(s) %s.\n\n"
                  "Only one of them can be collected: once one is picked up, every copy of the same item\n"
                  "disappears. The original game does this on purpose with Hat 3 in rooms $36, $3E and $3F.",
                  info.label.c_str(), id, list.c_str());
    duplicateMessage_ = buf;
    openDuplicatePopup_ = true;
}

void EditorApp::drawDuplicatePopup() {
    if (openDuplicatePopup_) {
        ImGui::OpenPopup("Duplicate item");
        openDuplicatePopup_ = false;
    }
    if (!ImGui::BeginPopupModal("Duplicate item", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::TextUnformatted(duplicateMessage_.c_str());
    ImGui::Spacing();
    bool never = !warnDuplicateItems_;
    if (ImGui::Checkbox("Don't show this warning again", &never)) {
        warnDuplicateItems_ = !never;
        saveSettings();
    }
    if (ImGui::Button("OK", ImVec2(120, 0)) || ImGui::IsKeyPressed(ImGuiKey_Enter)) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void EditorApp::addObjectAt(int lo, int hi, int z) {
    if (work_.sprites.size() >= 3) {
        setStatus("A room can hold 3 objects.", true);
        return;
    }
    std::string why;
    if (!objectIdAllowed(newObjectId_, current_, -1, &why)) {
        setStatus(why, true);
        return;
    }
    Sprite s;
    s.id = newObjectId_;
    s.xy = static_cast<u8>((hi << 4) | lo);
    s.dirZ = static_cast<u8>(z & 0x0F);
    s.palette = defaultObjectPalette(s.id);  // colours the original game uses for this object
    work_.sprites.push_back(s);
    selected_ = {Kind::Object, static_cast<int>(work_.sprites.size()) - 1};
    noteObjectIdChange(s.id, selected_.index);
}

bool EditorApp::objectIdCombo(const char* label, u8& id, int sprite, float width) {
    static char filter[32] = "";
    char preview[128];
    std::snprintf(preview, sizeof preview, "$%02X %s", id, objectName(id));
    bool changed = false;
    ImGui::SetNextItemWidth(width);
    if (ImGui::BeginCombo(label, preview, ImGuiComboFlags_HeightLarge)) {
        if (ImGui::IsWindowAppearing()) {
            filter[0] = 0;
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##filter", "Filter (name or hex)", filter, sizeof filter);
        std::string f = filter;
        std::transform(f.begin(), f.end(), f.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        for (int i = 0; i < 256; ++i) {
            const u8 v = static_cast<u8>(i);
            if (!objectPlaceable(v) && v != id) continue;
            char item[160];
            std::snprintf(item, sizeof item, "$%02X %s", i, objectName(v));
            if (!f.empty()) {
                std::string low = item;
                std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (low.find(f) == std::string::npos) continue;
            }
            std::string why;
            const bool allowed = objectIdAllowed(v, current_, sprite, &why);
            // Hats, potions, staff pieces, keys, detonators, magic boots: grey when already placed
            // (still allowed; the game treats copies as one item).
            std::vector<int> placed;
            if (allowed && !objectMapLabel(v).empty()) placed = roomsWithObject(v, current_, sprite);
            if (!placed.empty()) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::BeginDisabled(!allowed);
            if (ImGui::Selectable(item, v == id) && allowed) {
                id = v;
                changed = true;
            }
            ImGui::EndDisabled();
            if (!placed.empty()) {
                ImGui::PopStyleColor();
                if (ImGui::IsItemHovered()) {
                    std::string list;
                    for (int r : placed) list += (list.empty() ? "$" : ", $") + std::string(1, "0123456789ABCDEF"[r >> 4]) + "0123456789ABCDEF"[r & 15];
                    ImGui::SetTooltip("Already placed in room%s %s", placed.size() > 1 ? "s" : "", list.c_str());
                }
            }
            if (!allowed && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", why.c_str());
            if (v == id && ImGui::IsWindowAppearing()) ImGui::SetScrollHereY();
        }
        ImGui::EndCombo();
    }
    return changed;
}

// ---------------------------------------------------------------------------------------------
// Settings (user preferences, not part of the ROM)
// ---------------------------------------------------------------------------------------------

void EditorApp::loadSettings() {
    if (settingsPath_.empty()) {
        if (char* p = SDL_GetPrefPath("Solstice", "Solstice Editor")) {
            settingsPath_ = std::string(p) + "settings.json";
            SDL_free(p);
        }
    }
    std::ifstream f(settingsPath_);
    if (!f) return;
    try {
        const auto j = nlohmann::json::parse(f);
        warnDuplicateItems_ = j.value("warnDuplicateItems", true);
        showIndicators_ = j.value("showIndicators", true);
        if (j.contains("indicators") && j["indicators"].is_object()) {
            const auto& o = j["indicators"];
            indicators_.routes = o.value("routes", true);
            indicators_.directions = o.value("directions", true);
            indicators_.movement = o.value("movement", true);
            indicators_.specials = o.value("specials", true);
            indicators_.labels = o.value("labels", true);
            indicators_.arrivals = o.value("arrivals", true);
        }
        showShadows_ = j.value("showShadows", true);
        showSpecialGhosts_ = j.value("showSpecialGhosts", true);
        showHiddenObjects_ = j.value("showHiddenObjects", true);
        allowOutOfBounds_ = j.value("allowOutOfBounds", false);
        showAllFloorBits_ = j.value("showAllFloorBits", false);
        showWorldMap_ = j.value("showWorldMap", true);
        mapMaximized_ = j.value("mapMaximized", false);
        mapMinimized_ = j.value("mapMinimized", false);
        const int zoom = j.value("mapZoom", mapZoom_);
        mapW_ = j.value("mapWidth", mapW_);
        mapH_ = j.value("mapHeight", mapH_);
        mapZoom_ = zoom < 0 ? 0 : zoom >= mapZoomCount() ? mapZoomCount() - 1 : zoom;
        const int speed = j.value("demoSpeed", 1);
        demoViewSpeed_ = speed < 0 || speed > 2 ? 1 : speed;
        lastRom_ = j.value("lastRom", std::string());
        emulatorPath_ = j.value("emulator", std::string());
        asmDir_ = j.value("disassembly", std::string());
        palettePresets_.clear();
        if (j.contains("palettePresets") && j["palettePresets"].is_array())
            for (const auto& p : j["palettePresets"]) {
                PalettePreset pp;
                pp.name = p.value("name", std::string());
                const auto c = p.value("colors", std::vector<int>());
                if (pp.name.empty() || c.size() != 3) continue;
                for (std::size_t i = 0; i < 3; ++i) pp.colors[i] = static_cast<u8>(c[i] & 0x3F);
                palettePresets_.push_back(pp);
            }
    } catch (const std::exception&) {
    }
}

void EditorApp::saveSettings() {
    if (settingsPath_.empty() || settingsReadOnly_) return;
    nlohmann::json presets = nlohmann::json::array();
    for (const auto& p : palettePresets_) presets.push_back({{"name", p.name}, {"colors", {p.colors[0], p.colors[1], p.colors[2]}}});
    std::ofstream f(settingsPath_);
    f << nlohmann::json{{"demoSpeed", demoViewSpeed_}, {"lastRom", lastRom_}, {"emulator", emulatorPath_}, {"disassembly", asmDir_}, {"palettePresets", presets},{"warnDuplicateItems", warnDuplicateItems_}, {"showIndicators", showIndicators_},
                        {"indicators", {{"routes", indicators_.routes}, {"directions", indicators_.directions}, {"movement", indicators_.movement},
                                        {"specials", indicators_.specials}, {"labels", indicators_.labels}, {"arrivals", indicators_.arrivals}}},
                        {"showShadows", showShadows_}, {"showSpecialGhosts", showSpecialGhosts_}, {"showHiddenObjects", showHiddenObjects_},
                        {"allowOutOfBounds", allowOutOfBounds_}, {"showAllFloorBits", showAllFloorBits_},
                        {"showWorldMap", showWorldMap_}, {"mapMaximized", mapMaximized_}, {"mapMinimized", mapMinimized_},
                        {"mapZoom", mapZoom_}, {"mapWidth", mapW_}, {"mapHeight", mapH_}}.dump(1) << "\n";
}

// ---------------------------------------------------------------------------------------------
// Overlays
// ---------------------------------------------------------------------------------------------

EditorApp::IndicatorOptions EditorApp::roomIndicators() const {
    if (!showIndicators_) return {false, false, false, false, false, false};
    return indicators_;
}

// The indicator switches (View > Object indicators, and the image export's): menu items or checkboxes.
void EditorApp::indicatorMenuItems(IndicatorOptions& o, bool menu) {
    struct Item {
        const char* label;
        bool IndicatorOptions::*on;
        const char* tip;
    };
    static const Item items[] = {
        {"Climber routes", &IndicatorOptions::routes, "Where climbers walk, with their route number."},
        {"Starting direction", &IndicatorOptions::directions, "The direction each object faces when the room starts (white arrow)."},
        {"Movement", &IndicatorOptions::movement, "How objects move: back and forth, turning, up and down (with the Z range), falling."},
        {"Special block marks", &IndicatorOptions::specials, "Conveyors, teleporters without a destination, and the other special blocks."},
        {"Labels", &IndicatorOptions::labels, "Object names (Pick-up, Staff 1, turns CW, ...), \"climbs, route $xx\" and the Z range of moving blocks."},
        {"Shadax at teleporter arrivals", &IndicatorOptions::arrivals, "Shadax where a teleporter brings him, with \"from $xx\"."},
    };
    for (const Item& it : items) {
        if (!menu && it.on == &IndicatorOptions::arrivals) continue;  // the image export does not draw Shadax
        const bool changed = menu ? ImGui::MenuItem(it.label, nullptr, &(o.*it.on)) : ImGui::Checkbox(it.label, &(o.*it.on));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", it.tip);
        if (changed && menu) saveSettings();
    }
}

void EditorApp::drawObjectOverlays(ImDrawList* dl, Vec2 origin, float zoom) {
    auto S = [&](Vec2 v) { return ImVec2(origin.x + v.x * zoom, origin.y + v.y * zoom); };
    const bool objectMode = !isBlockTool();
    if (showShadows_)
        for (const auto& s : work_.sprites)
            if (!isTriggeredDetonator(s.id)) drawObjectShadow(dl, origin, zoom, s);
    if (drawing_.routes || drawing_.directions || drawing_.movement || drawing_.labels)
        for (int i = 0; i < static_cast<int>(work_.sprites.size()); ++i) {
            if (objectHiddenInEditor(i)) continue;
            // Objects at the same spot stack their labels.
            int lift = 0;
            for (int k = 0; k < i; ++k) {
                if (objectHiddenInEditor(k)) continue;
                const Vec2 a = objectBox(k), b = objectBox(i);
                if (std::fabs(a.x - b.x) < 6 && std::fabs(a.y - b.y) < 12) ++lift;
            }
            drawObjectIndicator(dl, origin, zoom, work_.sprites[static_cast<std::size_t>(i)],
                                isSelected(Pick{Kind::Object, i}), static_cast<float>(lift) * 6.0f);
        }
    auto box = [&](Vec2 o, ImU32 col, float thick) { dl->AddRect(S(o), S({o.x + 16, o.y + 32}), col, 0, 0, thick); };
    if (objectMode) {
        if (objectLike(hovered_.kind) && tool_ == Tool::SelectObjects && pickValid(hovered_)) box(pickBox(hovered_), kObjHover, 2.f);
        for (const Pick& sp : selection())
            if (objectLike(sp.kind) && pickValid(sp)) box(pickBox(sp), kObjSelect, 2.f);
        if (hasGhost_ && ghostIsObject_)
            box(iso_.objectBoxOrigin(work_.size, static_cast<float>(ghostLo_), static_cast<float>(ghostHi_),
                                     static_cast<float>(ghostZ_)), kObjGhost, 2.f);
    }
}

// ---------------------------------------------------------------------------------------------
// Special blocks
// ---------------------------------------------------------------------------------------------

void EditorApp::renderSpecialVariant() {
    specialVariant_ = {};
    if (showSpecialGhosts_ && render_.ok) specialVariant_ = specialVariantOf(current_);
}

RoomRender EditorApp::specialVariantOf(int id) {
    const Room& room = doc_.bank().room(id);
    bool any = false;
    for (const auto& b : room.specials)
        any |= (b.type & 7) == kSpecialDisappearing || (b.type & 7) == kSpecialAppearing;
    if (!any) return {};
    // Disappearing blocks removed (what is behind them), appearing blocks turned into a type the
    // game draws when the room is built (large spikes: no extra data, same graphics).
    RoomBank variant = doc_.bank();
    Room& vr = variant.room(id);
    std::vector<SpecialBlock> keep;
    for (SpecialBlock b : vr.specials) {
        if ((b.type & 7) == kSpecialDisappearing) continue;
        if ((b.type & 7) == kSpecialAppearing) b.type = static_cast<u8>((b.type & 0xF8) | kSpecialSpikes);
        b.lockTiles = false;
        keep.push_back(b);
    }
    vr.specials = std::move(keep);
    TileSolveResult sr = solveRoomTiles(renderer_, doc_.buildBase(), variant, id);
    return sr.ok ? std::move(sr.render) : RoomRender{};
}

void EditorApp::drawSpecialIndicators(ImDrawList* dl, Vec2 origin, float zoom) {
    auto S = [&](Vec2 v) { return ImVec2(origin.x + v.x * zoom, origin.y + v.y * zoom); };
    const Room& r = work_;
    auto sameKindAbove = [&](const SpecialBlock& b, int type) {
        for (const auto& o : r.specials)
            if (o.xy == b.xy && o.z == b.z + 1 && (type < 0 || (o.type & 7) == type)) return true;
        return false;
    };
    auto coveredByAny = [&](const SpecialBlock& b) {
        for (const auto& o : r.blocks)
            if (o.xy == b.xy && o.z == b.z + 1) return true;
        return sameKindAbove(b, -1);
    };
    // Markers drawn as thick strokes with a dark outline (the UI font is too thin to read on the
    // room graphics). Sizes are in NES pixels around the top-face centre c.
    const ImU32 kOutline = IM_COL32(0, 0, 0, 230);
    const float w = std::max(2.5f, zoom * 1.3f);
    auto stroke = [&](Vec2 a, Vec2 b, ImU32 col) {
        dl->AddLine(S(a), S(b), kOutline, w + 3.f);
        dl->AddLine(S(a), S(b), col, w);
    };
    auto markX = [&](Vec2 c, ImU32 col) {
        stroke({c.x - 4, c.y - 3}, {c.x + 4, c.y + 3}, col);
        stroke({c.x - 4, c.y + 3}, {c.x + 4, c.y - 3}, col);
    };
    auto markBang = [&](Vec2 c, ImU32 col) {
        stroke({c.x, c.y - 6}, {c.x, c.y + 1.5f}, col);
        dl->AddCircleFilled(S({c.x, c.y + 4.5f}), w * 0.5f + 1.5f, kOutline);
        dl->AddCircleFilled(S({c.x, c.y + 4.5f}), w * 0.5f + 0.2f, col);
    };
    const std::optional<TeleportTarget> tele = teleporterDestination(doc_.bank().teleporters.entries, current_);
    for (const auto& b : r.specials) {
        const int type = b.type & 7;
        const Vec2 o = iso_.blockOrigin(r.size, b.xy & 0x0F, b.xy >> 4, b.z);
        const Vec2 top{o.x + 16, o.y + 8};  // centre of the top face
        switch (type) {
            case kSpecialDisappearing:
            case kSpecialAppearing:
                // One marker per stack: only on the top-most block of the same kind.
                if (sameKindAbove(b, type)) break;
                if (type == kSpecialDisappearing) markX(top, IM_COL32(255, 80, 80, 255));
                else markBang(top, IM_COL32(110, 255, 110, 255));
                break;
            case kSpecialEscalatorSE:
            case kSpecialEscalatorSW:
            case kSpecialEscalatorNW:
            case kSpecialEscalatorNE: {
                if (coveredByAny(b)) break;  // only the surface Shadax stands on pushes him
                // Direction the escalator pushes Shadax: 0 SE (+lo), 1 SW (+hi), 2 NW (-lo), 3 NE (-hi).
                static const Vec2 kDirs[4] = {{2, 1}, {-2, 1}, {-2, -1}, {2, -1}};
                const Vec2 d{kDirs[type].x / 2.2360680f, kDirs[type].y / 2.2360680f};
                const Vec2 from{top.x - d.x * 7, top.y - d.y * 7}, to{top.x + d.x * 8, top.y + d.y * 8};
                const Vec2 n{-d.y, d.x};
                const float h = 4.f;
                const ImU32 col = IM_COL32(255, 230, 80, 255), shade = kOutline;
                const ImVec2 a = S(to), b1 = S({to.x - d.x * h + n.x * h * 0.7f, to.y - d.y * h + n.y * h * 0.7f}),
                             b2 = S({to.x - d.x * h - n.x * h * 0.7f, to.y - d.y * h - n.y * h * 0.7f});
                dl->AddLine(S(from), S(to), shade, w + 3.f);
                dl->AddTriangleFilled(a, b1, b2, shade);
                dl->AddTriangle(a, b1, b2, shade, 3.f);
                dl->AddLine(S(from), S(to), col, w);
                dl->AddTriangleFilled(a, b1, b2, col);
                break;
            }
            case kSpecialTeleporter: {
                // Shadax drawn on it shows where it leads; only flag the unusual cases.
                const bool oneWay = tele && teleporterOneWay(doc_.bank(), doc_.bank().teleporters, current_);
                if (tele && !oneWay) break;
                const char* text = tele ? "one-way" : "no destination";
                const ImVec2 sz = ImGui::CalcTextSize(text);
                const ImVec2 a = S({o.x + 33, o.y + 12});
                dl->AddRectFilled(ImVec2(a.x, a.y - sz.y / 2 - 1), ImVec2(a.x + sz.x + 6, a.y + sz.y / 2 + 1), IM_COL32(0, 0, 0, 180), 3.f);
                dl->AddText(ImVec2(a.x + 3, a.y - sz.y / 2), tele ? IM_COL32(150, 200, 255, 255) : IM_COL32(255, 120, 90, 255), text);
                break;
            }
            default:
                break;
        }
    }
}

void EditorApp::drawObjectShadow(ImDrawList* dl, Vec2 origin, float zoom, const Sprite& s) {
    const int level = s.dirZ & 0x0F;
    if (level == 0) return;
    const int below = supportLevelBelow(work_, s.xy, level);
    if (below >= level) return;
    const float lo = s.xy & 0x0F, hi = s.xy >> 4;
    const Vec2 o = iso_.objectBoxOrigin(work_.size, lo, hi, static_cast<float>(below));
    // Centre of the object's footprint on that surface: an object on even nibbles stands in the middle
    // of a block cell, on an odd nibble halfway across two cells (game X/Y - 4 = nibble * 8 + 8). Through
    // the block projection (top-face centre of a cell) this is 20 px below the box top for the same level.
    const ImVec2 c(origin.x + (o.x + 8) * zoom, origin.y + (o.y + 20) * zoom);
    // Flat ellipse in the floor's 2:1 projection.
    ImVec2 pts[24];
    for (int i = 0; i < 24; ++i) {
        const float a = static_cast<float>(i) * 3.14159265f * 2.f / 24.f;
        pts[i] = ImVec2(c.x + std::cos(a) * 7.f * zoom, c.y + std::sin(a) * 3.5f * zoom);
    }
    // Dark fill for light floors, light rim for the (mostly black) floors.
    dl->AddConvexPolyFilled(pts, 24, IM_COL32(0, 0, 0, 140));
    dl->AddPolyline(pts, 24, IM_COL32(210, 210, 210, 170), ImDrawFlags_Closed, 1.2f);
}

void EditorApp::drawObjectIndicator(ImDrawList* dl, Vec2 origin, float zoom, const Sprite& s, bool emphasise, float lift) {
    auto S = [&](Vec2 v) { return ImVec2(origin.x + v.x * zoom, origin.y + v.y * zoom); };
    const ObjectInfo info = objectInfo(doc_.baseRom(), s.id);
    const float lo = s.xy & 0x0F, hi = s.xy >> 4, zn = s.dirZ & 0x0F;
    const int dir = (s.dirZ >> 4) & 3;
    const Vec2 box = iso_.objectBoxOrigin(work_.size, lo, hi, zn);
    const Vec2 feet{box.x + 8, box.y + 32};
    const float t = (emphasise ? 1.5f : 1.f) * std::max(1.8f, zoom * 0.8f);  // thicker when zoomed in
    const Vec2 d = unit(kDirVec[dir]);

    // Arrows with a dark outline, so that they show on light and dark floors and walls alike.
    const ImU32 outline = IM_COL32(0, 0, 0, 230);
    auto arrow = [&](Vec2 from, Vec2 to, ImU32 col, float thick, bool head = true) {
        const Vec2 v = unit({to.x - from.x, to.y - from.y});
        const Vec2 n{-v.y, v.x};
        const float h = 3.5f;
        const ImVec2 tip = S(to), b1 = S({to.x - v.x * h + n.x * h * 0.6f, to.y - v.y * h + n.y * h * 0.6f}),
                     b2 = S({to.x - v.x * h - n.x * h * 0.6f, to.y - v.y * h - n.y * h * 0.6f});
        dl->AddLine(S(from), S(to), outline, thick + 3.f);
        if (head) {
            dl->AddTriangleFilled(tip, b1, b2, outline);
            dl->AddTriangle(tip, b1, b2, outline, 3.f);
        }
        dl->AddLine(S(from), S(to), col, thick);
        if (head) dl->AddTriangleFilled(tip, b1, b2, col);
    };
    auto line = [&](Vec2 from, Vec2 to, ImU32 col, float thick) {
        dl->AddLine(S(from), S(to), outline, thick + 3.f);
        dl->AddLine(S(from), S(to), col, thick);
    };
    auto label = [&](const std::string& text, Vec2 anchorBottomCentre, ImU32 col) {
        if (!drawing_.labels) return;
        const ImVec2 sz = ImGui::CalcTextSize(text.c_str());
        const ImVec2 a = S(anchorBottomCentre);
        const ImVec2 tl(a.x - sz.x / 2 - 3, a.y - sz.y - 2);
        dl->AddRectFilled(tl, ImVec2(a.x + sz.x / 2 + 3, a.y), IM_COL32(0, 0, 0, 170), 3.f);
        dl->AddText(ImVec2(tl.x + 3, tl.y + 1), col, text.c_str());
    };
    const Vec2 above{box.x + 8, box.y - 2 - lift};  // lift: NES pixels, for stacked labels

    // Direction from the room data (all objects).
    if (info.showDirection && drawing_.directions)
        arrow({feet.x - d.x * 2, feet.y - d.y * 2}, {feet.x + d.x * 9, feet.y + d.y * 9}, kDirCol, t * 0.8f);

    const bool platform = s.id == 0x06 || s.id == 0x1A || s.id == 0x09;
    switch (info.move) {
        case ObjMove::Random:
        case ObjMove::RandomOnWall:
        case ObjMove::Chase:
            label(info.label, above, kEnemyCol);
            break;
        case ObjMove::BackForth: {
            if (!drawing_.movement) break;
            // Enemies: above the object; platforms: next to it (at their feet).
            const Vec2 c = platform ? feet : Vec2{above.x, above.y - 6};
            arrow(c, {c.x - d.x * 11, c.y - d.y * 11}, kMoveCol, t * 0.8f);
            arrow(c, {c.x + d.x * 14, c.y + d.y * 14}, kMoveCol, t);
            break;
        }
        case ObjMove::TurnCW:
        case ObjMove::TurnCCW: {
            const Vec2 c{above.x, above.y - 8};
            const bool cw = info.move == ObjMove::TurnCW;
            if (drawing_.movement) {
                for (int pass = 0; pass < 2; ++pass) {
                    dl->PathArcTo(S(c), 5.f * zoom, cw ? -2.6f : 2.6f - 3.14159f * 2, cw ? 1.2f : -1.2f - 3.14159f * 2, 16);
                    dl->PathStroke(pass ? kEnemyCol : outline, 0, pass ? t : t + 3.f);
                }
                arrow({c.x, c.y}, {c.x + d.x * 11, c.y + d.y * 11}, kMoveCol, t);
            }
            label(cw ? "turns CW" : "turns CCW", {c.x, c.y - 6}, kEnemyCol);
            break;
        }
        case ObjMove::Climber:
            if (drawing_.routes || (tool_ == Tool::EditRoute && selected_ == Pick{Kind::Object, static_cast<int>(&s - work_.sprites.data())}))
                drawClimberRoute(dl, origin, zoom, s, static_cast<int>(&s - work_.sprites.data()), emphasise, above);
            break;
        case ObjMove::UpDown: {
            if (!drawing_.movement) break;
            const Vec2 bottom = iso_.objectFoot(work_.size, lo, hi, static_cast<float>(info.zBottom));
            const Vec2 top = iso_.objectFoot(work_.size, lo, hi, static_cast<float>(info.zTop));
            const Vec2 side{box.x + 19, 0};
            arrow({side.x, bottom.y}, {side.x, top.y}, kMoveCol, t);
            arrow({side.x, top.y}, {side.x, bottom.y}, kMoveCol, t);
            line({side.x - 3, bottom.y}, {side.x + 3, bottom.y}, kMoveCol, t);
            line({side.x - 3, top.y}, {side.x + 3, top.y}, kMoveCol, t);
            if (!drawing_.labels) break;
            char text[40];
            std::snprintf(text, sizeof text, "Z %d-%d", info.zBottom, info.zTop);
            const ImVec2 at = S({side.x + 3, (bottom.y + top.y) / 2});
            const ImVec2 sz = ImGui::CalcTextSize(text);
            const ImVec2 tl(at.x + 2, at.y - 6);
            dl->AddRectFilled(ImVec2(tl.x - 2, tl.y - 1), ImVec2(tl.x + sz.x + 2, tl.y + sz.y + 1), IM_COL32(0, 0, 0, 200), 3.f);
            dl->AddText(tl, kMoveCol, text);
            break;
        }
        case ObjMove::FallWhenStood:
            if (!drawing_.movement) break;
            arrow({feet.x, feet.y + 1}, {feet.x, feet.y + 12}, kMoveCol, t);
            if (info.movesBackForthToo) {
                arrow(feet, {feet.x - d.x * 11, feet.y - d.y * 11}, kMoveCol, t * 0.8f);
                arrow(feet, {feet.x + d.x * 14, feet.y + d.y * 14}, kMoveCol, t);
            }
            break;
        case ObjMove::Pushable:
        case ObjMove::Spinner:
        case ObjMove::None:
            if (!info.label.empty())
                label(info.label, above, info.unique == ObjUnique::None && info.move == ObjMove::None ? kItemCol
                                                                                                       : (info.move == ObjMove::Pushable ? kEnemyCol : kItemCol));
            break;
    }
}

}  // namespace sol
