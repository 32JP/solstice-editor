// Wall-climber routes: drawing (palette-aware colours, turning points, $FF loop marker), the
// route editing mode (drag turning points) and the route panel. See core/climber_routes.hpp.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "app/editor_app.hpp"
#include "core/objects.hpp"
#include "emu/nes.hpp"
#include "imgui.h"

namespace sol {

namespace {

const char* const kDirShort[4] = {"SE", "SW", "NW", "NE"};
const char* const kDirLong[4] = {"SE (down-right)", "SW (down-left)", "NW (up-left)", "NE (up-right)"};

Vec2 unitVec(Vec2 v) {
    const float l = std::sqrt(v.x * v.x + v.y * v.y);
    return l > 0 ? Vec2{v.x / l, v.y / l} : Vec2{0, 0};
}

int roundTo4(float v) { return std::clamp(static_cast<int>(std::lround(v / 4.f)) * 4, 0, kRouteMaxCoordinate); }

}  // namespace

bool EditorApp::selectedIsClimber() const {
    if (selected_.kind != Kind::Object || selected_.index < 0 || selected_.index >= static_cast<int>(work_.sprites.size()))
        return false;
    const ObjectInfo info = objectInfo(doc_.baseRom(), work_.sprites[static_cast<std::size_t>(selected_.index)].id, doc_.bank().objectEdits);
    return info.move == ObjMove::Climber && info.route >= 0 && info.route < kRouteCount && workRoutes_.loaded;
}

void EditorApp::enterRouteMode() {
    if (!selectedIsClimber()) return;
    setTool(Tool::EditRoute);
    focusObjectsTab_ = true;
    setStatus("Route editing: drag the numbered turning points, right-drag the climber. Esc or R when done.");
}

void EditorApp::setRouteAdding(bool on) {
    const bool was = routeAddFor_.kind != Kind::None;
    routeAddFor_ = on ? selected_ : Pick{};
    routeGhost_.clear();
    routeHover_ = -1;
    if (on) setStatus("Click in the room to add route entries. Click where the climber starts to close the route.");
    else if (was) setStatus("Done adding route entries.");
}

void EditorApp::routeFloorPoint(Vec2 p, int& x, int& y) const {
    // The highest block top under the mouse, else the floor (its nearest point when the mouse is outside).
    for (int level = 6; level >= 0; --level) {
        const Vec2 c = iso_.objectCellAt(work_.size, {p.x, p.y - 4.f}, static_cast<float>(level));
        int lo = static_cast<int>(std::lround(c.x)), hi = static_cast<int>(std::lround(c.y));
        const RoomDims d = iso_.dims(work_.size);
        const int loMax = std::min(2 * (d.y - 1), (kRouteMaxCoordinate - 12) / 8), hiMax = std::min(2 * (d.x - 1), (kRouteMaxCoordinate - 12) / 8);
        if (level > 0 && (lo < 0 || hi < 0 || lo > loMax || hi > hiMax)) continue;
        x = std::clamp(hi, 0, hiMax) * 8 + 12;
        y = std::clamp(lo, 0, loMax) * 8 + 12;
        const int z = level * 8 + 8;
        if (level == 0 || climberRestZ(work_, x, y, z) == z) return;
    }
}

RouteSimulation EditorApp::routeSimFor(const Sprite& s) const {
    const ObjectInfo info = objectInfo(doc_.baseRom(), s.id, doc_.bank().objectEdits);
    if (!workRoutes_.loaded || info.route < 0 || info.route >= kRouteCount) return {};
    const RoomDims dims = iso_.dims(work_.size);
    RouteSimulation sim = simulateClimberRoute(workRoutes_.route(info.route), (s.dirZ >> 4) & 3, objectGameX(s.xy),
                                               objectGameY(s.xy), dims.x * 16 - 4, dims.y * 16 - 4);
    followClimberTerrain(sim, work_, objectGameZ(s.dirZ));  // climbs onto blocks, falls off them
    return sim;
}

Vec2 EditorApp::routePoint(int x, int y, int z) const {
    // Centre of the surface the climber stands on (box top + 20, like the object shadows),
    // not the box bottom, so the path runs through the middle of the floor tiles/blocks.
    Vec2 v = iso_.objectFoot(work_.size, (static_cast<float>(y) - 12.f) / 8.f, (static_cast<float>(x) - 12.f) / 8.f,
                             static_cast<float>(z));
    v.y -= 12.f;
    return v;
}

std::vector<ImU32> EditorApp::climberColours() const {
    // Bright candidates; each climber takes the free one furthest from the room's three colours.
    struct C {
        int r, g, b;
    };
    static const C kCandidates[] = {{255, 80, 255}, {60, 230, 255}, {255, 235, 60}, {120, 255, 90},
                                    {255, 150, 40}, {245, 245, 245}, {255, 70, 70},  {120, 140, 255}};
    std::vector<C> pal;
    for (u8 c : work_.palette) {
        const std::uint32_t v = emu::Nes::colorRgba(c);
        pal.push_back({static_cast<int>((v >> 16) & 0xFF), static_cast<int>((v >> 8) & 0xFF), static_cast<int>(v & 0xFF)});
    }
    auto score = [&](const C& c) {
        int best = 1 << 30;
        for (const auto& p : pal) {
            const int dr = c.r - p.r, dg = c.g - p.g, db = c.b - p.b;
            best = std::min(best, 2 * dr * dr + 4 * dg * dg + 3 * db * db);
        }
        return best;
    };
    std::vector<ImU32> out(work_.sprites.size(), IM_COL32(255, 110, 200, 230));
    std::vector<bool> used(std::size(kCandidates), false);
    for (std::size_t i = 0; i < work_.sprites.size(); ++i) {
        if (objectInfo(doc_.baseRom(), work_.sprites[i].id, doc_.bank().objectEdits).move != ObjMove::Climber) continue;
        int pick = -1, bestScore = -1;
        for (std::size_t k = 0; k < std::size(kCandidates); ++k)
            if (!used[k] && score(kCandidates[k]) > bestScore) {
                bestScore = score(kCandidates[k]);
                pick = static_cast<int>(k);
            }
        if (pick < 0) continue;
        used[static_cast<std::size_t>(pick)] = true;
        const C& c = kCandidates[pick];
        out[i] = IM_COL32(c.r, c.g, c.b, 255);
    }
    return out;
}

void EditorApp::drawClimberRoute(ImDrawList* dl, Vec2 origin, float zoom, const Sprite& s, int index, bool emphasise,
                                 Vec2 labelAt) {
    auto S = [&](Vec2 v) { return ImVec2(origin.x + v.x * zoom, origin.y + v.y * zoom); };
    const ObjectInfo info = objectInfo(doc_.baseRom(), s.id, doc_.bank().objectEdits);
    const bool editing = tool_ == Tool::EditRoute && selected_ == Pick{Kind::Object, index};
    const auto colours = climberColours();
    const ImU32 col = colours[static_cast<std::size_t>(index)];
    const ImU32 shade = IM_COL32(0, 0, 0, 200);
    const float thick = editing ? 2.6f : (emphasise ? 2.2f : 1.6f);
    auto label = [&](const char* text, Vec2 anchorBottomCentre, ImU32 c) {
        const ImVec2 sz = ImGui::CalcTextSize(text);
        const ImVec2 a = S(anchorBottomCentre);
        const ImVec2 tl(a.x - sz.x / 2 - 3, a.y - sz.y - 2);
        dl->AddRectFilled(tl, ImVec2(a.x + sz.x / 2 + 3, a.y), IM_COL32(0, 0, 0, 170), 3.f);
        dl->AddText(ImVec2(tl.x + 3, tl.y + 1), c, text);
    };
    auto head = [&](Vec2 at, Vec2 dir, float h, ImU32 c) {
        const Vec2 n{-dir.y, dir.x};
        const ImVec2 a = S(at), b1 = S({at.x - dir.x * h + n.x * h * 0.65f, at.y - dir.y * h + n.y * h * 0.65f}),
                     b2 = S({at.x - dir.x * h - n.x * h * 0.65f, at.y - dir.y * h - n.y * h * 0.65f});
        dl->AddTriangleFilled(a, b1, b2, c);
        dl->AddTriangle(a, b1, b2, shade, 1.f);
    };

    const RouteSimulation sim = routeSimFor(s);
    char text[64];
    // What a click would add ("Add entries via room editor"): drawn last, on top.
    auto ghost = [&] {
        if (!editing || !routeAdding() || routeMoving_) return;
        const ImU32 white = IM_COL32(255, 255, 255, 255);
        for (const auto& seg : routeGhost_) {
            std::vector<ImVec2> pts;
            for (const auto& q : seg.path) pts.push_back(S(routePoint(q.x, q.y, q.z)));
            dl->AddPolyline(pts.data(), static_cast<int>(pts.size()), shade, 0, thick + 2.f);
            dl->AddPolyline(pts.data(), static_cast<int>(pts.size()), white, 0, thick);
        }
        for (std::size_t i = 0; i < routeGhost_.size(); ++i) {
            const RouteSegment& seg = routeGhost_[i];
            const ImVec2 c = S(routePoint(seg.x1, seg.y1, seg.z1));
            const float r = 5.5f + zoom * 1.5f;
            dl->AddCircleFilled(c, r + 1.5f, shade);
            dl->AddCircleFilled(c, r, white);
            char num[16];
            std::snprintf(num, sizeof num, "%d", routeGhostEntry_ + static_cast<int>(i) + 1);
            const ImVec2 sz = ImGui::CalcTextSize(num);
            dl->AddText(ImVec2(c.x - sz.x / 2, c.y - sz.y / 2), IM_COL32(0, 0, 0, 255), num);
        }
    };
    if (sim.start < 0) {
        if (editing) {  // where the first entry starts from
            const int z = climberRestZ(work_, objectGameX(s.xy), objectGameY(s.xy), objectGameZ(s.dirZ));
            const ImVec2 c = S(routePoint(objectGameX(s.xy), objectGameY(s.xy), z));
            const float r = 2.2f * zoom;
            dl->AddRectFilled(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), col);
            dl->AddRect(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), shade);
        }
        ghost();
        if (workRoutes_.route(info.route).empty()) std::snprintf(text, sizeof text, "route $%02X: no entries", info.route);
        else std::snprintf(text, sizeof text, "route $%02X: no %s entry", info.route, kDirShort[(s.dirZ >> 4) & 3]);
        label(text, labelAt, IM_COL32(255, 90, 90, 255));
        return;
    }

    // Path: dark underlay, colour on top, an arrowhead in the middle of each leg (walking direction).
    // Each leg follows the height: straight up where the climber climbs a block, down where it
    // walks off one.
    // While entries are being added, only up to the last one: the way back to entry 1 is not made yet.
    const int lastEntry = static_cast<int>(workRoutes_.route(info.route).size()) - 1;
    const int lastSeg = editing && routeAdding() ? sim.firstSegmentOf(lastEntry) : -1;
    for (const auto& seg : sim.segments) {
        if (lastSeg >= 0 && &seg - sim.segments.data() > lastSeg) break;
        std::vector<ImVec2> pts;
        for (const auto& q : seg.path) pts.push_back(S(routePoint(q.x, q.y, q.z)));
        if (pts.size() < 2) pts.push_back(pts.empty() ? S(routePoint(seg.x1, seg.y1, seg.z1)) : pts.back());
        dl->AddPolyline(pts.data(), static_cast<int>(pts.size()), shade, 0, thick + 2.f);
        dl->AddPolyline(pts.data(), static_cast<int>(pts.size()), col, 0, thick);
        // Arrowhead on the longest level piece (the walking direction).
        Vec2 a = routePoint(seg.x0, seg.y0, seg.z0), b = routePoint(seg.x1, seg.y1, seg.z1);
        float len = 0.f;
        for (std::size_t i = 0; i + 1 < seg.path.size(); ++i) {
            const auto& p0 = seg.path[i];
            const auto& p1 = seg.path[i + 1];
            if (p0.x == p1.x && p0.y == p1.y) continue;  // climbing in place
            const Vec2 u = routePoint(p0.x, p0.y, p0.z), v = routePoint(p1.x, p1.y, p1.z);
            const float l = std::hypot(v.x - u.x, v.y - u.y);
            if (l > len) len = l, a = u, b = v;
        }
        // Direction on screen of the walking direction itself (pieces that fall are slanted).
        const Vec2 flat0 = routePoint(seg.x0, seg.y0, 8), flat1 = routePoint(seg.x1, seg.y1, 8);
        const Vec2 d = unitVec({flat1.x - flat0.x, flat1.y - flat0.y});
        if (seg.stuck) {
            head(b, d, 4.f, col);
            const ImVec2 c = S(b);
            const float r = 3.f * zoom;
            dl->AddLine(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), IM_COL32(255, 60, 60, 255), 2.f);
            dl->AddLine(ImVec2(c.x - r, c.y + r), ImVec2(c.x + r, c.y - r), IM_COL32(255, 60, 60, 255), 2.f);
        } else if (len > 8.f) {
            head({(a.x + b.x) / 2 + d.x * 2, (a.y + b.y) / 2 + d.y * 2}, d, 3.5f, col);
        }
        if (editing && len > 14.f) {
            const ImVec2 m = S({(a.x + b.x) / 2 - d.y * 5, (a.y + b.y) / 2 + d.x * 5});
            dl->AddText(ImVec2(m.x - 7, m.y - 6), col, kDirShort[seg.dir]);
        }
    }
    // Start: where the climber stands.
    {
        const ImVec2 c = S(routePoint(objectGameX(s.xy), objectGameY(s.xy),
                                      sim.segments.empty() ? objectGameZ(s.dirZ) : sim.segments[0].z0));
        const float r = 2.2f * zoom;
        dl->AddRectFilled(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), col);
        dl->AddRect(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), shade);
    }
    // Turning points: numbered in edit mode.
    const int n = static_cast<int>(workRoutes_.route(info.route).size());
    for (int e = 0; e < n; ++e) {
        const int si = sim.firstSegmentOf(e);
        if (si < 0) continue;
        const RouteSegment& seg = sim.segments[static_cast<std::size_t>(si)];
        const Vec2 pt = routePoint(seg.x1, seg.y1, seg.z1);
        if (editing) {
            const bool hot = e == routeHover_ || e == routeDrag_;
            const float r = 5.5f + zoom * 1.5f;
            dl->AddCircleFilled(S(pt), r + 1.5f, shade);
            dl->AddCircleFilled(S(pt), r, hot ? IM_COL32(255, 255, 255, 255) : col);
            std::snprintf(text, sizeof text, "%d", e + 1);
            const ImVec2 sz = ImGui::CalcTextSize(text);
            dl->AddText(ImVec2(S(pt).x - sz.x / 2, S(pt).y - sz.y / 2), IM_COL32(0, 0, 0, 255), text);
        } else if (!seg.stuck) {
            dl->AddCircleFilled(S(pt), 1.8f * zoom, col);
        }
    }
    ghost();
    if (!drawing_.labels) return;
    const bool stuck = sim.stuck && lastSeg < 0;  // an unfinished route is not a mistake
    std::snprintf(text, sizeof text, "climbs, route $%02X%s", info.route, stuck ? " (walks into wall)" : "");
    label(text, labelAt, stuck ? IM_COL32(255, 120, 90, 255) : col);
}

