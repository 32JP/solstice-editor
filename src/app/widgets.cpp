#include "app/widgets.hpp"

#include <algorithm>
#include <cstdarg>
#include <cstdio>

#include "emu/nes.hpp"

namespace sol::ui {

namespace {
void textWrappedV(const ImVec4& color, const char* fmt, va_list args) {
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::PushTextWrapPos(0);
    ImGui::TextV(fmt, args);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}
}  // namespace

void textWrappedColored(const ImVec4& color, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    textWrappedV(color, fmt, args);
    va_end(args);
}

void textWrappedDisabled(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    textWrappedV(ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled), fmt, args);
    va_end(args);
}

void firstUseWindow(ImVec2 pos, ImVec2 size) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float margin = 8;
    const ImVec2 lo(vp->WorkPos.x + margin, vp->WorkPos.y + margin);
    const ImVec2 hi(vp->WorkPos.x + vp->WorkSize.x - margin, vp->WorkPos.y + vp->WorkSize.y - margin);
    if (size.x > hi.x - lo.x) size.x = hi.x - lo.x;
    if (size.y > hi.y - lo.y) size.y = hi.y - lo.y;
    pos.x = std::max(lo.x, std::min(vp->WorkPos.x + pos.x, hi.x - size.x));
    pos.y = std::max(lo.y, std::min(vp->WorkPos.y + pos.y, hi.y - size.y));
    ImGui::SetNextWindowPos(pos, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(size, ImGuiCond_FirstUseEver);
}

ImVec4 nesColor(u8 c) {
    const std::uint32_t rgb = emu::Nes::colorRgba(c);
    return ImVec4(static_cast<float>((rgb >> 16) & 0xFF) / 255.f, static_cast<float>((rgb >> 8) & 0xFF) / 255.f,
                  static_cast<float>(rgb & 0xFF) / 255.f, 1.f);
}

