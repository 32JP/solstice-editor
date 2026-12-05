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
    const ObjectInfo info = objectInfo(doc_.baseRom(), work_.sprites[static_cast<std::size_t>(selected_.index)].id);
    return info.move == ObjMove::Climber && info.route >= 0 && info.route < kRouteCount && workRoutes_.loaded;
}

void EditorApp::enterRouteMode() {
    if (!selectedIsClimber()) return;
    setTool(Tool::EditRoute);
    focusObjectsTab_ = true;
    setStatus("Route editing: drag the numbered turning points. Esc or R when done.");
}

RouteSimulation EditorApp::routeSimFor(const Sprite& s) const {
    const ObjectInfo info = objectInfo(doc_.baseRom(), s.id);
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
        if (objectInfo(doc_.baseRom(), work_.sprites[i].id).move != ObjMove::Climber) continue;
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
    const ObjectInfo info = objectInfo(doc_.baseRom(), s.id);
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
    if (sim.start < 0) {
        std::snprintf(text, sizeof text, "route $%02X: no %s entry", info.route, kDirShort[(s.dirZ >> 4) & 3]);
        label(text, labelAt, IM_COL32(255, 90, 90, 255));
        return;
    }

    // Path: dark underlay, colour on top, an arrowhead in the middle of each leg (walking direction).
    // Each leg follows the height: straight up where the climber climbs a block, down where it
    // walks off one.
    for (const auto& seg : sim.segments) {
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
    // Turning points: numbered in edit mode; $FF marks where the route starts again at entry 1.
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
        if (seg.loops) {
            const ImVec2 c = S({pt.x + 6, pt.y - 7});
            std::snprintf(text, sizeof text, "$FF > 1");
            const ImVec2 sz = ImGui::CalcTextSize(text);
            dl->AddRectFilled(ImVec2(c.x - 2, c.y - 1), ImVec2(c.x + sz.x + 2, c.y + sz.y + 1), IM_COL32(0, 0, 0, 200), 3.f);
            dl->AddRect(ImVec2(c.x - 2, c.y - 1), ImVec2(c.x + sz.x + 2, c.y + sz.y + 1), col, 3.f);
            dl->AddText(c, col, text);
        }
    }
    std::snprintf(text, sizeof text, "climbs, route $%02X%s", info.route, sim.stuck ? " (walks into wall)" : "");
    label(text, labelAt, sim.stuck ? IM_COL32(255, 120, 90, 255) : col);
}

void EditorApp::routeCanvasInput(Vec2 p, bool canvasHovered) {
    if (!selectedIsClimber()) return;
    const Sprite& s = work_.sprites[static_cast<std::size_t>(selected_.index)];
    const ObjectInfo info = objectInfo(doc_.baseRom(), s.id);
    std::vector<RouteEntry>& route = workRoutes_.route(info.route);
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

void EditorApp::drawRoutePanel(const Sprite& s, int index) {
    const ObjectInfo info = objectInfo(doc_.baseRom(), s.id);
    if (!workRoutes_.loaded || info.route < 0 || info.route >= kRouteCount) return;
    const bool editing = tool_ == Tool::EditRoute && selected_ == Pick{Kind::Object, index};
    std::vector<RouteEntry>& route = workRoutes_.route(info.route);
    const RouteSimulation sim = routeSimFor(s);

    ImGui::TextColored(ImVec4(1, 0.75f, 0.9f, 1), "Wall climber route $%02X", info.route);
    ImGui::SameLine();
    if (editing) {
        if (ImGui::SmallButton("Done (Esc)")) setTool(Tool::SelectObjects);
    } else if (ImGui::SmallButton("Edit route (R)")) {
        selected_ = {Kind::Object, index};
        enterRouteMode();
    }

    // Who else uses this route data (shared route numbers, other climber IDs, rooms).
    std::vector<int> ids;
    const auto shared = workRoutes_.sharedWith(info.route);
    for (int id = 0x1C; id <= 0x41; ++id) {
        const ObjectInfo o = objectInfo(doc_.baseRom(), static_cast<u8>(id));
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
        ImGui::SameLine();
        if (route.size() > 1 && ImGui::SmallButton("x")) remove = k;
        if (!reached) {
            ImGui::SameLine();
            ImGui::TextDisabled("not reached");
        }
        ImGui::PopID();
    }
    if (remove >= 0) route.erase(route.begin() + remove);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("   $FF  end: back to entry 1");
    const int used = workRoutes_.bytesUsed();
    ImGui::BeginDisabled(used >= kRoutePoolSize);
    if (ImGui::SmallButton("Add entry")) {
        RouteEntry e;
        e.dir = route.empty() ? 0 : (route.back().dir + 1) & 3;
        e.value = 64;
        route.push_back(e);
    }
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextDisabled("route data %d / %d bytes (all routes)", used, kRoutePoolSize);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("All 18 routes share %d bytes in bank 3. Entries marked \"not reached\" can be\n"
                          "removed to make room (in the climber's own room; check the other rooms using it).",
                          kRoutePoolSize);
}

}  // namespace sol