void EditorApp::routeCanvasInput(Vec2 p, bool canvasHovered) {
    if (!selectedIsClimber()) return;
    const Sprite& s = work_.sprites[static_cast<std::size_t>(selected_.index)];
    const ObjectInfo info = objectInfo(doc_.baseRom(), s.id, doc_.bank().objectEdits);
    std::vector<RouteEntry>& route = workRoutes_.route(info.route);

    // The right button moves the climber itself.
    if (routeMoving_) {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
            routeMoving_ = dragging_ = false;
            return;
        }
        int lo, hi, zz;
        pickPos(selected_, lo, hi, zz);
        const Vec2 c = iso_.objectCellAt(work_.size, p, static_cast<float>(zz));
        moveSelection(static_cast<int>(std::lround(c.x - dragOffset_.x)) - lo, static_cast<int>(std::lround(c.y - dragOffset_.y)) - hi, 0);
        return;
    }
    if (canvasHovered && routeDrag_ < 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        const Vec2 o = objectBox(selected_.index);
        if (p.x >= o.x && p.x < o.x + 16 && p.y >= o.y && p.y < o.y + 32) {
            setSelection({selected_}, selected_);  // only the climber
            int lo, hi, zz;
            pickPos(selected_, lo, hi, zz);
            const Vec2 c = iso_.objectCellAt(work_.size, p, static_cast<float>(zz));
            dragOffset_ = {c.x - static_cast<float>(lo), c.y - static_cast<float>(hi)};
            routeMoving_ = dragging_ = true;  // one undo step for the whole drag
            routeHover_ = -1;
            return;
        }
    }
    if (routeAdding()) {
        routeAddInput(p, canvasHovered);
        return;
    }
    const RouteSimulation sim = routeSimFor(s);

    if (routeDrag_ >= 0) {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) || routeDrag_ >= static_cast<int>(route.size())) {
            routeDrag_ = -1;
            dragging_ = false;
            return;
        }
        // Mouse -> game X/Y at the height of the point being dragged (drawn at box top + 20).
        // (Kept from when it was grabbed, so the point does not jump while it crosses blocks.)
        const Vec2 c = iso_.objectCellAt(work_.size, {p.x, p.y - 4.f}, static_cast<float>(routeDragLevel_));
        const int gx = roundTo4(c.y * 8.f + 12.f), gy = roundTo4(c.x * 8.f + 12.f);
        RouteEntry& e = route[static_cast<std::size_t>(routeDrag_)];
        e.value = (e.dir & 1) ? gx : gy;
        // The other coordinate of this turning point is set by the leg before it (when that leg
        // runs along the other axis), so the point follows the mouse in both directions.
        const int si = sim.firstSegmentOf(routeDrag_);
        if (si > 0) {
            const int pe = sim.segments[static_cast<std::size_t>(si - 1)].entry;
            RouteEntry& prev = route[static_cast<std::size_t>(pe)];
            if (pe != routeDrag_ && (prev.dir & 1) != (e.dir & 1)) prev.value = (prev.dir & 1) ? gx : gy;
        }
        return;
    }

    routeHover_ = -1;
    if (!canvasHovered) return;
    float best = 6.f;  // NES pixels
    for (int e = 0; e < static_cast<int>(route.size()); ++e) {
        const int si = sim.firstSegmentOf(e);
        if (si < 0) continue;
        const RouteSegment& seg = sim.segments[static_cast<std::size_t>(si)];
        const Vec2 pt = routePoint(seg.x1, seg.y1, seg.z1);
        const float d = std::hypot(pt.x - p.x, pt.y - p.y);
        if (d < best) {
            best = d;
            routeHover_ = e;
        }
    }
    if (routeHover_ >= 0) {
        const RouteEntry& e = route[static_cast<std::size_t>(routeHover_)];
        ImGui::SetTooltip("Point %d: walking %s, turn at %s = %d\nDrag to move it.", routeHover_ + 1, kDirShort[e.dir],
                          (e.dir & 1) ? "X" : "Y", e.value);
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            routeDrag_ = routeHover_;
            routeDragLevel_ = (sim.segments[static_cast<std::size_t>(sim.firstSegmentOf(routeHover_))].z1 - 8) / 8;
            dragging_ = true;  // one undo step for the whole drag
        }
    }
}

