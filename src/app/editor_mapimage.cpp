// File > Export rooms as an image: every room of the game, one picture per floor (and per tower or shaft), laid out
// the way the in-game map links them and pulled apart ("exploded view"), drawn with the View options the user picks.
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>

#include "app/editor_app.hpp"
#include "app/widgets.hpp"
#include "core/png.hpp"
#include "core/world_layout.hpp"
#include "core/worldmap_edit.hpp"

namespace sol {

namespace {

constexpr int kImgW = 256, kImgH = 240;
constexpr long long kMaxPixels = 400LL * 1000 * 1000;  // 1.6 GB of pixels: more than that is not worth trying

// Draws the triangles of an ImDrawList into an 0xAARRGGBB image (the same picture the GPU would draw:
// vertex colours times the texture, blended over what is there). The texture is the font atlas, or `picture`
// where the list draws that one.
struct Picture {
    ImTextureID id{};
    std::vector<unsigned char> rgba;
    int w = 0, h = 0;
};
void rasterize(const ImDrawList& dl, const Picture& picture, std::vector<std::uint32_t>& px, int w, int h) {
    unsigned char* atlas = nullptr;
    int atlasW = 0, atlasH = 0;
    ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&atlas, &atlasW, &atlasH);
    for (const ImDrawCmd& cmd : dl.CmdBuffer) {
        if (cmd.UserCallback) continue;
        const bool usesPicture = !picture.rgba.empty() && cmd.GetTexID() == picture.id;
        const unsigned char* tex = usesPicture ? picture.rgba.data() : atlas;
        const int tw = usesPicture ? picture.w : atlasW, th = usesPicture ? picture.h : atlasH;
        for (unsigned e = 0; e + 2 < cmd.ElemCount; e += 3) {
            const ImDrawVert* v[3];
            for (int k = 0; k < 3; ++k) v[k] = &dl.VtxBuffer[static_cast<int>(cmd.VtxOffset + dl.IdxBuffer[static_cast<int>(cmd.IdxOffset + e) + k])];
            auto edge = [](const ImDrawVert* a, const ImDrawVert* b, float x, float y) {
                return (b->pos.x - a->pos.x) * (y - a->pos.y) - (b->pos.y - a->pos.y) * (x - a->pos.x);
            };
            float area = edge(v[0], v[1], v[2]->pos.x, v[2]->pos.y);
            if (std::fabs(area) < 1e-6f) continue;
            if (area < 0) {
                std::swap(v[1], v[2]);
                area = -area;
            }
            const int x0 = std::max(0, static_cast<int>(std::floor(std::min({v[0]->pos.x, v[1]->pos.x, v[2]->pos.x}))));
            const int x1 = std::min(w - 1, static_cast<int>(std::ceil(std::max({v[0]->pos.x, v[1]->pos.x, v[2]->pos.x}))));
            const int y0 = std::max(0, static_cast<int>(std::floor(std::min({v[0]->pos.y, v[1]->pos.y, v[2]->pos.y}))));
            const int y1 = std::min(h - 1, static_cast<int>(std::ceil(std::max({v[0]->pos.y, v[1]->pos.y, v[2]->pos.y}))));
            // A pixel centre exactly on an edge shared by two triangles belongs to only one of them (they run
            // along it in opposite directions), so see-through shapes get no seams.
            auto owns = [](const ImDrawVert* a, const ImDrawVert* b) {
                const float dy = b->pos.y - a->pos.y;
                return dy > 0 || (dy == 0 && b->pos.x < a->pos.x);
            };
            const bool own0 = owns(v[1], v[2]), own1 = owns(v[2], v[0]), own2 = owns(v[0], v[1]);
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x) {
                    const float cx = static_cast<float>(x) + 0.5f, cy = static_cast<float>(y) + 0.5f;
                    const float w0 = edge(v[1], v[2], cx, cy), w1 = edge(v[2], v[0], cx, cy), w2 = edge(v[0], v[1], cx, cy);
                    if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                    if ((w0 == 0 && !own0) || (w1 == 0 && !own1) || (w2 == 0 && !own2)) continue;
                    const float b0 = w0 / area, b1 = w1 / area, b2 = w2 / area;
                    auto channel = [&](int shift) {
                        return b0 * static_cast<float>((v[0]->col >> shift) & 0xFF) + b1 * static_cast<float>((v[1]->col >> shift) & 0xFF) +
                               b2 * static_cast<float>((v[2]->col >> shift) & 0xFF);
                    };
                    const float u = b0 * v[0]->uv.x + b1 * v[1]->uv.x + b2 * v[2]->uv.x;
                    const float t = b0 * v[0]->uv.y + b1 * v[1]->uv.y + b2 * v[2]->uv.y;
                    const int tx = std::clamp(static_cast<int>(u * static_cast<float>(tw)), 0, tw - 1);
                    const int ty = std::clamp(static_cast<int>(t * static_cast<float>(th)), 0, th - 1);
                    const unsigned char* texel = tex + (static_cast<std::size_t>(ty) * static_cast<std::size_t>(tw) + static_cast<std::size_t>(tx)) * 4;
                    const float a = channel(IM_COL32_A_SHIFT) / 255.f * static_cast<float>(texel[3]) / 255.f;
                    if (a <= 0.f) continue;
                    std::uint32_t& d = px[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)];
                    auto mix = [&](float src, std::uint32_t dst) {
                        return static_cast<std::uint32_t>(std::clamp(src * a + static_cast<float>(dst) * (1.f - a) + 0.5f, 0.f, 255.f));
                    };
                    const std::uint32_t r = mix(channel(IM_COL32_R_SHIFT) * texel[0] / 255.f, (d >> 16) & 0xFF);
                    const std::uint32_t g = mix(channel(IM_COL32_G_SHIFT) * texel[1] / 255.f, (d >> 8) & 0xFF);
                    const std::uint32_t b = mix(channel(IM_COL32_B_SHIFT) * texel[2] / 255.f, d & 0xFF);
                    d = 0xFF000000u | r << 16 | g << 8 | b;
                }
        }
    }
}