bool nesColorPicker(const char* id, u8& color) {
    bool changed = false;
    ImGui::PushID(id);
    char tip[32];
    std::snprintf(tip, sizeof tip, "$%02X##swatch", color);
    if (ImGui::ColorButton(tip, nesColor(color), ImGuiColorEditFlags_NoAlpha, ImVec2(20, 20))) ImGui::OpenPopup("nespal");
    if (ImGui::BeginPopup("nespal")) {
        ImGui::TextDisabled("NES colour");
        for (int row = 0; row < 4; ++row)
            for (int col = 0; col < 16; ++col) {
                const u8 c = static_cast<u8>(row * 16 + col);
                if (col) ImGui::SameLine(0, 2);
                char cid[16];
                std::snprintf(cid, sizeof cid, "$%02X##c", c);
                const bool cur = c == color;
                if (ImGui::ColorButton(cid, nesColor(c), ImGuiColorEditFlags_NoAlpha | ImGuiColorEditFlags_NoBorder, ImVec2(20, 20))) {
                    color = c;
                    changed = true;
                    ImGui::CloseCurrentPopup();
                }
                if (cur) {
                    // White outline, with a black line inside so it also shows around the white colours.
                    ImDrawList* dl = ImGui::GetWindowDrawList();
                    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
                    dl->AddRect(ImVec2(a.x - 1, a.y - 1), ImVec2(b.x + 1, b.y + 1), IM_COL32(255, 255, 255, 255), 0, 0, 2.f);
                    dl->AddRect(ImVec2(a.x + 1, a.y + 1), ImVec2(b.x - 1, b.y - 1), IM_COL32(0, 0, 0, 255));
                }
            }
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return changed;
}

bool hexByte(const char* label, u8& v, float width) {
    ImGui::SetNextItemWidth(width);
    return ImGui::InputScalar(label, ImGuiDataType_U8, &v, nullptr, nullptr, "%02X", ImGuiInputTextFlags_CharsHexadecimal);
}

bool intField(const char* label, u8& v, int minValue, int maxValue, float width) {
    int x = v;
    ImGui::SetNextItemWidth(width);
    if (!ImGui::InputInt(label, &x, 1, 1)) return false;
    if (x < minValue) x = minValue;
    if (x > maxValue) x = maxValue;
    if (x == v) return false;
    v = static_cast<u8>(x);
    return true;
}

bool nibble(const char* label, u8& byte, bool high, int maxValue, float width) {
    u8 n = high ? static_cast<u8>(byte >> 4) : static_cast<u8>(byte & 0x0F);
    if (!intField(label, n, 0, maxValue, width)) return false;
    byte = high ? static_cast<u8>((byte & 0x0F) | (n << 4)) : static_cast<u8>((byte & 0xF0) | n);
    return true;
}

bool bitRow(const char* id, u8& bits, int count, u8 enabledMask) {
    // Click toggles a box; holding the button and moving over other boxes (also in other rows)
    // gives them the same value.
    static int paint = -1;  // value being painted, -1 = none
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) paint = -1;
    bool changed = false;
    ImGui::PushID(id);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2, 1));
    for (int i = 0; i < count; ++i) {
        if (i) ImGui::SameLine(0, 2);
        ImGui::PushID(i);
        const u8 bit = static_cast<u8>(0x80 >> i);
        const bool enabled = (enabledMask & bit) != 0;
        const bool on = enabled && (bits & bit) != 0;
        bool shown = on;
        ImGui::BeginDisabled(!enabled);
        const bool clicked = ImGui::Checkbox("##b", &shown);  // only used for the keyboard
        ImGui::EndDisabled();
        int want = -1;
        if (enabled && ImGui::IsItemActivated() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) want = paint = on ? 0 : 1;
        else if (enabled && paint >= 0 && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) want = paint;
        else if (clicked && !ImGui::IsMouseReleased(ImGuiMouseButton_Left)) want = shown ? 1 : 0;  // keyboard
        if (want >= 0 && (want == 1) != on) {
            bits = static_cast<u8>(want ? (bits | bit) : (bits & ~bit));
            changed = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("bit %d", 7 - i);
        ImGui::PopID();
    }
    ImGui::PopStyleVar();
    ImGui::PopID();
    return changed;
}

void objectPicture(ImDrawList* dl, const ObjectPicture& px, ImVec2 at, float scale, std::array<u8, 2> colours, float alpha,
                   std::initializer_list<int> exceptDy) {
    ImU32 col[4] = {};
    for (int k = 1; k < 4; ++k) {
        ImVec4 c = nesColor(k < 3 ? colours[static_cast<std::size_t>(k - 1)] : 0x0F);
        c.w = alpha;
        col[k] = ImGui::ColorConvertFloat4ToU32(c);
    }
    auto pixel = [&](int x, int y) {
        const u8 p = px[static_cast<std::size_t>(y * kObjectPicW + x)];
        for (int dy : exceptDy)
            if (y - dy >= 0 && y - dy < kObjectPicH && px[static_cast<std::size_t>((y - dy) * kObjectPicW + x)]) return u8{0};
        return p;
    };
    for (int y = 0; y < kObjectPicH; ++y)
        for (int x = 0; x < kObjectPicW;) {
            const u8 p = pixel(x, y);
            int run = 1;
            while (x + run < kObjectPicW && pixel(x + run, y) == p) ++run;
            if (p) dl->AddRectFilled(ImVec2(at.x + x * scale, at.y + y * scale), ImVec2(at.x + (x + run) * scale, at.y + (y + 1) * scale), col[p]);
            x += run;
        }
}

bool tileGrid(const char* id, BlockTiles& tiles) {
    bool changed = false;
    ImGui::PushID(id);
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 4; ++c) {
            if (c) ImGui::SameLine(0, 3);
            ImGui::PushID(r * 4 + c);
            changed |= hexByte("##t", tiles[static_cast<std::size_t>(r * 4 + c)], 28);
            ImGui::PopID();
        }
    ImGui::PopID();
    return changed;
}

}  // namespace sol::ui