void EditorApp::routeAddInput(Vec2 p, bool canvasHovered) {
    routeGhost_.clear();
    routeHover_ = -1;
    if (!canvasHovered) return;
    Sprite& s = work_.sprites[static_cast<std::size_t>(selected_.index)];
    const int number = objectInfo(doc_.baseRom(), s.id, doc_.bank().objectEdits).route;
    std::vector<RouteEntry>& route = workRoutes_.route(number);
    int x = 0, y = 0;
    routeFloorPoint(p, x, y);
    const RoomDims dims = iso_.dims(work_.size);
    const RouteExtension ext = extendRouteTo(route, (s.dirZ >> 4) & 3, objectGameX(s.xy), objectGameY(s.xy), dims.x * 16 - 4,
                                             dims.y * 16 - 4, x, y);
    const bool click = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    if (ext.entries.empty()) {
        if (click) setStatus("The route is at this point already.");
        return;
    }
    if (workRoutes_.bytesUsed() + static_cast<int>(ext.entries.size()) > workRoutes_.poolSize) {
        ImGui::SetTooltip("No room for more entries: the routes use %d of %d bytes.", workRoutes_.bytesUsed(), workRoutes_.poolSize);
        if (click) setStatus("No room for more route entries. Remove entries from this or another route first.", true);
        return;
    }
    // Tried on the working copy; taken back unless it is clicked.
    const std::size_t before = route.size();
    const u8 dirBefore = s.dirZ;
    route.insert(route.end(), ext.entries.begin(), ext.entries.end());
    s.dirZ = static_cast<u8>((s.dirZ & 0xCF) | (ext.startDir << 4));
    const RouteSimulation sim = routeSimFor(s);
    bool reached = true;
    routeGhostEntry_ = static_cast<int>(before);
    for (std::size_t e = before; e < route.size(); ++e) {
        const int si = sim.firstSegmentOf(static_cast<int>(e));
        if (si < 0 || sim.segments[static_cast<std::size_t>(si)].stuck) reached = false;
        else routeGhost_.push_back(sim.segments[static_cast<std::size_t>(si)]);
    }
    if (!reached) ImGui::SetTooltip("Not reached: the climber walks into a wall before this.");
    if (click && reached) {
        routeGhost_.clear();
        return;
    }
    if (click) setStatus("Not added: the climber walks into a wall before it gets there. Fix the entries before it first.", true);
    route.resize(before);
    s.dirZ = dirBefore;
}