// A draw list for drawing outside the window (into the exported image), with nothing clipped.
struct OffscreenList {
    ImDrawList dl{ImGui::GetDrawListSharedData()};
    Picture picture;  // the one texture besides the font that is drawn
    OffscreenList() { reset(); }
    void reset() {
        dl._ResetForNewFrame();
        dl.PushTextureID(ImGui::GetIO().Fonts->TexID);
        dl.PushClipRect(ImVec2(-1e7f, -1e7f), ImVec2(1e7f, 1e7f));
    }
    void drawInto(std::vector<std::uint32_t>& px, int w, int h) {
        rasterize(dl, picture, px, w, h);
        reset();
    }
};

// Text drawn into `dl` from vertex `first` on (labels: the glyphs with their background drawn just before them)
// that overlaps one of the `fixed` rectangles (x0, y0, x1, y1) moves sideways, as little as frees it from those
// and from the labels moved before it.
void moveLabelsAside(ImDrawList& dl, int first, const std::vector<ImVec4>& fixed, float zoom) {
    const ImVec2 white = ImGui::GetIO().Fonts->TexUvWhitePixel;
    auto glyph = [&](int v) {
        const ImVec2 uv = dl.VtxBuffer[v].uv;
        return uv.x != white.x || uv.y != white.y;
    };
    auto hits = [](const ImVec4& a, const ImVec4& b) { return a.x < b.z && b.x < a.z && a.y < b.w && b.y < a.w; };
    std::vector<ImVec4> placed;
    const int end = dl.VtxBuffer.Size;
    int groupStart = first;
    for (int v = first; v < end;) {
        if (!glyph(v)) {
            ++v;
            continue;
        }
        int t1 = v;
        ImVec4 box(1e9f, 1e9f, -1e9f, -1e9f);
        for (; t1 < end && glyph(t1); ++t1) {
            const ImVec2 p = dl.VtxBuffer[t1].pos;
            box = ImVec4(std::min(box.x, p.x), std::min(box.y, p.y), std::max(box.z, p.x), std::max(box.w, p.y));
        }
        // Its background: the vertices just before it that lie around it.
        const float m = 5.f * zoom;
        int g0 = v;
        while (g0 > groupStart) {
            const ImVec2 p = dl.VtxBuffer[g0 - 1].pos;
            if (p.x < box.x - m || p.x > box.z + m || p.y < box.y - m || p.y > box.w + m) break;
            --g0;
        }
        for (int k = g0; k < v; ++k) {
            const ImVec2 p = dl.VtxBuffer[k].pos;
            box = ImVec4(std::min(box.x, p.x), std::min(box.y, p.y), std::max(box.z, p.x), std::max(box.w, p.y));
        }
        auto blocked = [&](float dx) {
            const ImVec4 b(box.x + dx, box.y, box.z + dx, box.w);
            for (const ImVec4& f : fixed)
                if (hits(b, f)) return true;
            for (const ImVec4& f : placed)
                if (hits(b, f)) return true;
            return false;
        };
        if (std::any_of(fixed.begin(), fixed.end(), [&](const ImVec4& f) { return hits(box, f); })) {
            float dx = 0;
            for (float step = 2.f * zoom; step < 400.f * zoom; step += 2.f * zoom) {
                if (!blocked(-step)) {
                    dx = -step;
                    break;
                }
                if (!blocked(step)) {
                    dx = step;
                    break;
                }
            }
            for (int k = g0; k < t1; ++k) dl.VtxBuffer[k].pos.x += dx;
            box.x += dx;
            box.z += dx;
        }
        placed.push_back(box);
        groupStart = t1;
        v = t1;
    }
}

}  // namespace

void EditorApp::openMapImageWindow() {
    if (!showMapImage_) {
        // Start from what the room view shows.
        mapImg_.sprites = showSprites_;
        mapImg_.indicators = showIndicators_;
        mapImg_.which = indicators_;
        mapImg_.shadows = showShadows_;
        mapImg_.specialGhosts = showSpecialGhosts_;
        mapImg_.hiddenSeeThrough = showHiddenObjects_;
        mapImg_.lockedOpen = showLockedExitsOpen_;
    }
    if (!mapImgPath_[0] && loaded_) {
        const std::filesystem::path rom = std::filesystem::u8path(doc_.path());
        std::snprintf(mapImgPath_, sizeof mapImgPath_, "%s",
                      (std::filesystem::absolute(rom).parent_path() / (rom.stem().u8string() + "_map.png")).u8string().c_str());
    }
    showMapImage_ = true;
}

void EditorApp::startMapImage() {
    std::string err, notice;
    if (!doc_.rebuild(&err, &notice)) {
        mapImgResult_ = "The ROM cannot be built: " + err;
        mapImgError_ = true;
        return;
    }
    mapImgRooms_.assign(RoomBankLayout::kRoomCount, {});
    mapImgNext_ = 0;
    mapImgVersion_ = doc_.version();
    mapImgRunning_ = true;
    mapImgWriting_ = false;
    mapImgResult_.clear();
    mapImgError_ = false;
}

