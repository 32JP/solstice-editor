#include "core/patches.hpp"

#include <algorithm>
#include <cstdio>

#include "core/layout.hpp"

namespace sol {

PatchEdit relocatedEdit(const PatchEdit& e) {
    PatchEdit r = e;
    r.addr = addrOfVerified(e.bank, e.addr);
    auto move = [&](std::vector<u8>& bytes, const std::vector<std::size_t>& at) {
        for (std::size_t i : at) {
            if (i + 1 >= bytes.size()) continue;
            const u16 a = static_cast<u16>(bytes[i] | bytes[i + 1] << 8);
            const u16 now = addrOfVerified(e.bank, a);
            bytes[i] = lo(now);
            bytes[i + 1] = hi(now);
        }
    };
    move(r.original, e.originalAbs);
    move(r.patched, e.patchedAbs);
    r.originalAbs.clear();
    r.patchedAbs.clear();
    return r;
}

namespace {
bool hasItsBanks(const Rom& rom, const CodePatch& patch) {
    return rom.expanded() || std::all_of(patch.edits.begin(), patch.edits.end(), [](const PatchEdit& e) { return e.bank < Rom::kBankCount; });
}
}  // namespace

PatchState patchState(const Rom& rom, const CodePatch& patch) {
    bool allOriginal = true, allPatched = true;
    if (!hasItsBanks(rom, patch)) return PatchState::NotApplied;
    for (const auto& orig : patch.edits) {
        const PatchEdit e = relocatedEdit(orig);
        for (std::size_t i = 0; i < e.patched.size(); ++i) {
            const u8 b = rom.read(e.bank, static_cast<u16>(e.addr + i));
            if (b != e.original[i] && !e.spare) allOriginal = false;
            if (b != e.patched[i]) allPatched = false;
        }
    }
    if (allPatched) return PatchState::Applied;
    if (allOriginal) return PatchState::NotApplied;
    return PatchState::Conflict;
}

bool applyPatch(Rom& rom, const CodePatch& patch, std::string* error) {
    const PatchState s = patchState(rom, patch);
    if (s == PatchState::Applied) return true;
    if (!hasItsBanks(rom, patch)) {
        if (error) *error = std::string("cannot apply \"") + patch.title + "\": it needs the expanded 256 KB ROM";
        return false;
    }
    if (s == PatchState::Conflict) {
        if (error)
            *error = std::string("cannot apply \"") + patch.title +
                     "\": the code it changes differs from the original game (modified disassembly?)";
        return false;
    }
    for (const auto& orig : patch.edits) {
        const PatchEdit e = relocatedEdit(orig);
        for (std::size_t i = 0; i < e.patched.size(); ++i) rom.write(e.bank, static_cast<u16>(e.addr + i), e.patched[i]);
    }
    return true;
}

bool revertPatch(Rom& rom, const CodePatch& patch) {
    if (patchState(rom, patch) != PatchState::Applied) return false;
    for (const auto& orig : patch.edits) {
        const PatchEdit e = relocatedEdit(orig);
        for (std::size_t i = 0; i < e.original.size(); ++i) rom.write(e.bank, static_cast<u16>(e.addr + i), e.original[i]);
    }
    return true;
}

namespace {
// Bank 0 $8931-$8969 in the original game (after INC ram_07B7_sprite_chr_ready at $892E), three pieces:
//   check   LDA #$00 / STA ram_0046_sprite_chr_addr_lo / LDX #$00 / JSR sub_9482_special_block_check / CLC / LDA ram_0799_death_or_teleport / BEQ +3 /
//           JSR sub_9694_check_death_or_teleport / BCC +3 / JMP loc_87F4_reload_room                                            (23 bytes)
//   bonus   LDA ram_079C_picked_bonus / BEQ +12 / SEC / SBC #$C0 / JSR bankswitch
//           .byte con_bsw_set_bonus_picked_flag / LDA #$00 / STA ram_079C_picked_bonus                    (17 bytes)
//   on      LDA #$23 / STA $2006 / LDA #$40 / STA $2006 / LDA ram_for_2001 / AND #$EF / STA $2001 (17)
const std::vector<u8> kCheck = {0xA9, 0x00, 0x85, 0x46, 0xA2, 0x00, 0x20, 0x82, 0x94, 0x18, 0xAD, 0x99,
                                0x07, 0xF0, 0x03, 0x20, 0x94, 0x96, 0x90, 0x03, 0x4C, 0xF4, 0x87};
const std::vector<u8> kBonus = {0xAD, 0x9C, 0x07, 0xF0, 0x0C, 0x38, 0xE9, 0xC0, 0x20,
                                0x26, 0xFE, 0x36, 0xA9, 0x00, 0x8D, 0x9C, 0x07};
// Offsets of the ROM addresses in them (JSR sub_9482 / JSR sub_9694 / JMP loc_87F4; JSR bankswitch).
const std::vector<std::size_t> kCheckAbs = {7, 16, 21}, kBonusAbs = {9};
const std::vector<u8> kScreenOn = {0xA9, 0x23, 0x8D, 0x06, 0x20, 0xA9, 0x40, 0x8D, 0x06,
                                   0x20, 0xA5, 0xFE, 0x29, 0xEF, 0x8D, 0x01, 0x20};

// The offsets of `abs` in `parts` joined, for a piece starting at `at`.
std::vector<std::size_t> shifted(const std::vector<std::size_t>& abs, std::size_t at) {
    std::vector<std::size_t> r;
    for (std::size_t i : abs) r.push_back(i + at);
    return r;
}
std::vector<std::size_t> cat(std::vector<std::size_t> a, const std::vector<std::size_t>& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

std::vector<u8> joined(std::initializer_list<const std::vector<u8>*> parts) {
    std::vector<u8> r;
    for (const auto* p : parts) r.insert(r.end(), p->begin(), p->end());
    return r;
}
}  // namespace

const CodePatch& specialTimingPatch() {
    // Patched: bonus, on, check. The bonus/detonator flag is a bit in CHR-RAM written through
    // $2006/$2007 (bank 2 $8065), so it must stay before rendering is turned back on (a real PPU
    // breaks $2007 accesses while rendering). Its BEQ +12 still skips to the next piece (now "on");
    // check's BEQ / BCC are inside it, and its BCC +3 now lands on $896A (the wait for the NMI) instead
    // of on "bonus". JMP loc_87F4_reload_room (a room reload) starts by waiting for the NMI, which turns
    // rendering off.
    static const CodePatch patch = {
        "special-check-timing",
        "Special block check after the screen is back on",
        "Stops the room from shaking (and the game slowing down) while Shadax stands on an escalator or spike "
        "late in the room's special block list, or dies on one: the game turns the screen back on before "
        "checking the special blocks instead of after.",
        {{0, 0x8931, joined({&kCheck, &kBonus, &kScreenOn}), joined({&kBonus, &kScreenOn, &kCheck}),
          cat(kCheckAbs, shifted(kBonusAbs, kCheck.size())), cat(kBonusAbs, shifted(kCheckAbs, kBonus.size() + kScreenOn.size()))}},
        "FIX_SPECIAL_TIMING",
        {{0, 0x8931, 0x896A, R"(; Special block check after the screen is back on -- see _misc/GAME_CODE_CHANGES.md #2
    LDA {ram_079C_picked_bonus@079C}                ; was at $8948: bonus/detonator flag (uses $2007),
    BEQ bra_8942_fix            ;   still with the screen off
    SEC
    SBC #$C0
    JSR {sub_inc_0x007E36_prg_bankswitch@FE26}
    .byte con_bsw_set_bonus_picked_flag
    LDA #$00
    STA {ram_079C_picked_bonus@079C}
bra_8942_fix:
    LDA #> $2340                ; was at $8959: rendering back on
    STA $2006
    LDA #< $2340
    STA $2006
    LDA {ram_for_2001@00FE}
    AND #$EF
    STA $2001
    LDA #$00                    ; was at $8931: now runs with the screen on
    STA {ram_0046_sprite_chr_addr_lo@0046}
    LDX #$00
    JSR {sub_9482_special_block_check@9482}                ; special block check for Shadax + its effect (no PPU access)
    CLC
    LDA {ram_0799_death_or_teleport@0799}
    BEQ bra_8965_fix
    JSR {sub_9694_check_death_or_teleport@9694}                ; dying / teleporting (no PPU access)
bra_8965_fix:
    BCC {bra_896A_infinite_loop@896A}
    JMP {loc_87F4_reload_room@87F4})"}},
    };
    return patch;
}

const CodePatch& specialTimingPatchV1() {
    static const CodePatch patch = {
        "special-check-timing-v1",
        "Special block check after the screen is back on (version 1)",
        "First version: also moved the bonus/detonator flag write after rendering is on, which breaks "
        "detonators on real hardware.",
        {{0, 0x8931, joined({&kCheck, &kBonus, &kScreenOn}), joined({&kScreenOn, &kCheck, &kBonus}),
          cat(kCheckAbs, shifted(kBonusAbs, kCheck.size())),
          cat(shifted(kCheckAbs, kScreenOn.size()), shifted(kBonusAbs, kScreenOn.size() + kCheck.size()))}},
        nullptr,
        {},
    };
    return patch;
}

const CodePatch& keyExitTilePatch() {
    // New code lives in bank 0's unused $FCB9-$FCFF (filled with $FF in the original).
    //
    // $FCB9 check_SE:  JSR sub_9CE4_check_hidden_exit / BNE done / LDA #$FE / STA ram_0774_SE_exit_state / LDA #$00 / done: RTS
    // $FCC6 check_SW:  same with ram_0772_SW_exit_state
    // $FCD3 exit_SW:   LDA ram_0772_SW_exit_state / CMP #$FE / BNE done / LDA $00 / CLC / ADC #$04 / STA $00
    //                  done: LDA ram_0772_SW_exit_state / RTS          ($00 = ram_0000_t04, the tile counter)
    // $FCE5 exit_SE:   same with ram_0774_SE_exit_state
    // Call sites: $AD0C (SE check) and $AD84 (SW check) JSR sub_9CE4_check_hidden_exit -> check_SE / check_SW;
    //             $AA64 / $AA92 LDA ram_0772_SW_exit_state / LDA ram_0774_SE_exit_state -> JSR exit_SW / exit_SE
    //             (flags and A are the same as after the original LDA, so the BMI that follows works).
    auto check = [](u8 ramLo) {
        return std::vector<u8>{0x20, 0xE4, 0x9C, 0xD0, 0x07, 0xA9, 0xFE, 0x8D, ramLo, 0x07, 0xA9, 0x00, 0x60};
    };
    auto exitStep = [](u8 ramLo) {
        return std::vector<u8>{0xAD, ramLo, 0x07, 0xC9, 0xFE, 0xD0, 0x07, 0xA5, 0x00,
                               0x18, 0x69, 0x04, 0x85, 0x00, 0xAD, ramLo, 0x07, 0x60};
    };
    auto ff = [](std::size_t n) { return std::vector<u8>(n, 0xFF); };
    static const CodePatch patch = {
        "key-exit-tiles",
        "Stable tiles for key-locked exits",
        "Keeps special-block tile numbers the same whether a key-locked SE/SW exit is open or closed.",
        {
            {0, 0xFCB9, ff(13), check(0x74), {}, {1}},
            {0, 0xFCC6, ff(13), check(0x72), {}, {1}},
            {0, 0xFCD3, ff(18), exitStep(0x72)},
            {0, 0xFCE5, ff(18), exitStep(0x74)},
            {0, 0xAD0C, {0x20, 0xE4, 0x9C}, {0x20, 0xB9, 0xFC}, {1}, {1}},
            {0, 0xAD84, {0x20, 0xE4, 0x9C}, {0x20, 0xC6, 0xFC}, {1}, {1}},
            {0, 0xAA64, {0xAD, 0x72, 0x07}, {0x20, 0xD3, 0xFC}, {}, {1}},
            {0, 0xAA92, {0xAD, 0x74, 0x07}, {0x20, 0xE5, 0xFC}, {}, {1}},
        },
        "FIX_KEY_EXIT_TILES",
        {
            {0, 0xFCB9, 0xFCF7, R"(; Stable tiles for key-locked exits -- see _misc/GAME_CODE_CHANGES.md #1
sub_FCB9_check_SE_exit:         ; replaces JSR {sub_9CE4_check_hidden_exit@9CE4} at $AD0C
    JSR {sub_9CE4_check_hidden_exit@9CE4}                ; Z = 1 if the exit is hidden
    BNE @done
    LDA #$FE                    ; hidden: remember it for {sub_AA64_SW_SE_exit_tiles@AA64}
    STA {ram_0774_SE_exit_state@0774}
    LDA #$00                    ; Z = 1 again for the caller's BEQ
@done:
    RTS

sub_FCC6_check_SW_exit:         ; replaces JSR {sub_9CE4_check_hidden_exit@9CE4} at $AD84
    JSR {sub_9CE4_check_hidden_exit@9CE4}
    BNE @done
    LDA #$FE
    STA {ram_0772_SW_exit_state@0772}
    LDA #$00
@done:
    RTS

sub_FCD3_SW_exit_tiles:         ; replaces LDA {ram_0772_SW_exit_state@0772} at $AA64
    LDA {ram_0772_SW_exit_state@0772}
    CMP #$FE
    BNE @done
    LDA {ram_0000_t04@0000}            ; hidden exit: skip the 4 tiles it would have used
    CLC
    ADC #$04
    STA {ram_0000_t04@0000}
@done:
    LDA {ram_0772_SW_exit_state@0772}                ; same A and flags as the original LDA (for the BMI after it)
    RTS

sub_FCE5_SE_exit_tiles:         ; replaces LDA {ram_0774_SE_exit_state@0774} at $AA92
    LDA {ram_0774_SE_exit_state@0774}
    CMP #$FE
    BNE @done
    LDA {ram_0000_t04@0000}
    CLC
    ADC #$04
    STA {ram_0000_t04@0000}
@done:
    LDA {ram_0774_SE_exit_state@0774}
    RTS)"},
            {0, 0xAD0C, 0xAD0F, "    JSR sub_FCB9_check_SE_exit  ; was JSR {sub_9CE4_check_hidden_exit@9CE4} (GAME_CODE_CHANGES.md #1)"},
            {0, 0xAD84, 0xAD87, "    JSR sub_FCC6_check_SW_exit  ; was JSR {sub_9CE4_check_hidden_exit@9CE4} (GAME_CODE_CHANGES.md #1)"},
            {0, 0xAA64, 0xAA67, "    JSR sub_FCD3_SW_exit_tiles  ; was LDA {ram_0772_SW_exit_state@0772} (GAME_CODE_CHANGES.md #1)"},
            {0, 0xAA92, 0xAA95, "    JSR sub_FCE5_SE_exit_tiles  ; was LDA {ram_0774_SE_exit_state@0774} (GAME_CODE_CHANGES.md #1)"},
        },
    };
    return patch;
}

const CodePatch& itemPictureTilesPatch() {
    // Bank 2 $A592-$A5A7 in ofs_out_0x01258C_19_draw_item_picture, in the same 22 bytes:
    //   original  LDA #<keys / STA $22 / LDA #>keys / STA $23 / PLA / PHA / CMP #$15 / BCC +8 /
    //             LDA #<credits / STA $22 / LDA #>credits / STA $23
    //   patched   PLA / TAX / PHA / LDY #<keys / LDA tbl_8533_tilemap_data_hi + $16,X / CMP #$AD / LDA #>keys / BCC +4 /
    //             LDY #<credits / LDA #>credits / STY $22 / STA $23
    // X and Y are loaded again right after it (LDX #$DB, LDY #$00).
    static const CodePatch patch = {
        "item-picture-tiles",
        "Big picture tiles by picture",
        "Picks the tiles of the picture shown for a collected item by the picture instead of by the item's number, so "
        "that a hat can be changed to a potion and a potion to a hat (Tools > Edit objects).",
        {{2, 0xA592,
          {0xA9, 0xE4, 0x85, 0x22, 0xA9, 0xE6, 0x85, 0x23, 0x68, 0x48, 0xC9, 0x15, 0x90, 0x08, 0xA9, 0x44, 0x85, 0x22, 0xA9, 0xF1, 0x85, 0x23},
          {0x68, 0xAA, 0x48, 0xA0, 0xE4, 0xBD, 0x49, 0x85, 0xC9, 0xAD, 0xA9, 0xE6, 0x90, 0x04, 0xA0, 0x44, 0xA9, 0xF1, 0x84, 0x22, 0x85, 0x23},
          {},
          {6}}},
        "FIX_ITEM_PICTURE_TILES",
        {{2, 0xA592, 0xA5A8, R"(; Big picture tiles by picture -- see _misc/GAME_CODE_CHANGES.md #4
    PLA                         ; item ID - $C0
    TAX
    PHA
    LDY #< tbl_0x01E6F4_key_icon    ; hats, magic boots, keys
    LDA {tbl_8533_tilemap_data_hi@8533} + $16,X
    CMP #> {_off010_AD38_31_item_potion@AD38}    ; their tilemaps come before the potions'
    LDA #> tbl_0x01E6F4_key_icon
    BCC bra_A5A4_fix
    LDY #< tbl_0x01F154_credit_icon    ; potions, staff pieces, credits
    LDA #> tbl_0x01F154_credit_icon
bra_A5A4_fix:
    STY {ram_0022_temp@0022}
    STA {ram_0023_temp@0023})"}},
    };
    return patch;
}

const CodePatch& keepItemsPatch() {
    // Bank 0 $9626 in sub_957D_use_credit: JSR sub_8B42_write_from_buffer_to_ppu, which writes the credit's copy of the
    // picked-up bits to $1FC8. The next instructions set X and $2006 again, and nothing uses A or the buffer.
    static const CodePatch patch = {
        "keep-items-continue",
        "Keep items after a continue",
        "Keeps everything collected before the game over when the player continues with a credit: hats, magic boots, "
        "keys, staff pieces, potions, credits and triggered detonators. In the original game everything collected "
        "after picking up the credit is lost.",
        {{0, 0x9626, {0x20, 0x42, 0x8B}, {0xEA, 0xEA, 0xEA}, {1}, {}}},
        "FIX_KEEP_ITEMS",
        {{0, 0x9626, 0x9629, R"(; Keep items after a continue -- see _misc/GAME_CODE_CHANGES.md #5
    NOP                         ; was JSR {sub_8B42_write_from_buffer_to_ppu@8B42}: the credit's older copy of the
    NOP                         ;   picked-up bits is not written over the current ones at $1FC8
    NOP)"}},
    };
    return patch;
}

const CodePatch& completionRatePatch() {
    // Bank 2, both in the space of the original code. sub_81F8_calculate_percents: digits are tiles, $01 = "0", so a tens
    // digit of $0B (10) or more is 100% and up. _1C_draw_game_over_text: the digits are drawn with loops, which makes
    // room for the hundreds; the "." and, below 100%, the place of the "1" are skipped by reading $2007, as before.
    static const CodePatch patch = {
        "completion-rate",
        "Show a completion rate of 100% and more",
        "Draws the missing 1 on the game over screen, which shows 100.00 percent as 00.00 in the original game, and lets all "
        "screens show 110% and up.",
        {{2, 0x8256,
          {0xAD, 0x7C, 0x03, 0xC9, 0x0B, 0xD0, 0x0A, 0xA9, 0x02, 0x8D, 0x7B, 0x03, 0xA9, 0x01, 0x8D, 0x7C, 0x03},
          {0xAD, 0x7C, 0x03, 0xC9, 0x0B, 0x90, 0x0A, 0xE9, 0x0A, 0x8D, 0x7C, 0x03, 0xA9, 0x02, 0x8D, 0x7B, 0x03}},
         {2, 0xA793,
          {0xA9, 0x22, 0x8D, 0x06, 0x20, 0xA9, 0x09, 0x8D, 0x06, 0x20, 0xAD, 0x7C, 0x03, 0x8D, 0x07, 0x20, 0xAD,
           0x7D, 0x03, 0x8D, 0x07, 0x20, 0xCD, 0x07, 0x20, 0xAD, 0x7F, 0x03, 0x8D, 0x07, 0x20, 0xAD, 0x80, 0x03,
           0x8D, 0x07, 0x20, 0xA9, 0x21, 0x8D, 0x06, 0x20, 0xA9, 0xAB, 0x8D, 0x06, 0x20, 0xAD, 0x56, 0x03, 0x8D,
           0x07, 0x20, 0xAD, 0x57, 0x03, 0x8D, 0x07, 0x20, 0xAD, 0x58, 0x03, 0x8D, 0x07, 0x20},
          {0xA9, 0x22, 0x8D, 0x06, 0x20, 0xA9, 0x08, 0x8D, 0x06, 0x20, 0xAD, 0x7B, 0x03, 0xC9, 0x02, 0xD0, 0x05,
           0x8D, 0x07, 0x20, 0xF0, 0x03, 0xCD, 0x07, 0x20, 0xA2, 0xFB, 0xE0, 0xFD, 0xD0, 0x04, 0xCD, 0x07, 0x20,
           0xE8, 0xBD, 0x81, 0x02, 0x8D, 0x07, 0x20, 0xE8, 0xD0, 0xEF, 0xA9, 0x21, 0x8D, 0x06, 0x20, 0xA9, 0xAB,
           0x8D, 0x06, 0x20, 0xA2, 0xFD, 0xBD, 0x59, 0x02, 0x8D, 0x07, 0x20, 0xE8, 0xD0, 0xF7}}},
        "FIX_COMPLETION_RATE",
        {{2, 0x8256, 0x8267, R"(; Show a completion rate of 100% and more -- see _misc/GAME_CODE_CHANGES.md #7
    LDA {ram_037C_percent_tens@037C}
    CMP #$0B                    ; 10 or more ($01 is "0")
    BCC {bra_8267_RTS@8267}
    SBC #$0A                    ; carry is set
    STA {ram_037C_percent_tens@037C}
    LDA #$02                    ; "1"
    STA {ram_037B_percent_hundreds@037B})"},
         {2, 0xA793, 0xA7D4, R"(; Show a completion rate of 100% and more -- see _misc/GAME_CODE_CHANGES.md #7
    LDA #> $2208
    STA $2006
    LDA #< $2208
    STA $2006
    LDA {ram_037B_percent_hundreds@037B}
    CMP #$02                    ; "1", else the pause menu's blank tile
    BNE bra_A7A9_fix_below_100
    STA $2007
    BEQ bra_A7AC_fix_percent    ; jmp
bra_A7A9_fix_below_100:
    CMP $2007                   ; dummy read: leave the tile as it is
bra_A7AC_fix_percent:
    LDX #$FB
bra_A7AE_fix_loop:
    CPX #$FD
    BNE bra_A7B6_fix_digit
    CMP $2007                   ; dummy read: skip the "."
    INX
bra_A7B6_fix_digit:
    LDA {ram_037C_percent_tens@037C} - $FB,X
    STA $2007
    INX
    BNE bra_A7AE_fix_loop
    LDA #> $21AB
    STA $2006
    LDA #< $21AB
    STA $2006
    LDX #$FD
bra_A7CB_fix_rooms_loop:
    LDA {ram_0356_rooms_hundreds@0356} - $FD,X
    STA $2007
    INX
    BNE bra_A7CB_fix_rooms_loop)"}},
    };
    return patch;
}

const CodePatch& visibleBuildPatch() {
    static const CodePatch patch = {
        "visible-room-build",
        "Show rooms while they are built",
        "Keeps the picture on when Shadax goes to another room, so the room is seen being drawn piece by piece instead of a "
        "black screen. Rooms load a little slower: usually a bit over a second instead of half a second, and up to "
        "four seconds with many blocks.",
        {
#define SOL_VISIBLE_BUILD_EDITS
#include "core/visible_build_patch.inc"
#undef SOL_VISIBLE_BUILD_EDITS
        },
        "FIX_VISIBLE_ROOM_BUILD",
        {
#define SOL_VISIBLE_BUILD_ASM
#include "core/visible_build_patch.inc"
#undef SOL_VISIBLE_BUILD_ASM
        },
    };
    return patch;
}

bool removeVisibleBuild(std::vector<u8>& prg) {
    if (prg.size() != static_cast<std::size_t>(Rom::kExpandedBankCount) * Rom::kBankSize) return false;
    const PatchEdit first = relocatedEdit(visibleBuildPatch().edits.back());  // quick look: bank 5's code
    if (prg[static_cast<std::size_t>(first.bank) * Rom::kBankSize + (first.addr - 0x8000u)] == 0xFF) return false;
    Rom rom;
    rom.bytes().assign(Rom::kHeaderSize, 0);
    rom.bytes().insert(rom.bytes().end(), prg.begin(), prg.end());
    if (!revertPatch(rom, visibleBuildPatch())) return false;
    std::copy(rom.bytes().begin() + Rom::kHeaderSize, rom.bytes().end(), prg.begin());
    return true;
}

std::vector<const CodePatch*> currentCodePatches() {
    return {&keyExitTilePatch(), &specialTimingPatch(), &itemPictureTilesPatch(), &keepItemsPatch(), &visibleBuildPatch(), &completionRatePatch()};
}

}  // namespace sol
