// Editing mode of the full-screen world map (operations: core/worldmap_edit.hpp).
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "app/editor_app.hpp"
#include "app/widgets.hpp"

namespace sol {

namespace {

std::string hexId(int id) {
    char b[8];
    std::snprintf(b, sizeof b, "$%02X", id);
    return b;
}

bool alongLo(ExitSide s) { return s == ExitSide::NE || s == ExitSide::SW; }
int evenRound(float v) { return 2 * static_cast<int>(std::floor(v / 2 + 0.5f)); }

}  // namespace

const Room& EditorApp::mapRoom(int id) const {
    const auto it = mapPreview_.find(id);
    return it != mapPreview_.end() ? it->second : doc_.bank().room(id);
}

const WorldMapRoom* EditorApp::mapShown(int id) const {
    for (const auto& m : mapShown_)
        if (m.id == id) return &m;
    return nullptr;
}

void EditorApp::cancelMapDrag() {
    mapDrag_ = MapDrag::None;
    mapPreview_.clear();
    mapMoved_.clear();
    mapDragBad_ = false;
    mapPendingResize_ = {-1, 0, 0, 0, 0};
    mapApplyResize_ = false;
}

void EditorApp::enterMapEdit() {
    if (mapEdit_) return;
    const int root = mapRoomId(doc_.bank(), current_);
    mapEdit_ = true;
    mapEditRoot_ = root;
    mapSel_ = {};
    mapPlacing_ = mapResizing_ = -1;
    cancelMapDrag();
    mapLayout_.start(doc_.bank(), root);
    if (const WorldMapRoom* m = mapLayout_.find(root)) {
        mapEditLo_ = static_cast<float>(m->lo) + static_cast<float>(m->lenLo) / 2;
        mapEditHi_ = static_cast<float>(m->hi) + static_cast<float>(m->lenHi) / 2;
    }
    refreshMapRooms();
}

void EditorApp::leaveMapEdit() {
    if (!mapEdit_) return;
    mapEdit_ = false;
    mapEditAuto_ = false;
    cancelMapDrag();
    mapSel_ = {};
    mapPlacing_ = mapResizing_ = -1;
    const int root = mapRoomId(doc_.bank(), current_);
    // The opened room was removed or lost its exits: show the rest of the map from a room that is still on it.
    const std::vector<int> all = mapLayout_.mainGroup(doc_.bank(), root);
    const bool stray = !mapLayout_.find(root) || mapLayout_.group(doc_.bank(), root).size() == 1;
    if (stray && all.size() > 1) {
        selectRoom(all.front());
        mapPan_ = {};
        setStatus("Room " + hexId(root) + " is not on the world map any more: opened room " + hexId(all.front()) + ".");
        return;
    }
    // The room stays where it is on the screen.
    if (const WorldMapRoom* m = mapLayout_.find(root); m && !mapMinimized_) {
        const float u = 2 * mapZoomScale(mapZoom_);
        const float l = static_cast<float>(m->lo) + static_cast<float>(m->lenLo) / 2 - mapEditLo_;
        const float h = static_cast<float>(m->hi) + static_cast<float>(m->lenHi) / 2 - mapEditHi_;
        mapPan_ = ImVec2(mapPan_.x + (l - h) * u, mapPan_.y + (l + h) * u);
    } else {
        mapPan_ = {};
    }
    map_ = buildWorldMap(doc_.bank(), root);
}

void EditorApp::setMapEdit(bool on) {
    if (on) enterMapEdit();
    else leaveMapEdit();
}

// The edited map's rooms, after they changed.
void EditorApp::refreshMapRooms() {
    map_.root = mapRoomId(doc_.bank(), current_);
    map_.rooms = mapLayout_.rooms();
    map_.problems = findMapProblems(doc_.bank(), map_.rooms);
}

void EditorApp::commitMapChanges(const RoomChanges& changes) {
    bool any = false;
    for (const auto& c : changes) any |= doc_.bank().room(c.first) != c.second;
    if (!any) return;
    doc_.endCoalescing();
    doc_.beginChange();
    applyRoomChanges(doc_.bank(), changes);
    syncMapLayout();
}

void EditorApp::syncMapLayout() {
    mapLayout_.sync(doc_.bank(), mapRoomId(doc_.bank(), current_));
    refreshMapRooms();
    if (mapSel_.room >= 0) {
        const bool gone = !mapLayout_.find(mapSel_.room) ||
                          (mapSel_.part == MapHit::Part::Exit &&
                           !doc_.bank().room(mapSel_.room).exits[static_cast<std::size_t>(mapSel_.side)].present);
        if (gone) mapSel_ = {};
    }
    if (mapResizing_ >= 0 && !mapLayout_.find(mapResizing_)) mapResizing_ = -1;
}

EditorApp::MapHit EditorApp::mapHitTest(float lo, float hi, float u) const {
    MapHit hit;
    auto in = [](float v, float a, float len, float slack) { return v >= a - slack && v < a + len + slack; };
    // Exits first; small ones are easier to grab.
    const float slack = u < 8 ? std::min(1.f, 3 / u) : 0.f;
    float best = 1e9f;
    for (const auto& m : mapShown_) {
        const Room& r = mapRoom(m.id);
        for (ExitSide s : {ExitSide::NW, ExitSide::NE, ExitSide::SE, ExitSide::SW}) {
            if (!r.exits[static_cast<std::size_t>(s)].present) continue;
            const MapRect e = mapExitRect(r, s);
            const float el = static_cast<float>(m.lo + e.lo), eh = static_cast<float>(m.hi + e.hi);
            const float wl = static_cast<float>(e.lenLo), wh = static_cast<float>(e.lenHi);
            if (!in(lo, el, wl, slack) || !in(hi, eh, wh, slack)) continue;
            const float d = std::abs(lo - el - wl / 2) + std::abs(hi - eh - wh / 2);
            if (d >= best) continue;
            best = d;
            hit.room = m.id;
            hit.part = MapHit::Part::Exit;
            hit.side = s;
            hit.start = alongLo(s) ? m.lo + e.lo : m.hi + e.hi;
        }
    }
    if (hit.room >= 0) return hit;
    for (const auto& m : mapShown_) {
        if (!in(lo, static_cast<float>(m.lo), static_cast<float>(m.lenLo), 1) || !in(hi, static_cast<float>(m.hi), static_cast<float>(m.lenHi), 1)) continue;
        hit.room = m.id;
        hit.part = MapHit::Part::Floor;
        const float inset = std::clamp(4 / u - 1, 0.f, 1.f);  // zoomed out: walls reach into the floor
        const bool nw = lo < static_cast<float>(m.lo) + inset, se = lo >= static_cast<float>(m.lo + m.lenLo) - inset;
        const bool ne = hi < static_cast<float>(m.hi) + inset, sw = hi >= static_cast<float>(m.hi + m.lenHi) - inset;
        if ((nw || se) != (ne || sw)) {  // not a corner
            hit.part = MapHit::Part::Wall;
            hit.side = nw ? ExitSide::NW : se ? ExitSide::SE : ne ? ExitSide::NE : ExitSide::SW;
            // Block under the mouse (map positions are even).
            hit.start = 2 * static_cast<int>(std::floor((alongLo(hit.side) ? lo : hi) / 2));
        }
    }
    return hit;
}

// Mouse and keyboard; lo/hi = map position under the mouse.
void EditorApp::mapEditInput(float lo, float hi, float u, bool hovered, bool activated, bool deactivated) {
    const ImGuiIO& io = ImGui::GetIO();
    const bool typing = io.WantTextInput;
    const bool popup = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    if (mapDrag_ != MapDrag::None && mapDragVersion_ != doc_.version()) cancelMapDrag();  // undo in the middle of it
    if (mapApplyResize_) applyMapResize();
    if (mapPendingResize_.id >= 0 && !popup && !openConfirmPopup_) {  // the question was cancelled
        mapPendingResize_ = {-1, 0, 0, 0, 0};
        mapPreview_.clear();
        mapMoved_.clear();
    }
    if (!popup && !typing && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        if (mapDrag_ != MapDrag::None) cancelMapDrag();
        else if (mapPlacing_ >= 0) mapPlacing_ = -1;
        else if (mapResizing_ >= 0) mapResizing_ = -1;
        else mapSel_ = {};
    }
    mapHit_ = hovered && mapDrag_ == MapDrag::None && mapPlacing_ < 0 && mapPendingResize_.id < 0 ? mapHitTest(lo, hi, u) : MapHit{};

    // A new room follows the mouse until it is put down.
    if (mapPlacing_ >= 0) {
        const RoomDims d = roomDims(doc_.bank().room(mapPlacing_).size);
        WorldMapRoom g;
        g.id = mapPlacing_;
        g.lenLo = 2 * d.y;
        g.lenHi = 2 * d.x;
        g.lo = evenRound(lo - static_cast<float>(d.y));
        g.hi = evenRound(hi - static_cast<float>(d.x));
        mapMoved_ = {g};
        mapDragBad_ = mapOverlapsAny(map_.rooms, g);
        if (!hovered) mapMoved_.clear();
        if (hovered && activated && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            if (mapDragBad_) {
                setStatus("Room " + hexId(g.id) + " does not fit there: it overlaps another room.", true);
            } else {
                mapLayout_.place(g);
                mapSel_ = {g.id, MapHit::Part::Floor, ExitSide::NW, 0};
                setStatus("Room " + hexId(g.id) + " placed. It stays on the map only when it is linked to it before editing mode ends.");
                mapPlacing_ = -1;
                syncMapLayout();
            }
        } else if (hovered && activated && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            mapPlacing_ = -1;
        }
        if (mapPlacing_ < 0) {
            mapMoved_.clear();
            mapDragBad_ = false;
        }
        return;
    }

    if (activated && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && mapPendingResize_.id < 0) {
        mapDragLo_ = lo;
        mapDragHi_ = hi;
        mapDragVersion_ = doc_.version();
        if (mapResizing_ >= 0) {
            // Only the walls of the room being resized react; clicking elsewhere ends it.
            const MapHit w = mapWallNear(lo, hi, u);
            if (w.part == MapHit::Part::Wall) {
                mapDrag_ = MapDrag::Wall;
                mapGrab_ = w;
            } else {
                mapResizing_ = -1;
                mapSel_ = {};
            }
        } else if (mapHit_.room < 0) {
            mapSel_ = {};
        } else {
            mapGrab_ = mapHit_;
            if (mapHit_.part == MapHit::Part::Exit) {
                mapSel_ = mapHit_;
                mapDrag_ = MapDrag::Exit;
            } else {
                mapSel_ = {mapHit_.room, MapHit::Part::Floor, ExitSide::NW, 0};
                const std::size_t linked = mapLayout_.group(doc_.bank(), mapHit_.room).size();
                mapDrag_ = linked == 1 ? MapDrag::Free : io.KeyShift ? MapDrag::Group : MapDrag::Room;
            }
        }
    }

    if (mapDrag_ != MapDrag::None) {
        const int dLo = evenRound(lo - mapDragLo_), dHi = evenRound(hi - mapDragHi_);
        mapPreview_.clear();
        mapMoved_.clear();
        mapDragBad_ = false;
        const int id = mapGrab_.room;
        const WorldMapRoom* m = mapLayout_.find(id);
        if (!m) {
            cancelMapDrag();
            return;
        }
        switch (mapDrag_) {
            case MapDrag::Exit:
                if (const auto c = mapMoveExit(doc_.bank(), map_.rooms, id, mapGrab_.side, mapGrab_.start + (alongLo(mapGrab_.side) ? dLo : dHi))) {
                    if (dLo || dHi) mapPreview_ = *c;
                } else {
                    mapDragBad_ = true;
                }
                break;
            case MapDrag::Room: {
                WorldMapRoom want = *m;
                want.lo += dLo;
                want.hi += dHi;
                const WorldMapRoom got = mapMoveRoom(doc_.bank(), map_.rooms, want, &mapPreview_);
                mapDragBad_ = (dLo || dHi) && got.lo == m->lo && got.hi == m->hi;
                mapMoved_ = {got};
                break;
            }
            case MapDrag::Free: case MapDrag::Group: {
                std::vector<int> ids{id};
                if (mapDrag_ == MapDrag::Group) ids = mapLayout_.group(doc_.bank(), id);
                for (int i : ids)
                    if (const WorldMapRoom* o = mapLayout_.find(i)) {
                        mapMoved_.push_back(*o);
                        mapMoved_.back().lo += dLo;
                        mapMoved_.back().hi += dHi;
                        mapDragBad_ |= (dLo || dHi) && mapOverlapsAny(map_.rooms, mapMoved_.back(), ids);
                    }
                break;
            }
            case MapDrag::Wall: {
                const ExitSide s = mapGrab_.side;
                const int edge = (s == ExitSide::NW ? m->lo : s == ExitSide::SE ? m->lo + m->lenLo : s == ExitSide::NE ? m->hi : m->hi + m->lenHi) +
                                 (s == ExitSide::NW || s == ExitSide::SE ? dLo : dHi);
                RoomChanges c;
                const WorldMapRoom got = mapResizeRoom(doc_.bank(), map_.rooms, id, s, edge, &c);
                mapMoved_ = {got};
                const bool resized = got.lenLo != m->lenLo || got.lenHi != m->lenHi;
                mapDragBad_ = (s == ExitSide::NW || s == ExitSide::SE ? dLo : dHi) != 0 && !resized;
                if (resized) {
                    RoomBank tmp = doc_.bank();
                    mapPendingLoss_ = resizeOnMap(tmp, got, c);
                    for (const auto& k : c) mapPreview_[k.first] = tmp.room(k.first);
                    mapPreview_[id] = tmp.room(id);
                }
                break;
            }
            default: break;
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {  // dropped
            const MapDrag kind = mapDrag_;
            const RoomChanges changes = mapPreview_;
            const std::vector<WorldMapRoom> moved = mapMoved_;
            const bool bad = mapDragBad_;
            const ResizeLoss loss = mapPendingLoss_;
            cancelMapDrag();
            if (kind == MapDrag::Exit) {
                if (bad && (dLo || dHi)) setStatus("This exit cannot move: the rooms it links do not line up.", true);
                commitMapChanges(changes);
                if (mapSel_.part == MapHit::Part::Exit)
                    if (const WorldMapRoom* sel = mapLayout_.find(mapSel_.room)) {
                        const MapRect e = mapExitRect(doc_.bank().room(mapSel_.room), mapSel_.side);
                        mapSel_.start = alongLo(mapSel_.side) ? sel->lo + e.lo : sel->hi + e.hi;
                    }
            } else if (kind == MapDrag::Room) {
                if (bad) setStatus("Room " + hexId(id) + " cannot move there: its exits would no longer meet, or it would overlap a room.", true);
                else if (!moved.empty()) {
                    mapLayout_.place(moved[0]);
                    commitMapChanges(changes);
                }
            } else if (kind == MapDrag::Free || kind == MapDrag::Group) {
                if (bad) {
                    setStatus("It would overlap another room there: moved back.", true);
                } else {
                    for (const auto& o : moved) mapLayout_.place(o);
                    syncMapLayout();
                }
            } else if (kind == MapDrag::Wall && !changes.empty()) {
                mapPendingResize_ = moved[0];
                mapPendingChanges_ = changes;
                if (!loss.any()) {
                    applyMapResize();
                } else {  // keep showing it while asking
                    mapPreview_ = changes;
                    mapMoved_ = moved;
                    const RoomDims d = roomDims(roomSizeFor(moved[0].lenLo / 2, moved[0].lenHi / 2));
                    char buf[340];
                    std::snprintf(buf, sizeof buf,
                                  "At %d x %d blocks, %d block(s), %d special block(s) and %d object(s) of room $%02X would be outside.%s\n\n"
                                  "Remove them and resize the room?",
                                  d.x, d.y, loss.blocks, loss.specials, loss.objects, moved[0].id,
                                  loss.arrivals ? " So would Shadax arriving by a one-way teleporter: its pair would go too." : "");
                    askConfirm(buf, [this] { mapApplyResize_ = true; });
                }
            } else if (kind == MapDrag::Wall && bad) {
                setStatus("That wall cannot move there: it would overlap a room or pull linked exits apart.", true);
            }
        }
        return;
    }

    if (deactivated && hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right) && mapPendingResize_.id < 0) {
        if (mapResizing_ >= 0) {
            mapResizing_ = -1;
            return;
        }
        mapMenuHit_ = mapHit_;
        if (mapHit_.part == MapHit::Part::Exit) mapSel_ = mapHit_;
        else if (mapHit_.room >= 0) mapSel_ = {mapHit_.room, MapHit::Part::Floor, ExitSide::NW, 0};
        else mapSel_ = {};
        ImGui::OpenPopup("##mapeditmenu");
    }
}

// The wall of the room being resized under the mouse.
EditorApp::MapHit EditorApp::mapWallNear(float lo, float hi, float u) const {
    MapHit hit;
    const WorldMapRoom* m = mapLayout_.find(mapResizing_);
    if (!m) return hit;
    const float reach = std::max(1.5f, 8 / u);
    const float l0 = static_cast<float>(m->lo), l1 = l0 + static_cast<float>(m->lenLo), h0 = static_cast<float>(m->hi),
                h1 = h0 + static_cast<float>(m->lenHi);
    if (lo < l0 - reach || lo > l1 + reach || hi < h0 - reach || hi > h1 + reach) return hit;
    const float d[4] = {std::abs(lo - l0 + 0.5f), std::abs(hi - h0 + 0.5f), std::abs(lo - l1 - 0.5f), std::abs(hi - h1 - 0.5f)};
    const ExitSide sides[4] = {ExitSide::NW, ExitSide::NE, ExitSide::SE, ExitSide::SW};
    const int i = static_cast<int>(std::min_element(d, d + 4) - d);
    if (d[i] > reach) return hit;
    hit.room = mapResizing_;
    hit.part = MapHit::Part::Wall;
    hit.side = sides[i];
    return hit;
}

// Room `to.id` gets floor rectangle `to`; `exits` = the rooms whose exits change with it.
ResizeLoss EditorApp::resizeOnMap(RoomBank& bank, const WorldMapRoom& to, const RoomChanges& exits) const {
    const WorldMapRoom* from = mapLayout_.find(to.id);
    if (!from) return {};
    const ResizeLoss loss = mapResizeContents(bank, to.id, roomSizeFor(to.lenLo / 2, to.lenHi / 2), (from->lo - to.lo) / 2, (from->hi - to.hi) / 2);
    for (const auto& c : exits) bank.room(c.first).exits = c.second.exits;
    return loss;
}

void EditorApp::applyMapResize() {
    const WorldMapRoom to = mapPendingResize_;
    const RoomChanges changes = mapPendingChanges_;
    cancelMapDrag();
    if (to.id < 0 || !mapLayout_.find(to.id)) return;
    doc_.endCoalescing();
    doc_.beginChange();
    const ResizeLoss loss = resizeOnMap(doc_.bank(), to, changes);
    mapLayout_.place(to);
    syncMapLayout();
    const RoomDims d = roomDims(doc_.bank().room(to.id).size);
    char buf[128];
    std::snprintf(buf, sizeof buf, "Room $%02X is now %d x %d%s.", to.id, d.x, d.y, loss.any() ? "; what was outside was removed" : "");
    setStatus(buf);
}

// Highlights on top of the rooms.
void EditorApp::drawMapEditOverlay(ImDrawList* dl, const MapView& v, float lo, float hi) {
    auto quadOutline = [&](float l, float h, float wl, float wh, ImU32 col, float thick) {
        dl->AddQuad(v.at(l, h), v.at(l + wl, h), v.at(l + wl, h + wh), v.at(l, h + wh), col, thick);
    };
    auto quad = [&](float l, float h, float wl, float wh, ImU32 col) {
        dl->AddQuadFilled(v.at(l, h), v.at(l + wl, h), v.at(l + wl, h + wh), v.at(l, h + wh), col);
    };
    auto roomQuad = [&](const WorldMapRoom& m, ImU32 fill, ImU32 line) {
        const float l = static_cast<float>(m.lo) - 1, h = static_cast<float>(m.hi) - 1, wl = static_cast<float>(m.lenLo) + 2, wh = static_cast<float>(m.lenHi) + 2;
        if (fill) quad(l, h, wl, wh, fill);
        quadOutline(l, h, wl, wh, line, 2.f);
    };
    auto exitQuad = [&](const MapHit& e, ImU32 fill, ImU32 line) {
        auto one = [&](int id, ExitSide s) {
            const WorldMapRoom* m = mapShown(id);
            if (!m || !mapRoom(id).exits[static_cast<std::size_t>(s)].present) return;
            const MapRect r = mapExitRect(mapRoom(id), s);
            const float l = static_cast<float>(m->lo + r.lo), h = static_cast<float>(m->hi + r.hi);
            if (fill) quad(l, h, static_cast<float>(r.lenLo), static_cast<float>(r.lenHi), fill);
            quadOutline(l, h, static_cast<float>(r.lenLo), static_cast<float>(r.lenHi), line, 2.f);
        };
        one(e.room, e.side);
        int other = -1;
        if (mutualExit(doc_.bank(), e.room, e.side, &other)) one(other, oppositeSide(e.side));
    };
    auto wallQuad = [&](const WorldMapRoom& m, ExitSide s, ImU32 col) {
        const float l = static_cast<float>(m.lo), h = static_cast<float>(m.hi), wl = static_cast<float>(m.lenLo), wh = static_cast<float>(m.lenHi);
        switch (s) {
            case ExitSide::NW: quad(l - 1, h - 1, 1, wh + 2, col); break;
            case ExitSide::SE: quad(l + wl, h - 1, 1, wh + 2, col); break;
            case ExitSide::NE: quad(l - 1, h - 1, wl + 2, 1, col); break;
            default: quad(l - 1, h + wh, wl + 2, 1, col); break;
        }
    };
    const ImU32 cyan = IM_COL32(60, 220, 255, 255), cyanFill = IM_COL32(60, 220, 255, 70), yellow = IM_COL32(255, 255, 0, 255),
                red = IM_COL32(255, 60, 50, 255), redFill = IM_COL32(255, 60, 50, 110), orange = IM_COL32(255, 170, 40, 255);

    // Rooms that leave the map with editing mode.
    for (const auto& m : mapShown_)
        if (m.id != mapPlacing_ && std::find(mapMain_.begin(), mapMain_.end(), m.id) == mapMain_.end()) roomQuad(m, 0, orange);
    if (mapSel_.part == MapHit::Part::Floor)
        if (const WorldMapRoom* m = mapShown(mapSel_.room)) roomQuad(*m, cyanFill, cyan);
    if (mapSel_.part == MapHit::Part::Exit) exitQuad(mapSel_, cyanFill, cyan);
    if (mapResizing_ >= 0 && mapDrag_ != MapDrag::Wall)
        if (const WorldMapRoom* m = mapShown(mapResizing_)) {
            roomQuad(*m, 0, yellow);
            const MapHit w = mapWallNear(lo, hi, v.u);
            if (w.part == MapHit::Part::Wall) wallQuad(*m, w.side, IM_COL32(255, 255, 0, 200));
        }
    if (mapResizing_ < 0 && mapHit_.room >= 0) {
        if (mapHit_.part == MapHit::Part::Exit) exitQuad(mapHit_, IM_COL32(255, 255, 0, 150), yellow);
        else if (const WorldMapRoom* m = mapShown(mapHit_.room)) {
            roomQuad(*m, IM_COL32(255, 255, 255, 40), yellow);
            if (mapHit_.part == MapHit::Part::Wall) wallQuad(*m, mapHit_.side, IM_COL32(255, 255, 0, 130));
        }
    }
    if (mapDrag_ == MapDrag::Wall)
        if (const WorldMapRoom* m = mapShown(mapGrab_.room)) {
            roomQuad(*m, 0, mapDragBad_ ? red : yellow);
            wallQuad(*m, mapGrab_.side, mapDragBad_ ? redFill : IM_COL32(255, 255, 0, 200));
        }
    if (mapDrag_ == MapDrag::Exit) exitQuad(mapGrab_, 0, mapDragBad_ ? red : yellow);
    if (mapPlacing_ >= 0 || (mapDragBad_ && (mapDrag_ == MapDrag::Free || mapDrag_ == MapDrag::Group || mapDrag_ == MapDrag::Room)))
        for (const auto& m : mapMoved_) roomQuad(m, mapDragBad_ ? redFill : cyanFill, mapDragBad_ ? red : cyan);
}

const char* EditorApp::mapEditHint() const {
    if (mapPlacing_ >= 0) return "Click to place the room, right-click or Esc to cancel";
    if (mapResizing_ >= 0) return "Drag a wall of the room; click elsewhere or press Esc when done";
    if (mapDrag_ == MapDrag::Room) return "Linked rooms slide along their exits";
    return "Drag exits and rooms; right-click exits, walls, rooms or empty space";
}

void EditorApp::drawMapEditMenu() {
    if (ImGui::BeginPopup("##mapeditmenu")) {
        const MapHit h = mapMenuHit_;
        const RoomBank& bank = doc_.bank();
        if (h.room >= 0 && !mapLayout_.find(h.room)) {
            ImGui::CloseCurrentPopup();
        } else if (h.part == MapHit::Part::Exit) {
            const Exit& e = bank.room(h.room).exits[static_cast<std::size_t>(h.side)];
            int other = -1;
            const bool pair = mutualExit(bank, h.room, h.side, &other);
            ImGui::TextDisabled("%s exit of room %s", exitSideName(h.side), hexId(h.room).c_str());
            ImGui::Separator();
            const std::string label = pair ? "Remove exit between rooms " + hexId(h.room) + " and " + hexId(other)
                                           : "Remove exit to room " + hexId(e.destination) + " (one-way)";
            if (ImGui::MenuItem(label.c_str(), nullptr, false, e.present)) {
                mapSel_ = {};
                commitMapChanges(mapRemoveExit(bank, h.room, h.side));
                setStatus(pair ? "Exit removed from both rooms." : "Exit removed.");
            }
        } else if (h.part == MapHit::Part::Wall) {
            ImGui::TextDisabled("%s wall of room %s", exitSideName(h.side), hexId(h.room).c_str());
            ImGui::Separator();
            const auto links = mapLinks(bank, map_.rooms, h.room, h.side);
            for (const auto& l : links) {
                const std::string label = "Link with room " + hexId(l.id);
                if (ImGui::MenuItem(label.c_str(), nullptr, false, l.problem.empty())) {
                    commitMapChanges(mapLinkRooms(bank, map_.rooms, h.room, h.side, l, h.start));
                    setStatus("Rooms " + hexId(h.room) + " and " + hexId(l.id) + " linked.");
                    break;
                }
                if (!l.problem.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Not possible: %s.", l.problem.c_str());
            }
            if (links.empty()) ImGui::MenuItem("Link rooms (no room next to this wall)", nullptr, false, false);
        } else if (h.part == MapHit::Part::Floor) {
            ImGui::TextDisabled("Room %s", hexId(h.room).c_str());
            ImGui::Separator();
            if (ImGui::MenuItem("Resize room")) {
                mapResizing_ = h.room;
                mapSel_ = {};
            }
            bool any = !mapRemoveAllExits(bank, h.room).empty();
            if (ImGui::MenuItem("Remove all exits", nullptr, false, any)) {
                commitMapChanges(mapRemoveAllExits(bank, h.room));
                setStatus("All exits of room " + hexId(h.room) + " and those leading to it removed.");
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Also hole and ceiling exits, and the exits of other rooms that lead here.\nEverything else in the room stays.");
            if (ImGui::MenuItem("Remove room")) {
                doc_.endCoalescing();
                doc_.beginChange();
                mapRemoveRoom(doc_.bank(), h.room);
                mapLayout_.remove(h.room);
                mapSel_ = {};
                syncMapLayout();
                setStatus("Room " + hexId(h.room) + " is now an empty placeholder; exits that led to it were removed. Undo with Ctrl+Z.");
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("The room becomes an empty placeholder: its contents and its key/detonator/staff piece rules are cleared,\n"
                                  "and exits that lead to it (hole and ceiling too) are removed from the other rooms.");
        } else {
            mapCandidates_ = mapCandidates(bank, map_.rooms);
            if (ImGui::MenuItem("Add room...", nullptr, false, !mapCandidates_.empty())) {
                mapPick_ = -1;
                openMapAdd_ = true;
            }
            if (mapCandidates_.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("No placeholder rooms or rooms without side exits are left.");
        }
        ImGui::EndPopup();
    }
    if (openMapAdd_) {
        ImGui::OpenPopup("Add room to the map");
        openMapAdd_ = false;
    }
    ImGui::SetNextWindowSize(ImVec2(380, 420), ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Add room to the map")) {
        ImGui::TextDisabled("Placeholders and rooms without side exits:");
        bool add = false;
        if (ImGui::BeginTable("##cand", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit,
                              ImVec2(0, -ImGui::GetFrameHeightWithSpacing()))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("ID");
            ImGui::TableSetupColumn("Size");
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableHeadersRow();
            for (const auto& c : mapCandidates_) {
                const Room& r = doc_.bank().room(c.id);
                const RoomDims d = roomDims(r.size);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                if (ImGui::Selectable(hexId(c.id).c_str(), mapPick_ == c.id, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)) {
                    mapPick_ = c.id;
                    add |= ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
                }
                ImGui::TableNextColumn();
                ImGui::Text("%dx%d", d.x, d.y);
                ImGui::TableNextColumn();
                if (c.placeholder) ImGui::TextDisabled("placeholder");
                else if (c.vertical) ImGui::TextUnformatted("linked by hole/ceiling only");
                else ImGui::TextUnformatted("not linked");
            }
            ImGui::EndTable();
        }
        ImGui::BeginDisabled(mapPick_ < 0);
        add |= ImGui::Button("Add", ImVec2(100, 0));
        ImGui::EndDisabled();
        ImGui::SameLine();
        const bool cancel = ImGui::Button("Cancel", ImVec2(100, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape);
        if (add && mapPick_ >= 0) {
            mapPlacing_ = mapPick_;
            mapSel_ = {};
        }
        if ((add && mapPick_ >= 0) || cancel) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

}  // namespace sol