// Renders rooms for about `budgetMs`; true when all are done.
bool EditorApp::stepMapImage(double budgetMs) {
    const auto t0 = std::chrono::steady_clock::now();
    const RoomBank& bank = doc_.bank();
    while (mapImgNext_ < RoomBankLayout::kRoomCount) {
        const int id = mapImgNext_++;
        if (mapRoomId(bank, id) != id) continue;  // shares its data with a lower ID: drawn once
        if (isPlaceholderRoom(bank.room(id))) continue;  // empty 3x3 placeholder: not in the picture
        MapImageRoom& out = mapImgRooms_[static_cast<std::size_t>(id)];
        renderer_.setRevealHiddenExits(mapImg_.lockedOpen);
        renderer_.setShowHiddenObjects(mapImg_.hiddenSeeThrough);
        const RoomRender main = renderer_.render(id, doc_.builtPrg());
        renderer_.setShowHiddenObjects(false);
        if (main.ok) {
            RoomRender special, shown, hidden;
            if (mapImg_.specialGhosts) special = specialVariantOf(id);
            if (mapImg_.hiddenSeeThrough) exitVariantsOf(id, shown, hidden);
            std::vector<std::uint32_t> img, bg;
            composeRoomImage(bank.room(id), main, special, shown, hidden, mapImg_.specialGhosts, mapImg_.hiddenSeeThrough, img, bg);
            out.pixels = mapImg_.sprites ? std::move(img) : std::move(bg);
            out.backdrop = emu::Nes::colorRgba(main.ppu.palette[0]);
            // Only the backdrop around the room is left out: black inside it (dark floor tiles, openings) stays.
            // The floor (with its front edges) always stays, even where it has the backdrop colour (a black palette).
            out.inside.assign(static_cast<std::size_t>(kImgW * kImgH), 1);
            std::vector<std::uint8_t> floor(static_cast<std::size_t>(kImgW * kImgH), 0);
            {
                const u8 size = bank.room(id).size;
                const RoomDims d = iso_.dims(size);
                const float lo = static_cast<float>(d.y - 1), hi = static_cast<float>(d.x - 1);
                const auto back = iso_.cellDiamond(size, 0, 0, -1), front = iso_.cellDiamond(size, lo, hi, -1);
                const auto left = iso_.cellDiamond(size, 0, hi, -1), right = iso_.cellDiamond(size, lo, 0, -1);
                const Vec2 poly[6] = {back[0], right[1], {right[1].x, right[1].y + 8}, {front[2].x, front[2].y + 8},
                                      {left[3].x, left[3].y + 8}, left[3]};
                for (int y = 0; y < kImgH; ++y)
                    for (int x = 0; x < kImgW; ++x)
                        if (pointInPolygon(poly, 6, {static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f}))
                            floor[static_cast<std::size_t>(y * kImgW + x)] = 1;
            }
            std::vector<int> todo;
            auto visit = [&](int x, int y) {
                const std::size_t i = static_cast<std::size_t>(y * kImgW + x);
                if (!out.inside[i] || floor[i] || out.pixels[i] != out.backdrop) return;
                out.inside[i] = 0;
                todo.push_back(static_cast<int>(i));
            };
            for (int x = 0; x < kImgW; ++x) visit(x, 0), visit(x, kImgH - 1);
            for (int y = 0; y < kImgH; ++y) visit(0, y), visit(kImgW - 1, y);
            while (!todo.empty()) {
                const int i = todo.back();
                todo.pop_back();
                const int x = i % kImgW, y = i / kImgW;
                if (x > 0) visit(x - 1, y);
                if (x + 1 < kImgW) visit(x + 1, y);
                if (y > 0) visit(x, y - 1);
                if (y + 1 < kImgH) visit(x, y + 1);
            }
            out.x0 = kImgW, out.y0 = kImgH, out.x1 = -1, out.y1 = -1;
            for (int y = 0; y < kImgH; ++y)
                for (int x = 0; x < kImgW; ++x)
                    if (out.inside[static_cast<std::size_t>(y * kImgW + x)]) {
                        out.x0 = std::min(out.x0, x), out.y0 = std::min(out.y0, y);
                        out.x1 = std::max(out.x1, x), out.y1 = std::max(out.y1, y);
                    }
            if (out.x1 < 0) out.x0 = out.y0 = out.x1 = out.y1 = 0;
        }
        renderer_.setRevealHiddenExits(true);
        if (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() > budgetMs) break;
    }
    return mapImgNext_ >= RoomBankLayout::kRoomCount;
}

