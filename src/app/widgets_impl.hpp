#pragma once
#include <cstdio>
#include <string>

namespace sol::ui {

template <typename F>
bool namedCombo(const char* label, u8& v, int count, F nameOf, float width, int disabled) {
    char preview[96];
    std::snprintf(preview, sizeof preview, "$%02X %s", v, nameOf(v));
    bool changed = false;
    ImGui::SetNextItemWidth(width);
    if (ImGui::BeginCombo(label, preview, ImGuiComboFlags_HeightLarge)) {
        for (int i = 0; i < count; ++i) {
            char item[96];
            std::snprintf(item, sizeof item, "$%02X %s", i, nameOf(static_cast<u8>(i)));
            const bool sel = i == v;
            if (ImGui::Selectable(item, sel, i == disabled && !sel ? ImGuiSelectableFlags_Disabled : 0)) {
                v = static_cast<u8>(i);
                changed = true;
            }
            if (sel) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    return changed;
}

// Like namedCombo; `why(i)` returns why value i cannot be picked (empty = it can), shown when
// hovering the greyed-out entry.
template <class F, class W>
bool namedComboWhy(const char* label, u8& v, int count, F nameOf, float width, W why) {
    char preview[96];
    std::snprintf(preview, sizeof preview, "$%02X %s", v, nameOf(v));
    bool changed = false;
    ImGui::SetNextItemWidth(width);
    if (ImGui::BeginCombo(label, preview, ImGuiComboFlags_HeightLarge)) {
        for (int i = 0; i < count; ++i) {
            char item[96];
            std::snprintf(item, sizeof item, "$%02X %s", i, nameOf(static_cast<u8>(i)));
            const bool sel = i == v;
            const std::string reason = sel ? std::string() : std::string(why(i));
            if (ImGui::Selectable(item, sel, reason.empty() ? 0 : ImGuiSelectableFlags_Disabled)) {
                v = static_cast<u8>(i);
                changed = true;
            }
            if (!reason.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", reason.c_str());
            if (sel) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    return changed;
}

}  // namespace sol::ui