void EditorApp::drawRoutePanel(const Sprite& s, int index) {
    const ObjectInfo info = objectInfo(doc_.baseRom(), s.id, doc_.bank().objectEdits);
    if (!workRoutes_.loaded || info.route < 0 || info.route >= kRouteCount) return;
    const bool editing = tool_ == Tool::EditRoute && selected_ == Pick{Kind::Object, index};
    std::vector<RouteEntry>& route = workRoutes_.route(info.route);
    const RouteSimulation sim = routeSimFor(s);

    ImGui::TextColored(ImVec4(1, 0.75f, 0.9f, 1), "Wall climber route $%02X", info.route);
    ImGui::SameLine();
    bool clear = false;
    if (editing) {
        if (ImGui::SmallButton("Done (Esc)")) setTool(Tool::SelectObjects);
        ImGui::SameLine();
        ImGui::BeginDisabled(route.empty());
        clear = ImGui::SmallButton("Clear");
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Removes all entries of this route.");
    } else if (ImGui::SmallButton("Edit route (R)")) {
        selected_ = {Kind::Object, index};
        enterRouteMode();
    }

    // Who else uses this route data (shared route numbers, other climber IDs, rooms).
    std::vector<int> ids;
    const auto shared = workRoutes_.sharedWith(info.route);
    for (int id = 0x1C; id <= 0x41; ++id) {
        const ObjectInfo o = objectInfo(doc_.baseRom(), static_cast<u8>(id), doc_.bank().objectEdits);
        if (o.move == ObjMove::Climber && std::find(shared.begin(), shared.end(), o.route) != shared.end()) ids.push_back(id);
    }
    std::string idList, roomList;
    std::vector<int> rooms;
    char b[16];
    for (int id : ids) {
        std::snprintf(b, sizeof b, "%s$%02X", idList.empty() ? "" : ", ", id);
        idList += b;
        for (int r : roomsWithObject(static_cast<u8>(id), current_, index))
            if (std::find(rooms.begin(), rooms.end(), r) == rooms.end()) rooms.push_back(r);
    }
    std::sort(rooms.begin(), rooms.end());
    for (int r : rooms) {
        std::snprintf(b, sizeof b, "%s$%02X", roomList.empty() ? "" : ", ", r);
        roomList += b;
    }
    if (clear) {
        const auto doClear = [this, number = info.route] {
            workRoutes_.route(number).clear();
            routeDrag_ = routeHover_ = -1;
            setStatus("Route cleared. Give it new entries: climbers without a route go astray in the game.");
        };
        if (rooms.empty()) {
            doClear();
        } else {
            std::snprintf(b, sizeof b, "$%02X", info.route);
            askConfirm(std::string("Climber route ") + b + " is also used by other climbers, in room" + (rooms.size() > 1 ? "s " : " ") + roomList +
                           ". Clearing it removes their route too.",
                       doClear, "Clear anyway");
        }
    }
    ImGui::PushTextWrapPos(0);
    ImGui::TextDisabled("Used by object ID%s %s.", ids.size() > 1 ? "s" : "", idList.c_str());
    if (!rooms.empty())
        ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1), "Also used in room%s %s: changes apply there too.",
                           rooms.size() > 1 ? "s" : "", roomList.c_str());
    ImGui::TextDisabled("Walk in a direction until X (SW/NE) or Y (SE/NW) reaches the value, then take the next "
                        "entry's direction. Starts at the first entry with the object's direction.");
    ImGui::PopTextWrapPos();

    ImGui::BeginDisabled(!editing);
    int remove = -1;
    for (int k = 0; k < static_cast<int>(route.size()); ++k) {
        RouteEntry& e = route[static_cast<std::size_t>(k)];
        ImGui::PushID(1000 + k);
        ImGui::AlignTextToFramePadding();
        const bool reached = sim.firstSegmentOf(k) >= 0;
        ImGui::Text("%s%2d", k == sim.start ? ">" : " ", k + 1);
        if (ImGui::IsItemHovered() && k == sim.start) ImGui::SetTooltip("The climber starts with this entry.");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(130);
        if (ImGui::BeginCombo("##d", kDirLong[e.dir])) {
            for (int d = 0; d < 4; ++d)
                if (ImGui::Selectable(kDirLong[d], d == e.dir)) e.dir = d;
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::TextUnformatted((e.dir & 1) ? "until X" : "until Y");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(90);
        int v = e.value;
        if (ImGui::InputInt("##v", &v, 4, 16)) e.value = roundTo4(static_cast<float>(v));
        if (route.size() > 1) {
            ImGui::SameLine();
            if (ImGui::SmallButton("x")) remove = k;
        }
        if (!reached) {
            ImGui::SameLine();
            ImGui::TextDisabled("not reached");
        }
        ImGui::PopID();
    }
    if (remove >= 0) route.erase(route.begin() + remove);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("   End, back to entry 1");
    const int used = workRoutes_.bytesUsed();
    ImGui::BeginDisabled(used >= workRoutes_.poolSize);
    if (ImGui::SmallButton("Add entry to the list")) {
        RouteEntry e;
        e.dir = route.empty() ? 0 : (route.back().dir + 1) & 3;
        e.value = 64;
        route.push_back(e);
    }
    ImGui::EndDisabled();
    if (editing && routeAdding()) {
        ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(125, 55, 200, 255));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(150, 80, 225, 255));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, IM_COL32(105, 40, 175, 255));
        if (ImGui::SmallButton("Done adding entries")) setRouteAdding(false);
        ImGui::PopStyleColor(3);
    } else {
        ImGui::BeginDisabled(used >= workRoutes_.poolSize);
        if (ImGui::SmallButton("Add entries via room editor")) setRouteAdding(true);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip(used >= workRoutes_.poolSize ? "No room: remove entries from this or another route first."
                                                           : "Click in the room to add the next points of the route.");
    }
    ImGui::EndDisabled();
    ImGui::TextDisabled("route data %d / %d bytes (all routes)", used, workRoutes_.poolSize);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("All 18 routes share %d bytes in bank %d. Entries marked \"not reached\" can be\n"
                          "removed to make room (in the climber's own room; check the other rooms using it).",
                          workRoutes_.poolSize, doc_.expanded() ? 4 : 3);
}

}  // namespace sol