bool EditorApp::writeMapImage(std::string* message) {
    const RoomBank& bank = doc_.bank();
    const int z = mapImg_.zoom;
    const float zf = static_cast<float>(z);
    struct Rect {
        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;  // x1/y1 exclusive
        bool empty() const { return x1 <= x0 || y1 <= y0; }
        bool hits(const Rect& o, int margin) const {
            return x0 < o.x1 + margin && o.x0 < x1 + margin && y0 < o.y1 + margin && o.y0 < y1 + margin;
        }
        Rect moved(int dx, int dy) const { return {x0 + dx, y0 + dy, x1 + dx, y1 + dy}; }
        void grow(const Rect& o) {
            if (o.empty()) return;
            if (empty()) {
                *this = o;
                return;
            }
            x0 = std::min(x0, o.x0), y0 = std::min(y0, o.y0), x1 = std::max(x1, o.x1), y1 = std::max(y1, o.y1);
        }
    };
    struct Label {
        std::string text;
        Rect box;  // relative to the room's picture, 1x pixels
        ImU32 colour;
    };
    // Per room: its labels, everything it covers (picture content and labels) and its content widened by a
    // few pixels (rooms closer than that count as touching).
    constexpr int kKeepApart = 3;
    struct Shape {
        std::vector<Label> labels;
        Rect extent;
        std::vector<std::uint8_t> near;  // 256x240: within kKeepApart pixels of the content
    };
    std::vector<Shape> shapes(RoomBankLayout::kRoomCount);
    ImFont* font = ImGui::GetFont();
    const float fontSize = ImGui::GetFontSize();  // scaled with the picture by whole steps (sharp pixel font)
    auto ids = [&](const std::vector<int>& list) {
        std::string s;
        for (int a : list) {
            char b[8];
            std::snprintf(b, sizeof b, "%s#%02X", s.empty() ? "" : " / ", a);
            s += b;
        }
        return s;
    };
    for (int id = 0; id < RoomBankLayout::kRoomCount; ++id) {
        const MapImageRoom& r = mapImgRooms_[static_cast<std::size_t>(id)];
        if (r.pixels.empty()) continue;
        Shape& sh = shapes[static_cast<std::size_t>(id)];
        const Rect content{r.x0, r.y0, r.x1 + 1, r.y1 + 1};
        auto box = [&](const std::string& text, int cx, int top) {
            const ImVec2 sz = font->CalcTextSizeA(fontSize, FLT_MAX, 0.f, text.c_str());
            const int w = static_cast<int>(std::ceil(sz.x)) + 6, h = static_cast<int>(std::ceil(sz.y)) + 2;
            return Rect{cx - w / 2, top, cx - w / 2 + w, top + h};
        };
        const int cx = (content.x0 + content.x1) / 2;
        if (mapImg_.roomIds) {
            // Right of the room, level with the middle of its right-most column.
            int sum = 0, count = 0;
            for (int y = r.y0; y <= r.y1; ++y)
                if (r.inside[static_cast<std::size_t>(y * kImgW + r.x1)]) sum += y, ++count;
            Rect b = box(ids(bank.aliasesOf(id)), 0, 0);
            const int midY = count ? sum / count : (content.y0 + content.y1) / 2;
            b = b.moved(content.x1 + 4 - b.x0, midY - (b.y1 - b.y0) / 2 - b.y0);
            sh.labels.push_back({ids(bank.aliasesOf(id)), b, IM_COL32(255, 255, 255, 255)});
        }
        // Where the hole and the ceiling lead: under and over the room.
        const Room& room = bank.room(id);
        for (ExitSide s : {ExitSide::Ceiling, ExitSide::Hole}) {
            const Exit& e = room.exits[static_cast<std::size_t>(s)];
            if (!e.present) continue;
            const std::string text = "to " + ids({e.destination});
            Rect b = box(text, cx, 0);
            const int h = b.y1 - b.y0;
            b = b.moved(0, s == ExitSide::Hole ? content.y1 + 3 : content.y0 - 3 - h);
            sh.labels.push_back({text, b, IM_COL32(255, 215, 110, 255)});
        }
        sh.extent = content;
        for (const Label& l : sh.labels) sh.extent.grow(l.box);
        sh.near.assign(static_cast<std::size_t>(kImgW * kImgH), 0);
        for (int y = r.y0; y <= r.y1; ++y)
            for (int x = r.x0; x <= r.x1; ++x) {
                if (!r.inside[static_cast<std::size_t>(y * kImgW + x)]) continue;
                for (int dy = -kKeepApart; dy <= kKeepApart; ++dy)
                    for (int dx = -kKeepApart; dx <= kKeepApart; ++dx) {
                        const int yy = y + dy, xx = x + dx;
                        if (yy >= 0 && yy < kImgH && xx >= 0 && xx < kImgW) sh.near[static_cast<std::size_t>(yy * kImgW + xx)] = 1;
                    }
            }
    }

    // Floor positions are in half blocks; on screen half a block is 8 px across and 4 px down.
    auto proj = [](int lo, int hi) { return std::array<int, 2>{8 * (lo - hi), 4 * (lo + hi)}; };
    // Top-left of a room's 256x240 picture relative to its floor's offset.
    auto picture = [&](const WorldMapRoom& m) {
        const auto p = proj(m.lo, m.hi);
        const Vec2 b = iso_.blockOrigin(bank.room(m.id).size, 0, 0, 0);
        return std::array<int, 2>{p[0] - static_cast<int>(b.x), p[1] - static_cast<int>(b.y)};
    };
    // Two rooms touch when their pictures (or labels) come within kKeepApart pixels.
    auto touch = [&](const WorldMapRoom& a, std::array<int, 2> oa, const WorldMapRoom& b, std::array<int, 2> ob) {
        const Shape &sa = shapes[static_cast<std::size_t>(a.id)], &sb = shapes[static_cast<std::size_t>(b.id)];
        const MapImageRoom &ra = mapImgRooms_[static_cast<std::size_t>(a.id)], &rb = mapImgRooms_[static_cast<std::size_t>(b.id)];
        if (ra.pixels.empty() || rb.pixels.empty()) return false;
        const auto pa = picture(a), pb = picture(b);
        const int dx = pb[0] + ob[0] - pa[0] - oa[0], dy = pb[1] + ob[1] - pa[1] - oa[1];  // b's picture in a's picture coordinates
        if (!sa.extent.hits(sb.extent.moved(dx, dy), kKeepApart)) return false;
        for (const Label& la : sa.labels)
            for (const Label& lb : sb.labels)
                if (la.box.hits(lb.box.moved(dx, dy), kKeepApart)) return true;
        // A label against the other room's picture, and the pictures against each other.
        auto labelOnRoom = [&](const Label& l, const Shape& other, int ox, int oy) {  // other's picture at ox, oy
            for (int y = std::max(l.box.y0 - oy, 0); y < std::min(l.box.y1 - oy, kImgH); ++y)
                for (int x = std::max(l.box.x0 - ox, 0); x < std::min(l.box.x1 - ox, kImgW); ++x)
                    if (other.near[static_cast<std::size_t>(y * kImgW + x)]) return true;
            return false;
        };
        for (const Label& l : sa.labels)
            if (labelOnRoom(l, sb, dx, dy)) return true;
        for (const Label& l : sb.labels)
            if (labelOnRoom(l, sa, -dx, -dy)) return true;
        for (int y = std::max(ra.y0, rb.y0 + dy); y <= std::min(ra.y1, rb.y1 + dy); ++y)
            for (int x = std::max(ra.x0, rb.x0 + dx); x <= std::min(ra.x1, rb.x1 + dx); ++x)
                if (ra.inside[static_cast<std::size_t>(y * kImgW + x)] && sb.near[static_cast<std::size_t>((y - dy) * kImgW + (x - dx))])
                    return true;
        return false;
    };
    const WorldLayout layout = buildWorldLayout(bank, mapImg_.spacing * 2, touch);
    const std::vector<WorldStack> stacks = buildWorldStacks(bank, layout, mapImg_.spacing * 2, touch);
    auto extent = [&](const WorldMapRoom& m, std::array<int, 2> off) {
        const auto t = picture(m);
        return shapes[static_cast<std::size_t>(m.id)].extent.moved(off[0] + t[0], off[1] + t[1]);
    };
    // A room in an image: where its floor (or part of a tower) is drawn; links are drawn within one part.
    struct Placed {
        const WorldMapRoom* m;
        std::array<int, 2> off;
        int part;
    };

    int written = 0;
    auto draw = [&](const std::vector<Placed>& placed, const std::string& path) -> bool {
        std::vector<const WorldMapRoom*> rooms;
        std::vector<std::array<int, 2>> roomOff;
        std::vector<int> roomPart;
        for (const Placed& p : placed) {
            if (mapImgRooms_[static_cast<std::size_t>(p.m->id)].pixels.empty()) continue;
            rooms.push_back(p.m);
            roomOff.push_back(p.off);
            roomPart.push_back(p.part);
        }
        if (rooms.empty()) return true;
        // Back to front: by how far down the screen the middle of the floor is.
        std::vector<std::size_t> order(rooms.size());
        for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
        auto depth = [&](std::size_t i) {
            const WorldMapRoom& m = *rooms[i];
            return 2 * roomOff[i][1] + 4 * (2 * (m.lo + m.hi) + m.lenLo + m.lenHi);
        };
        std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return depth(a) < depth(b); });
        Rect all;
        for (std::size_t i = 0; i < rooms.size(); ++i) all.grow(extent(*rooms[i], roomOff[i]));
        constexpr int kPad = 16;
        const int ox = all.x0 - kPad, oy = all.y0 - kPad;
        const long long wl = static_cast<long long>(all.x1 - ox + kPad) * z, hl = static_cast<long long>(all.y1 - oy + kPad) * z;
        if (wl * hl > kMaxPixels) {
            char b[200];
            std::snprintf(b, sizeof b, "The picture would be %lld x %lld pixels, too large. Choose zoom 1x.", wl, hl);
            *message = b;
            return false;
        }
        const int w = static_cast<int>(wl), h = static_cast<int>(hl);
        std::vector<std::uint32_t> px(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0xFF000000u);
        auto S = [&](float x, float y) { return ImVec2((x - static_cast<float>(ox)) * zf, (y - static_cast<float>(oy)) * zf); };
        OffscreenList list;
        if (playerTex_ && !playerPx_.empty()) {
            list.picture.id = static_cast<ImTextureID>(reinterpret_cast<intptr_t>(playerTex_));
            list.picture.w = kPlayerTexW;
            list.picture.h = kPlayerTexH;
            for (const std::uint32_t c : playerPx_)
                for (int shift : {16, 8, 0, 24}) list.picture.rgba.push_back(static_cast<unsigned char>(c >> shift));
        }

        // 1. Lines between linked exits, behind the rooms.
        if (mapImg_.links) {
            for (std::size_t i = 0; i < rooms.size(); ++i) {
                const WorldMapRoom& a = *rooms[i];
                const Room& ra = bank.room(a.id);
                for (ExitSide s : {ExitSide::NW, ExitSide::NE, ExitSide::SE, ExitSide::SW}) {
                    const Exit& e = ra.exits[static_cast<std::size_t>(s)];
                    if (!e.present || e.destination >= RoomBankLayout::kRoomCount) continue;
                    const int to = mapRoomId(bank, e.destination);
                    if (to == a.id) continue;
                    const WorldMapRoom* b = nullptr;
                    for (std::size_t k = 0; k < rooms.size() && !b; ++k)
                        if (rooms[k]->id == to && roomPart[k] == roomPart[i]) b = rooms[k];
                    if (!b) continue;
                    const Room& rb = bank.room(to);
                    const ExitSide back = oppositeSide(s);
                    const Exit& eb = rb.exits[static_cast<std::size_t>(back)];
                    const bool mutual = eb.present && eb.destination < RoomBankLayout::kRoomCount && mapRoomId(bank, eb.destination) == a.id;
                    if (mutual && (s == ExitSide::SE || s == ExitSide::SW)) continue;  // drawn from the other room
                    const MapRect xa = mapExitRect(ra, s), xb = mapExitRect(rb, back);
                    const float la = static_cast<float>(a.lo) + static_cast<float>(xa.lo) + static_cast<float>(xa.lenLo) / 2.f;
                    const float ha = static_cast<float>(a.hi) + static_cast<float>(xa.hi) + static_cast<float>(xa.lenHi) / 2.f;
                    const float lb = static_cast<float>(b->lo) + static_cast<float>(xb.lo) + static_cast<float>(xb.lenLo) / 2.f;
                    const float hb = static_cast<float>(b->hi) + static_cast<float>(xb.hi) + static_cast<float>(xb.lenHi) / 2.f;
                    // Exits higher than Shadax can reach are not in the picture: drawn at the highest he can.
                    const int zia = std::min(e.position >> 3, kMaxExitZ), zib = std::min((mutual ? eb.position : e.position) >> 3, kMaxExitZ);
                    const float za = static_cast<float>(zia), zb = static_cast<float>(zib);
                    // Rooms right next to each other with the exits at different heights: no line (it would be a
                    // short slope between the two walls that points at neither).
                    if (zia != zib) {
                        int wall = 0;  // half blocks between the two rooms' walls
                        if (s == ExitSide::NE) wall = a.hi - (b->hi + b->lenHi);
                        else if (s == ExitSide::SW) wall = b->hi - (a.hi + a.lenHi);
                        else if (s == ExitSide::NW) wall = a.lo - (b->lo + b->lenLo);
                        else wall = b->lo - (a.lo + a.lenLo);
                        if (mapImg_.hideShortSteps && wall >= 0 && wall <= 2 + mapImg_.spacing * 2 + 4) continue;
                    }
                    // A point on the floor (half blocks, `level` block levels up).
                    std::vector<ImVec2> pts;
                    auto add = [&](float lo, float hi, float level) {
                        pts.push_back(S(static_cast<float>(roomOff[i][0]) + 8.f * (lo - hi) + 16.f,
                                        static_cast<float>(roomOff[i][1]) + 4.f * (lo + hi) + 8.f - 8.f * level));
                    };
                    // Exits that do not face each other: out of the wall, along the gap, into the other wall.
                    // Exits that face each other (at any height): one straight line.
                    add(la, ha, za);
                    const bool facing = (s == ExitSide::NE || s == ExitSide::SW) ? std::fabs(la - lb) < 0.01f : std::fabs(ha - hb) < 0.01f;
                    if (facing) {
                    } else if (s == ExitSide::NE || s == ExitSide::SW) {
                        add(la, (ha + hb) / 2.f, za);
                        add(lb, (ha + hb) / 2.f, zb);
                    } else {
                        add((la + lb) / 2.f, ha, za);
                        add((la + lb) / 2.f, hb, zb);
                    }
                    add(lb, hb, zb);
                    list.dl.AddPolyline(pts.data(), static_cast<int>(pts.size()), IM_COL32(150, 150, 150, 255), 0, 4.f * zf);
                }
            }
            list.drawInto(px, w, h);
        }

        // 2. The rooms, without the backdrop around them.
        for (std::size_t i : order) {
            const MapImageRoom& r = mapImgRooms_[static_cast<std::size_t>(rooms[i]->id)];
            const auto t = picture(*rooms[i]);
            const int tx = (roomOff[i][0] + t[0] - ox) * z, ty = (roomOff[i][1] + t[1] - oy) * z;
            for (int y = r.y0; y <= r.y1; ++y)
                for (int x = r.x0; x <= r.x1; ++x) {
                    if (!r.inside[static_cast<std::size_t>(y * kImgW + x)]) continue;
                    const std::uint32_t c = r.pixels[static_cast<std::size_t>(y * kImgW + x)];
                    for (int dy = 0; dy < z; ++dy) {
                        const int yy = ty + y * z + dy;
                        if (yy < 0 || yy >= h) continue;
                        for (int dx = 0; dx < z; ++dx) {
                            const int xx = tx + x * z + dx;
                            if (xx >= 0 && xx < w) px[static_cast<std::size_t>(yy) * static_cast<std::size_t>(w) + static_cast<std::size_t>(xx)] = c;
                        }
                    }
                }
        }

        // 3. Object shadows and indicators (the room view's own drawing, one room at a time), then the labels.
        if (mapImg_.indicators || mapImg_.shadows) {
            const Room savedWork = work_;
            const int savedCurrent = current_;
            const Tool savedTool = tool_;
            const IndicatorOptions savedDrawing = drawing_;
            tool_ = Tool::SelectBlocks;  // no route being edited
            drawing_ = mapImg_.which;
            const bool shadax = mapImg_.indicators && mapImg_.sprites && drawing_.arrivals;
            // The room IDs and "to #xx" labels (drawn last) stay where they are; object labels that would be under
            // one move aside.
            std::vector<ImVec4> fixed;
            for (std::size_t i = 0; i < rooms.size(); ++i) {
                const auto t = picture(*rooms[i]);
                for (const Label& l : shapes[static_cast<std::size_t>(rooms[i]->id)].labels) {
                    const Rect b = l.box.moved(roomOff[i][0] + t[0], roomOff[i][1] + t[1]);
                    const ImVec2 a = S(static_cast<float>(b.x0), static_cast<float>(b.y0)), c = S(static_cast<float>(b.x1), static_cast<float>(b.y1));
                    fixed.push_back(ImVec4(a.x, a.y, c.x, c.y));
                }
            }
            for (std::size_t i : order) {
                const WorldMapRoom& m = *rooms[i];
                current_ = m.id;
                work_ = bank.room(m.id);
                const auto t = picture(m);
                const ImVec2 o = S(static_cast<float>(roomOff[i][0] + t[0]), static_cast<float>(roomOff[i][1] + t[1]));
                const Vec2 org{o.x, o.y};
                if (mapImg_.shadows)
                    for (const auto& sp : work_.sprites)
                        if (!isTriggeredDetonator(sp.id)) drawObjectShadow(&list.dl, org, zf, sp);
                if (shadax) drawArrivals(&list.dl, org, zf, mapImg_.shadows);
                if (mapImg_.indicators) {
                    const int firstVertex = list.dl.VtxBuffer.Size;  // after the pictures: only labels move aside
                    if (drawing_.specials) drawSpecialIndicators(&list.dl, org, zf);
                    if (shadax) drawArrivalLabels(&list.dl, org, zf);
                    for (int k = 0; k < static_cast<int>(work_.sprites.size()); ++k) {
                        if (objectHiddenInEditor(k)) continue;
                        int lift = 0;  // objects at the same spot stack their labels
                        for (int j = 0; j < k; ++j) {
                            if (objectHiddenInEditor(j)) continue;
                            const Vec2 a = objectBox(j), b = objectBox(k);
                            if (std::fabs(a.x - b.x) < 6 && std::fabs(a.y - b.y) < 12) ++lift;
                        }
                        drawObjectIndicator(&list.dl, org, zf, work_.sprites[static_cast<std::size_t>(k)], false, static_cast<float>(lift) * 6.0f);
                    }
                    moveLabelsAside(list.dl, firstVertex, fixed, zf);
                }
                list.drawInto(px, w, h);  // one room at a time keeps the list small
            }
            work_ = savedWork;
            drawing_ = savedDrawing;
            current_ = savedCurrent;
            tool_ = savedTool;
        }
        for (std::size_t i : order) {
            const auto t = picture(*rooms[i]);
            for (const Label& l : shapes[static_cast<std::size_t>(rooms[i]->id)].labels) {
                const Rect b = l.box.moved(roomOff[i][0] + t[0], roomOff[i][1] + t[1]);
                const ImVec2 a = S(static_cast<float>(b.x0), static_cast<float>(b.y0)), c = S(static_cast<float>(b.x1), static_cast<float>(b.y1));
                list.dl.AddRectFilled(a, c, IM_COL32(0, 0, 0, 255));
                list.dl.AddRect(a, c, IM_COL32(150, 150, 150, 255), 0, 0, zf);
                list.dl.AddText(font, fontSize * zf, ImVec2(a.x + 3.f * zf, a.y + 1.f * zf), l.colour, l.text.c_str());
            }
            if (list.dl.VtxBuffer.Size > 30000) list.drawInto(px, w, h);
        }
        list.drawInto(px, w, h);
        if (!writePng(path, w, h, px)) {
            *message = "Could not write " + path;
            return false;
        }
        ++written;
        return true;
    };

    // One image per floor, but floors whose rooms are all in towers or shafts only in those; then the towers and
    // shafts (their rooms also on their floors).
    const std::filesystem::path base = std::filesystem::u8path(mapImgPath_);
    auto file = [&](const char* suffix) {
        return (base.parent_path() / (base.stem().u8string() + suffix + base.extension().u8string())).u8string();
    };
    std::vector<bool> inStack(RoomBankLayout::kRoomCount, false);
    for (const auto& st : stacks)
        for (int id : st.rooms()) inStack[static_cast<std::size_t>(id)] = true;
    int floorsWritten = 0;
    for (const auto& fl : layout.floors) {
        if (std::all_of(fl.rooms.begin(), fl.rooms.end(), [&](const WorldMapRoom& m) { return inStack[static_cast<std::size_t>(m.id)]; }))
            continue;
        std::vector<Placed> placed;
        for (const auto& m : fl.rooms) placed.push_back({&m, {0, 0}, 0});
        char suffix[40];
        std::snprintf(suffix, sizeof suffix, "_floor%02d_room%02X", floorsWritten + 1, fl.root);
        const int before = written;
        if (!draw(placed, file(suffix))) return false;
        floorsWritten += written > before;
    }
    int stacksWritten = 0;
    for (const auto& st : stacks) {
        std::vector<Placed> placed;
        for (std::size_t k = 0; k < st.parts.size(); ++k)
            for (const auto& m : st.parts[k].rooms) placed.push_back({&m, st.offset[k], static_cast<int>(k)});
        char suffix[40];
        std::snprintf(suffix, sizeof suffix, st.shaft ? "_shaft_room%02X" : "_tower_room%02X", st.owner);
        const int before = written;
        if (!draw(placed, file(suffix))) return false;
        stacksWritten += written > before;
    }
    if (!written) {
        *message = "No rooms to draw (all are placeholders).";
        return true;
    }
    char b[120];
    std::snprintf(b, sizeof b, "Wrote %d floor images and %d of towers and shafts into ", floorsWritten, stacksWritten);
    *message = b + base.parent_path().u8string() + " (" + base.stem().u8string() + "_floor01_room00" + base.extension().u8string() + ", ...)";
    return true;
}

