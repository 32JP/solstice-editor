#pragma once
// Small ImGui widgets for NES data. All return true when the value was changed.
#include <array>
#include <initializer_list>

#include "core/object_edits.hpp"
#include "core/room.hpp"
#include "imgui.h"

namespace sol::ui {

ImVec4 nesColor(u8 c);
// Text that wraps at the window edge (ImGui::TextColored / TextDisabled do not wrap). Use these for messages
// and sentences in resizable windows and panels; not inside auto-resizing windows or tooltips.
void textWrappedColored(const ImVec4& color, const char* fmt, ...) IM_FMTARGS(2);
void textWrappedDisabled(const char* fmt, ...) IM_FMTARGS(1);
// Call before Begin() of a tool window: its first position and size, made smaller and moved so the whole
// window is inside the app window (a small app window would otherwise cut it off).
void firstUseWindow(ImVec2 pos, ImVec2 size);
bool nesColorPicker(const char* id, u8& color);     // swatch; click opens a 64-colour grid
bool hexByte(const char* label, u8& v, float width = 34);
bool nibble(const char* label, u8& byte, bool high, int maxValue = 15, float width = 70);
bool intField(const char* label, u8& v, int minValue, int maxValue, float width = 70);
// Checkboxes for the first `count` bits (MSB first). Bits outside enabledMask are greyed out, shown
// unchecked, and keep their value.
bool bitRow(const char* id, u8& bits, int count = 8, u8 enabledMask = 0xFF);
bool tileGrid(const char* id, BlockTiles& tiles);   // 4x3 hex fields
// An object's picture (core/object_edits.hpp) in its two colours and black. Pixels of `except`, the same picture drawn
// `exceptDy` pixels lower, are left out.
void objectPicture(ImDrawList* dl, const ObjectPicture& px, ImVec2 at, float scale, std::array<u8, 2> colours, float alpha,
                   std::initializer_list<int> exceptDy = {});
template <typename F>
bool namedCombo(const char* label, u8& v, int count, F nameOf, float width = 220, int disabled = -1);  // `disabled`: this value is greyed out

}  // namespace sol::ui

#include "app/widgets_impl.hpp"
