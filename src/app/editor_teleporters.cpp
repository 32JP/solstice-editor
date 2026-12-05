// Teleporter table window and limits (game behaviour: core/teleporters.hpp).
#include <algorithm>
#include <cstdio>

#include "app/editor_app.hpp"
#include "app/widgets.hpp"

namespace sol {

namespace {

const ImVec4 kWarnText(1, 0.8f, 0.3f, 1);

std::string hexId(int id) {
    char b[8];
    std::snprintf(b, sizeof b, "$%02X", id);
    return b;
}

}  // namespace

bool EditorApp::hasTeleporter() const { return teleporterCount(work_) > 0; }

bool EditorApp::canAddTeleporter(std::string* why) const {
    if (hasTeleporter()) {
        if (why) *why = "Only one teleporter is allowed per room: the game sends all teleporters of a room to the same place.";
        return false;
    }
    const std::vector<int> rooms = teleporterRooms(doc_.bank());
    int others = 0;
    for (int id : rooms) others += doc_.bank().idToRoom[static_cast<std::size_t>(id)] != doc_.bank().idToRoom[static_cast<std::size_t>(current_)];
    if (others < kMaxTeleporterRooms) return true;
    if (why) {
        *why = "There are already " + std::to_string(others) + " teleporters (3 pairs): rooms";
        for (int id : rooms) *why += " " + hexId(id);
        *why += ".";
    }
    return false;
}

void EditorApp::syncTeleportersWithBlocks() {
    const Room& stored = doc_.bank().room(current_);
    const int before = teleporterCount(stored);
    // Paste and the like: no more than one, and no seventh room.
    std::string why;
    auto& sp = work_.specials;
    if (int n = teleporterCount(work_); n > before) {
        int allowed = before;
        if (!before) {
            const Room kept = work_;
            sp.erase(std::remove_if(sp.begin(), sp.end(), isTeleporter), sp.end());
            allowed = canAddTeleporter(&why) ? 1 : 0;
            work_ = kept;
        }
        for (std::size_t i = sp.size(); i-- > 0 && n > allowed;)
            if (isTeleporter(sp[i])) {
                sp.erase(sp.begin() + static_cast<std::ptrdiff_t>(i));
                --n;
                selected_ = hovered_ = {};
                setStatus("Teleporter left out. " + (why.empty() ? std::string("Only one is allowed per room.") : why), true);
            }
    }
    if (!before || hasTeleporter() || !workTeleporters_.loaded || teleporterPairOf(doc_.bank(), workTeleporters_, current_) < 0) return;
    if (teleRemoval_.decided) {
        teleRemoval_.decided = false;
        return;
    }
    // The block is gone. Teleporters of other rooms can still lead here: ask.
    const auto usable = teleporterArrivals(doc_.bank(), workTeleporters_, current_);
    if (usable.empty()) {
        removeTeleporterPairsOf(doc_.bank(), workTeleporters_, current_);
        setStatus("The room's teleporter is gone: its pair was removed from the teleporter table.");
        return;
    }
    teleRemoval_.partner.clear();
    for (const auto& a : usable) teleRemoval_.partner += (teleRemoval_.partner.empty() ? "" : ", ") + hexId(a.from);
    teleRemoval_.asking = teleRemoval_.open = true;
    teleRemoval_.room = current_;
    teleRemoval_.version = doc_.version();
    teleRemoval_.work = work_;
    teleRemoval_.routes = workRoutes_;
    teleRemoval_.triggers = workTriggers_;
    teleRemoval_.teleporters = workTeleporters_;
    work_ = stored;
    workRoutes_ = doc_.bank().routes;
    workTriggers_ = doc_.bank().triggers;
    workTeleporters_ = doc_.bank().teleporters;
    setSelection({}, {});
    hovered_ = {};
    dragging_ = false;
}

void EditorApp::drawTeleporterRemovePopup() {
    auto& q = teleRemoval_;
    if (q.open) ImGui::OpenPopup("Remove teleporter");
    q.open = false;
    if (!ImGui::BeginPopupModal("Remove teleporter", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    if (!q.asking || q.room != current_ || q.version != doc_.version()) {  // e.g. undo or another room meanwhile
        q.asking = false;
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    ImGui::PushTextWrapPos(470);
    ImGui::Text("The teleporter block of room $%02X is removed. Keep it paired with room %s?", current_, q.partner.c_str());
    ImGui::Spacing();
    ImGui::TextDisabled("Keep: the teleporter there becomes one-way. Shadax still arrives in this room, where he can be moved "
                        "(Select objects) or deleted to remove the pair.");
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    auto apply = [&](bool keep) {
        work_ = q.work;
        workRoutes_ = q.routes;
        workTriggers_ = q.triggers;
        workTeleporters_ = q.teleporters;
        if (keep) {
            // Pairs nothing leads through any more go.
            for (int p = static_cast<int>(workTeleporters_.entries.size()) / 2; p-- > 0;) {
                const int other = [&] {
                    const auto i = static_cast<std::size_t>(p) * 2;
                    const auto& ids = currentRoomIds();
                    const bool a = std::find(ids.begin(), ids.end(), workTeleporters_.entries[i].room) != ids.end();
                    const bool b = std::find(ids.begin(), ids.end(), workTeleporters_.entries[i + 1].room) != ids.end();
                    return a && !b ? workTeleporters_.entries[i + 1].room : b && !a ? workTeleporters_.entries[i].room : a && b ? current_ : -1;
                }();
                if (other == current_ || (other >= 0 && other < RoomBankLayout::kRoomCount && !teleporterCount(doc_.bank().room(other))))
                    removeTeleporterPair(workTeleporters_, p);
            }
            setStatus("Teleporter block removed. The pair stays: the teleporter in room " + q.partner + " is one-way.");
        } else {
            removeTeleporterPairsOf(doc_.bank(), workTeleporters_, current_);
            setStatus("Teleporter block and its pair removed.");
        }
        q.asking = false;
        q.decided = keep;
        ImGui::CloseCurrentPopup();
    };
    if (ImGui::Button("Keep paired (one-way)")) apply(true);
    ImGui::SameLine();
    if (ImGui::Button("Remove the pair")) apply(false);
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        q.asking = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

// ---------------------------------------------------------------------------------------------
// Shadax where he arrives
// ---------------------------------------------------------------------------------------------

std::vector<TeleporterArrival> EditorApp::arrivals() const {
    auto out = teleporterArrivals(doc_.bank(), workTeleporters_, current_);
    for (auto& a : out) a.movable = !hasTeleporter();
    return out;
}

Vec2 EditorApp::arrivalBox(int entry) const {
    const TeleporterEntry& e = workTeleporters_.entries[static_cast<std::size_t>(entry)];
    return iso_.objectBoxOrigin(work_.size, (static_cast<float>(e.y) - 12.f) / 8.f, (static_cast<float>(e.x) - 12.f) / 8.f,
                                (static_cast<float>(e.z) - 8.f) / 8.f);
}

void EditorApp::makePlayerTexture() {
    // Played in an empty room: his sprite is what changes when he is hidden.
    if (playerTex_) SDL_DestroyTexture(playerTex_);
    playerTex_ = nullptr;
    RoomBank b = doc_.bank();
    b.clearAll();
    b.room(1) = blankRoom();
    b.room(1).size = 0;
    Rom rom = doc_.baseRom();
    std::string err;
    if (!encodeRoomBank(b, rom, &err)) return;
    const std::vector<u8> prg(rom.bytes().begin() + Rom::kHeaderSize, rom.bytes().end());
    const auto img = renderer_.playerImages(1, prg, 60, 60, 8);
    if (!img.ok) return;
    const Vec2 o = iso_.objectBoxOrigin(0, (static_cast<float>(img.at.y) - 12.f) / 8.f, (static_cast<float>(img.at.x) - 12.f) / 8.f,
                                        (static_cast<float>(img.at.z) - 8.f) / 8.f);
    std::vector<std::uint32_t> px(kPlayerTexW * kPlayerTexH, 0);
    for (int y = 0; y < kPlayerTexH; ++y)
        for (int x = 0; x < kPlayerTexW; ++x) {
            const int sx = static_cast<int>(o.x) - kPlayerTexX + x, sy = static_cast<int>(o.y) - kPlayerTexY + y;
            if (sx < 0 || sy < 0 || sx >= 256 || sy >= 240) continue;
            const auto i = static_cast<std::size_t>(sy * 256 + sx);
            if (img.with[i] != img.without[i]) px[static_cast<std::size_t>(y * kPlayerTexW + x)] = img.with[i] | 0xFF000000u;
        }
    // Black parts of the sprite on the black floor do not differ: fill what is enclosed in a row.
    for (int y = 0; y < kPlayerTexH; ++y) {
        std::uint32_t* row = &px[static_cast<std::size_t>(y * kPlayerTexW)];
        int a = 0, z = kPlayerTexW - 1;
        while (a < kPlayerTexW && !row[a]) ++a;
        while (z > a && !row[z]) --z;
        for (int x = a; x < z; ++x)
            if (!row[x]) row[x] = 0xFF000000u;
    }
    playerTex_ = SDL_CreateTexture(sdl_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, kPlayerTexW, kPlayerTexH);
    if (!playerTex_) return;
    SDL_SetTextureScaleMode(playerTex_, SDL_ScaleModeNearest);
    SDL_SetTextureBlendMode(playerTex_, SDL_BLENDMODE_BLEND);
    SDL_UpdateTexture(playerTex_, nullptr, px.data(), kPlayerTexW * 4);
}

void EditorApp::drawArrivals(ImDrawList* dl, Vec2 origin, float zoom) {
    if (!showSprites_) return;
    int n = 0;
    for (const auto& a : arrivals()) {
        const TeleporterEntry& e = workTeleporters_.entries[static_cast<std::size_t>(a.entry)];
        const Vec2 o = arrivalBox(a.entry);
        if (a.movable && showShadows_) {
            int lo, hi, z;
            pickPos({Kind::Arrival, a.entry}, lo, hi, z);
            Sprite s;
            s.xy = static_cast<u8>(hi << 4 | lo);
            s.dirZ = static_cast<u8>(std::min(z, 15));
            drawObjectShadow(dl, origin, zoom, s);
        }
        const ImVec2 at(origin.x + (o.x - kPlayerTexX) * zoom, origin.y + (o.y - kPlayerTexY) * zoom);
        if (playerTex_)
            dl->AddImage(static_cast<ImTextureID>(reinterpret_cast<intptr_t>(playerTex_)), at,
                         ImVec2(at.x + kPlayerTexW * zoom, at.y + kPlayerTexH * zoom));
        if (showIndicators_) {
            char text[32];
            std::snprintf(text, sizeof text, "from $%02X", a.from);
            const ImVec2 sz = ImGui::CalcTextSize(text);
            const ImVec2 c(origin.x + (o.x + 8) * zoom, origin.y + (o.y - 1) * zoom - static_cast<float>(n++) * (sz.y + 2));
            dl->AddRectFilled(ImVec2(c.x - sz.x / 2 - 3, c.y - sz.y - 2), ImVec2(c.x + sz.x / 2 + 3, c.y), IM_COL32(0, 0, 0, 170), 3.f);
            dl->AddText(ImVec2(c.x - sz.x / 2, c.y - sz.y - 1), IM_COL32(150, 200, 255, 255), text);
        }
        (void)e;
    }
}

void EditorApp::drawArrivalsSection() {
    const auto list = arrivals();
    if (list.empty()) return;
    ImGui::SeparatorText("Shadax arrives by teleporter");
    int remove = -1;
    for (const auto& a : list) {
        const Pick me{Kind::Arrival, a.entry};
        ImGui::PushID(1000 + a.entry);
        if (!a.movable) {
            ImGui::TextDisabled("From room $%02X, on this room's teleporter.", a.from);
        } else {
            char head[48];
            std::snprintf(head, sizeof head, "From room $%02X (one-way)", a.from);
            if (ImGui::Selectable(head, isSelected(me))) {
                setTool(Tool::SelectObjects);
                setSelection({me}, me);
            }
            if (ImGui::IsItemHovered()) hovered_ = me;
            ImGui::BeginDisabled(!workTeleporters_.loaded);
            int lo, hi, z;
            pickPos(me, lo, hi, z);
            const Bounds b = boundsFor(Kind::Arrival, work_.size);
            u8 x8 = static_cast<u8>(lo), y8 = static_cast<u8>(hi), z8 = static_cast<u8>(z);
            bool changed = ui::intField("X##x", x8, 0, allowOutOfBounds_ ? 15 : std::max(b.lo, lo), 64);
            ImGui::SameLine();
            changed |= ui::intField("Y##y", y8, 0, allowOutOfBounds_ ? 15 : std::max(b.hi, hi), 64);
            ImGui::SameLine();
            changed |= ui::intField("Z##z", z8, 0, zMax(Kind::Arrival, z), 64);
            if (changed && pickValid(me)) setPickPos(me, x8, y8, z8);
            ImGui::SameLine();
            if (ImGui::SmallButton("Remove pair")) remove = a.entry / 2;
            ImGui::EndDisabled();
        }
        ImGui::PopID();
    }
    if (remove >= 0) {
        removeTeleporterPair(workTeleporters_, remove);
        setSelection({}, {});
        hovered_ = {};
        setStatus("Shadax removed: so was his pair in the teleporter table.");
    }
}

bool EditorApp::editsHitShadax() {
    RoomBank& bank = doc_.bank();
    if (work_ == bank.room(current_) && workTeleporters_ == bank.teleporters) return false;
    RoomBank after = bank;
    after.room(current_) = work_;
    after.teleporters = workTeleporters_;
    syncTeleporterTable(after, after.teleporters);  // the arrival follows the room's teleporter
    std::string what;
    const int now = arrivalConflicts(doc_.baseRom(), after, current_, &what);
    if (now <= arrivalConflicts(doc_.baseRom(), bank, current_)) return false;
    work_ = bank.room(current_);
    workRoutes_ = bank.routes;
    workTriggers_ = bank.triggers;
    workTeleporters_ = bank.teleporters;
    validateSelection();
    if (!pickValid(hovered_)) hovered_ = {};
    setStatus("Not possible: " + what + " would be inside Shadax, who arrives here by teleporter (he needs 3 levels of height).", true);
    return true;
}

bool EditorApp::editsPutObjectsInBlocks() {
    const Room& stored = doc_.bank().room(current_);
    if (work_ == stored) return false;
    std::string what;
    // Only a new overlap is refused: rooms that already have some can still be edited.
    if (objectBlockOverlaps(doc_.baseRom(), work_, &what) <= objectBlockOverlaps(doc_.baseRom(), stored)) return false;
    work_ = stored;
    workRoutes_ = doc_.bank().routes;
    workTriggers_ = doc_.bank().triggers;
    workTeleporters_ = doc_.bank().teleporters;
    validateSelection();
    if (!pickValid(hovered_)) hovered_ = {};
    setStatus("Not possible: " + what + " would be inside each other.", true);
    return true;
}

void EditorApp::drawTeleporterWindow() {
    if (!showTeleporters_) return;
    Teleporters& t = workTeleporters_;
    ImGui::SetNextWindowSize(ImVec2(560, 400), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(340, 330), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Teleporter table", &showTeleporters_)) {
        ImGui::End();
        return;
    }
    const RoomBank& bank = doc_.bank();
    if (!t.loaded) ui::textWrappedColored(kWarnText, "This ROM's teleporter code or table is not the known one: it cannot be edited.");
    ImGui::BeginDisabled(!t.loaded);
    ui::textWrappedDisabled("Bank 0 tbl_9564_teleporter_pairs: %zu / %zu pairs. The rooms of a pair lead to each other.", t.entries.size() / 2, kMaxTeleporterEntries / 2);
    int remove = -1;
    if (ImGui::BeginTable("pairs", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("Pair");
        ImGui::TableSetupColumn("Room (arrive at X Y Z)");
        ImGui::TableSetupColumn("Room (arrive at X Y Z)");
        ImGui::TableSetupColumn("");
        ImGui::TableHeadersRow();
        for (std::size_t i = 0; i + 1 < t.entries.size(); i += 2) {
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::Text("%zu", i / 2 + 1);
            for (int k = 0; k < 2; ++k) {
                const TeleporterEntry& e = t.entries[i + static_cast<std::size_t>(k)];
                ImGui::TableNextColumn();
                ImGui::PushID(k);
                ImGui::AlignTextToFramePadding();
                ImGui::Text("$%02X", e.room);
                ImGui::SameLine();
                ImGui::BeginDisabled(e.room >= RoomBankLayout::kRoomCount || e.room == current_);
                if (ImGui::SmallButton("Go")) selectRoom(e.room);
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::TextDisabled("%d %d %d", e.x, e.y, e.z);
                const bool here = e.room < RoomBankLayout::kRoomCount && (e.room == current_ ? hasTeleporter() : teleporterCount(bank.room(e.room)) > 0);
                if (!here) {
                    ImGui::SameLine();
                    ImGui::TextColored(kWarnText, "(no teleporter)");
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Shadax can arrive here, but not go back.");
                }
                ImGui::PopID();
            }
            ImGui::TableNextColumn();
            if (ImGui::Button("Remove")) remove = static_cast<int>(i / 2);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (t.entries.empty()) ImGui::TextDisabled("No pairs.");
    if (remove >= 0) {
        removeTeleporterPair(t, remove);
        setStatus("Teleporter pair removed. The teleporter blocks stay in their rooms.");
    }

    ImGui::SeparatorText("Link this room's teleporter");
    const int pair = teleporterPairOf(bank, t, current_);
    const bool full = t.entries.size() + 2 > kMaxTeleporterEntries;
    const char* blocked = !hasTeleporter() ? "This room has no teleporter block." : pair >= 0 ? "This room's teleporter is already linked."
                        : full             ? "The table is full: remove a pair first." : nullptr;
    if (blocked) ui::textWrappedColored(kWarnText, "Room $%02X: %s", current_, blocked);
    else ImGui::Text("Room $%02X with:", current_);
    ImGui::BeginDisabled(blocked != nullptr);
    int others = 0;
    bool pickValid = false;
    if (ImGui::BeginListBox("##rooms", ImVec2(260, 130))) {
        for (int id : teleporterRooms(bank)) {
            if (bank.idToRoom[static_cast<std::size_t>(id)] == bank.idToRoom[static_cast<std::size_t>(current_)]) continue;
            ++others;
            const int p = teleporterPairOf(bank, t, id);
            char label[64];
            if (p >= 0) std::snprintf(label, sizeof label, "Room $%02X (linked, pair %d)", id, p + 1);
            else std::snprintf(label, sizeof label, "Room $%02X", id);
            if (ImGui::Selectable(label, teleporterPick_ == id, p >= 0 ? ImGuiSelectableFlags_Disabled : 0)) teleporterPick_ = id;
            pickValid |= teleporterPick_ == id && p < 0;
        }
        if (!others) ImGui::TextDisabled("No other room has a teleporter.");
        ImGui::EndListBox();
    }
    ImGui::BeginDisabled(!pickValid);
    if (ImGui::Button("Link")) {
        std::string why;
        Teleporters linked = t;
        if (linkTeleporters(bank, linked, current_, teleporterPick_, &why))
            for (const auto& e : {linked.entries[linked.entries.size() - 2], linked.entries.back()}) {
                std::string what;
                if (arrivalConflicts(doc_.baseRom(), bank.room(e.room), e, &what))
                    why = what + " is in the space Shadax needs above the teleporter in room " + hexId(e.room);
            }
        if (!why.empty()) setStatus("Not linked: " + why + ".", true);
        else if (linkTeleporters(bank, t, current_, teleporterPick_, &why)) setStatus("Rooms " + hexId(current_) + " and " + hexId(teleporterPick_) + " linked by teleporter.");
        else setStatus("Not linked: " + why + ".", true);
        teleporterPick_ = -1;
    }
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    ImGui::PushTextWrapPos(0);
    ui::textWrappedDisabled("The arrival points follow the teleporter blocks. Removing a room's teleporter block asks what to do with its pair.");
    ImGui::PopTextWrapPos();
    ImGui::End();
}

}  // namespace sol