void EditorApp::drawMapImageWindow() {
    // Rooms are rendered a few at a time so the window stays responsive; writing happens one frame after
    // "Writing..." is shown.
    if (mapImgRunning_) {
        if (doc_.version() != mapImgVersion_) {
            startMapImage();  // the ROM changed: start again
        } else if (mapImgWriting_) {
            std::string msg;
            mapImgError_ = !writeMapImage(&msg);
            mapImgResult_ = msg;
            mapImgRunning_ = mapImgWriting_ = false;
            mapImgRooms_.clear();
            mapImgRooms_.shrink_to_fit();
            if (!mapImgError_) setStatus(msg);
        } else if (stepMapImage(30.0)) {
            mapImgWriting_ = true;
        }
    }
    if (!showMapImage_) return;
    ui::firstUseWindow(ImVec2(420, 120), ImVec2(560, 0));
    if (!ImGui::Begin("Export rooms as an image", &showMapImage_, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::End();
        return;
    }
    const float width = 540.f;
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
    ImGui::TextUnformatted("One picture per floor (rooms linked by side exits), laid out the way the in-game map links "
                           "its rooms, pulled apart so that no rooms or labels touch, with linked rooms kept next to each "
                           "other. Towers and shafts (three or more rooms linked by holes and "
                           "ceilings) get a picture of their own. Placeholder rooms are left out.");
    ImGui::PopTextWrapPos();
    ImGui::BeginDisabled(mapImgRunning_);
    ImGui::SeparatorText("Show");
    ImGui::Checkbox("Show sprites", &mapImg_.sprites);
    ImGui::Checkbox("Object indicators", &mapImg_.indicators);
    ImGui::Indent();
    ImGui::BeginDisabled(!mapImg_.indicators);
    indicatorMenuItems(mapImg_.which, false);
    ImGui::EndDisabled();
    ImGui::Unindent();
    ImGui::Checkbox("Object shadows", &mapImg_.shadows);
    ImGui::Checkbox("Disappearing/appearing blocks (see-through)", &mapImg_.specialGhosts);
    ImGui::Checkbox("Hidden objects and exits (see-through)", &mapImg_.hiddenSeeThrough);
    ImGui::Checkbox("Key-locked exits open", &mapImg_.lockedOpen);
    ImGui::Checkbox("Room IDs", &mapImg_.roomIds);
    ImGui::Checkbox("Lines between linked exits", &mapImg_.links);
    ImGui::Indent();
    ImGui::BeginDisabled(!mapImg_.links);
    ImGui::Checkbox("None between rooms next to each other with exits at different heights", &mapImg_.hideShortSteps);
    ImGui::EndDisabled();
    ImGui::Unindent();
    ImGui::SeparatorText("Layout");
    ImGui::RadioButton("Zoom 1x", &mapImg_.zoom, 1);
    ImGui::SameLine();
    ImGui::RadioButton("Zoom 2x", &mapImg_.zoom, 2);
    ImGui::SetNextItemWidth(200);
    ImGui::SliderInt("Space between rooms (at least)", &mapImg_.spacing, 0, 12, mapImg_.spacing == 1 ? "%d block" : "%d blocks");
    ImGui::SeparatorText("File");
    ImGui::SetNextItemWidth(width);
    ImGui::InputText("##mapimgpath", mapImgPath_, sizeof mapImgPath_);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
    ImGui::TextDisabled("The images are written next to this name, named after the floor's first room or the tower's "
                        "room on the biggest floor (e.g. ..._floor01_room00.png, ..._tower_roomF3.png).");
    ImGui::PopTextWrapPos();
    ImGui::EndDisabled();
    ImGui::Spacing();
    if (!mapImgRunning_) {
        if (ImGui::Button("Export", ImVec2(120, 0)) && mapImgPath_[0]) startMapImage();
    } else {
        if (ImGui::Button("Cancel", ImVec2(120, 0))) {
            mapImgRunning_ = mapImgWriting_ = false;
            mapImgRooms_.clear();
            mapImgResult_ = "Cancelled.";
            mapImgError_ = false;
        }
        ImGui::SameLine();
        char text[64];
        if (mapImgWriting_) std::snprintf(text, sizeof text, "Writing...");
        else std::snprintf(text, sizeof text, "Rendering rooms %d / %d", mapImgNext_, RoomBankLayout::kRoomCount);
        ImGui::ProgressBar(mapImgWriting_ ? 1.f : static_cast<float>(mapImgNext_) / RoomBankLayout::kRoomCount,
                           ImVec2(width - 120 - ImGui::GetStyle().ItemSpacing.x, 0), text);
    }
    if (!mapImgResult_.empty()) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
        if (mapImgError_) ImGui::TextColored(ImVec4(1, 0.4f, 0.35f, 1), "%s", mapImgResult_.c_str());
        else ImGui::TextUnformatted(mapImgResult_.c_str());
        ImGui::PopTextWrapPos();
    }
    ImGui::End();
}

void EditorApp::exportMapImageNow(const std::string& path, int zoom) {
    openMapImageWindow();
    std::snprintf(mapImgPath_, sizeof mapImgPath_, "%s", path.c_str());
    mapImg_.zoom = zoom == 2 ? 2 : 1;
    startMapImage();
    while (mapImgRunning_ && !stepMapImage(1e9)) {
    }
    if (!mapImgRunning_) return;
    std::string msg;
    mapImgError_ = !writeMapImage(&msg);
    mapImgResult_ = msg;
    mapImgRunning_ = mapImgWriting_ = false;
    mapImgRooms_.clear();
    std::printf("%s\n", msg.c_str());
}

}  // namespace sol
