#include "core/texts.hpp"

#include <algorithm>
#include <cstdio>
#include <map>

#include "core/layout.hpp"

namespace sol {

namespace {

// --- Where everything is (see texts.hpp) --------------------------------------------------------

constexpr int kBank0 = 0, kBank1 = 1, kBank2 = 2;

// Addresses in the original game; RomAddr/RomEnd give where they are now (core/layout.hpp).
// bank 1: cut-scenes
constexpr RomAddr kCutTextLo{1, 0x87B2}, kCutTextHi{1, 0x87BC}, kCutPalLo{1, 0x879E}, kCutPalHi{1, 0x87A8};
constexpr RomAddr kCutChrLo{1, 0x8776}, kCutChrHi{1, 0x8780}, kCutDataLo{1, 0x878A}, kCutDataHi{1, 0x8794};
constexpr RomAddr kCutTime{0, 0x87BC}, kShowScreen{0, 0x86F5};
constexpr RomAddr kShowNothing{0, 0x8541};  // the RTS at the end of sub_8500_story: called in place of kShowScreen to leave a screen out
constexpr u16 kTitlePicturePal = 0x8B57;    // bank 1
constexpr RomAddr kCutPool{1, 0x87C6};
constexpr RomEnd kCutPoolEnd{1, 0x8A92};  // $8A92: entry 0, the title screen's attributes (left alone)
constexpr RomAddr kEndScreen{1, 0xBDBF};
constexpr RomEnd kEndScreenEnd{1, 0xBE16};
constexpr RomAddr kCredits{1, 0xBE76};
constexpr RomEnd kCreditsEnd{1, 0xC040};
// bank 0: palettes
constexpr RomAddr kEndPal{0, 0xBC70}, kTitlePal{0, 0xBC90};
// bank 2
constexpr RomAddr kHidden{2, 0x8000};
constexpr RomAddr kStaff{2, 0x8786};
constexpr RomEnd kStaffEnd{2, 0x87DA};
constexpr RomAddr kTitleLo{2, 0xA635}, kTitleHi{2, 0xA639}, kTitlePool{2, 0xA63D};
constexpr RomEnd kTitlePoolEnd{2, 0xA786};  // $A786: code
constexpr RomAddr kGameOver{2, 0xA7D5};
constexpr RomEnd kGameOverEnd{2, 0xA81E};
constexpr RomAddr kContinue{2, 0xA85E};
constexpr RomEnd kContinueEnd{2, 0xA896};
constexpr RomAddr kBigPalLo{2, 0xA8DC}, kBigPalHi{2, 0xA90F};
constexpr RomAddr kBigTextLo{2, 0xAA8A}, kBigTextHi{2, 0xAABD}, kBigPool{2, 0xAAF0};
constexpr RomEnd kBigPoolEnd{2, 0xAB88};
constexpr RomAddr kFont{2, 0x9A0C};
constexpr RomEnd kFontEnd{2, 0x9E7C};
constexpr RomAddr kEndFont{1, 0xBB54};  // $170 bytes: values $48-$5E on the ending screen

// The portraits: where their parts are in the original game, and the attribute table's first 32 bytes.
struct PortraitData {
    const char* name;
    u16 chr, data, pal;
    std::array<u8, 32> attr;
};
constexpr std::array<u8, 32> kPlainAttr = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0x55, 0x05, 0x05, 0x05, 0x55, 0x05, 0x05,
                                           0, 0x55, 0, 0, 0, 0x55, 0, 0, 0, 0x55, 0, 0, 0, 0x55, 0, 0};
constexpr PortraitData kPortraitData[kPortraits] = {
    {"Princess (opening)", 0x92C5, 0x9D25, 0x8AF7, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0x55, 0xA5, 0xF5, 0x05, 0x55, 0x05, 0x05,
                                                    0, 0x55, 0xAA, 0x0F, 0x88, 0x55, 0, 0, 0, 0x55, 0xAA, 0, 0x88, 0x55, 0, 0}},
    {"Princess (ending)", 0x92C5, 0x9E2D, 0x8B17, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0x55, 0xA5, 0x05, 0x85, 0x55, 0x05, 0x05,
                                                   0, 0x55, 0xAA, 0x0F, 0x88, 0x55, 0, 0, 0, 0x55, 0xAA, 0, 0x88, 0x55, 0, 0}},
    {"Shadax", 0x9F9F, 0xA78F, 0x8B37, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0x55, 0x05, 0x05, 0x05, 0x55, 0x05, 0x05,
                                        0, 0x55, 0xC0, 0xFF, 0x30, 0x55, 0, 0, 0, 0x55, 0, 0x3F, 0, 0x55, 0, 0}},
    {"Morbius", 0x8B77, 0x91F7, 0x8AD7, kPlainAttr},
    {"Morbius (defeated)", 0xA890, 0xAB20, 0x8AD7, kPlainAttr},
};
constexpr std::array<int, kCutsceneTexts> kOriginalPortraits = {kPrincessOpening, kShadaxPortrait, kMorbiusPortrait, kShadaxPortrait, kMorbiusPortrait,
                                                                kPrincessEnding, kMorbiusPortrait, kShadaxPortrait, kMorbiusDefeated};
constexpr std::array<u8, kCutsceneTexts> kOriginalTimes = {0x32, 0x3C, 0x3C, 0x37, 0xC8, 0x32, 0x50, 0x50, 0x50};
constexpr std::array<int, kEndingCutscenes> kOriginalEnding = {5, 1, 6, 7, 8};
// bank 0, the ending: LDX #entry / JSR sub_86F5_show_static_screen.
constexpr u16 kEndingLoads[kEndingCutscenes] = {0x81D7, 0x81DC, 0x81E1, 0x8218, 0x82DB};
constexpr std::array<int, 2> kOriginalOpening = {2, 3};
// bank 0, the opening's two loops: LDX #first / TXA / PHA / JSR sub_86F5_show_static_screen ... CPX #last + 1.
struct OpeningLoop {
    u16 load, call, compare;
};
constexpr OpeningLoop kOpeningLoops[2] = {{0x8513, 0x8517, 0x8522}, {0x852E, 0x8532, 0x853D}};
// bank 0: LDA #colour / STA ram_buffer_palette + 1..3, the staff message's colours.
constexpr u16 kStaffColours = 0x8B1D;

bool bytesAt(const Rom& rom, int bank, u16 originalPc, std::initializer_list<int> bytes) {  // -1: any byte
    u16 a = addrOfVerified(bank, originalPc);
    for (int b : bytes) {
        if (b >= 0 && rom.read(bank, a) != b) return false;
        ++a;
    }
    return true;
}

// What the JSR at `originalPc` (bank 0) calls: 1 the screen, 0 nothing (kShowNothing), -1 something else.
int screenCall(const Rom& rom, u16 originalPc) {
    if (bytesAt(rom, kBank0, originalPc, {0x20, lo(kShowScreen), hi(kShowScreen)})) return 1;
    return bytesAt(rom, kBank0, originalPc, {0x20, lo(kShowNothing), hi(kShowNothing)}) ? 0 : -1;
}
void setScreenCall(Rom& rom, u16 originalPc, bool shown) {
    const u16 a = addrOfVerified(kBank0, originalPc), target = shown ? kShowScreen : kShowNothing;
    rom.write(kBank0, static_cast<u16>(a + 1), lo(target));
    rom.write(kBank0, static_cast<u16>(a + 2), hi(target));
}

// How many screens each part of the opening shows. False when they are not entry 1 and the ones after it.
bool readOpening(const Rom& rom, std::array<int, 2>& counts) {
    int first = 1;
    for (std::size_t k = 0; k < 2; ++k) {
        const OpeningLoop& l = kOpeningLoops[k];
        if (!bytesAt(rom, kBank0, l.load, {0xA2, -1, 0x8A, 0x48}) || !bytesAt(rom, kBank0, l.compare, {0xE0, -1})) return false;
        const int start = rom.read(kBank0, static_cast<u16>(addrOfVerified(kBank0, l.load) + 1));
        const int end = rom.read(kBank0, static_cast<u16>(addrOfVerified(kBank0, l.compare) + 1));
        const int call = screenCall(rom, l.call);
        if (call < 0 || (call == 1 ? start != first || end <= start || end > kCutsceneTexts + 1 : end != start + 1)) return false;
        counts[k] = call ? end - start : 0;
        first += counts[k];
    }
    return true;
}

// The code that picks the cut-scenes' portraits and order.
bool sceneCodeLooksOriginal(const Rom& rom) {
    bool ok = bytesAt(rom, kBank1, 0x8521, {0xBD, lo(kCutChrLo), hi(kCutChrLo)}) && bytesAt(rom, kBank1, 0x8526, {0xBD, lo(kCutChrHi), hi(kCutChrHi)}) &&
              bytesAt(rom, kBank1, 0x8586, {0xBD, lo(kCutDataLo), hi(kCutDataLo)}) && bytesAt(rom, kBank1, 0x858B, {0xBD, lo(kCutDataHi), hi(kCutDataHi)}) &&
              bytesAt(rom, kBank0, 0x876B, {0xBD, lo(kCutTime), hi(kCutTime)}) && bytesAt(rom, kBank0, 0x8541, {0x60});
    std::array<int, 2> opening{};
    ok = ok && readOpening(rom, opening);
    for (u16 a : kEndingLoads) {
        const int call = screenCall(rom, static_cast<u16>(a + 2));
        ok = ok && bytesAt(rom, kBank0, a, {0xA2, -1}) && call >= 0;
        const u8 entry = rom.read(kBank0, static_cast<u16>(addrOfVerified(kBank0, a) + 1));
        ok = ok && (call == 0 || (entry >= 1 && entry <= kCutsceneTexts));
    }
    return ok;
}
bool staffColoursLookOriginal(const Rom& rom) {
    return bytesAt(rom, kBank0, kStaffColours, {0xA9, -1, 0x8D, 0x01, 0x01, 0xA9, -1, 0x8D, 0x02, 0x01, 0xA9, -1, 0x8D, 0x03, 0x01});
}

// The code still reads the tables from where they are.
bool codeLooksOriginal(const Rom& rom) {
    auto is = [&](int bank, u16 originalPc, std::initializer_list<u8> bytes) {
        u16 a = addrOfVerified(bank, originalPc);
        for (u8 b : bytes)
            if (rom.read(bank, a++) != b) return false;
        return true;
    };
    return is(kBank1, 0x8563, {0xBD, lo(kCutTextLo), hi(kCutTextLo)}) && is(kBank1, 0x8568, {0xBD, lo(kCutTextHi), hi(kCutTextHi)}) &&
           is(kBank1, 0x8572, {0xBD, lo(kCutPalLo), hi(kCutPalLo)}) && is(kBank1, 0x8577, {0xBD, lo(kCutPalHi), hi(kCutPalHi)}) &&
           is(kBank1, 0xBCE6, {0xA9, lo(kEndScreen)}) && is(kBank1, 0xBCEA, {0xA9, hi(kEndScreen)}) &&
           is(kBank0, 0x8364, {0xA9, lo(kCredits)}) && is(kBank0, 0x8368, {0xA9, hi(kCredits)}) &&
           is(kBank0, 0x8376, {0xA2, lo(kEndPal), 0xA0, hi(kEndPal)}) && is(kBank0, 0xBD41, {0xB9, lo(kTitlePal), hi(kTitlePal)}) &&
           is(kBank2, 0x8779, {0xA9, lo(kStaff)}) && is(kBank2, 0x877D, {0xA9, hi(kStaff)}) &&
           is(kBank2, 0xA625, {0xBD, lo(kTitleHi), hi(kTitleHi)}) && is(kBank2, 0xA62A, {0xBD, lo(kTitleLo), hi(kTitleLo)}) &&
           is(kBank2, 0xA786, {0xA9, lo(kGameOver)}) && is(kBank2, 0xA78A, {0xA9, hi(kGameOver)}) &&
           is(kBank2, 0xA81E, {0xA9, lo(kContinue)}) && is(kBank2, 0xA822, {0xA9, hi(kContinue)}) &&
           is(kBank2, 0xA896, {0xBD, lo(kBigPalLo), hi(kBigPalLo)}) && is(kBank2, 0xA89B, {0xBD, lo(kBigPalHi), hi(kBigPalHi)}) &&
           is(kBank2, 0xA5D8, {0xBD, lo(kBigTextLo), hi(kBigTextLo)}) && is(kBank2, 0xA5DD, {0xBD, lo(kBigTextHi), hi(kBigTextHi)});
}

u16 pointer(const Rom& rom, int bank, u16 lo, u16 hi, int i) {
    return static_cast<u16>(rom.read(bank, static_cast<u16>(lo + i)) | (rom.read(bank, static_cast<u16>(hi + i)) << 8));
}

// How the routine reads an attribute table after $FD.
enum class Attr { Cutscene, Bytes64 };  // sub_870F_draw_text_lines: 32 bytes, then $FF or 32 more; sub_A5E4: 64 bytes

// One stream from `a`, read no further than `limit`.
bool parseStream(const Rom& rom, int bank, u16 a, u16 limit, Attr mode, TextBlock& out) {
    out = {};
    while (a < limit) {
        const u8 b = rom.read(bank, a);
        if (b == 0xFF) {
            out.tail = {0xFF};
            return true;
        }
        if (b == 0xFE) {
            if (a + 3 > limit) return false;
            if (a + 3 < limit && rom.read(bank, static_cast<u16>(a + 3)) == 0xFD) {
                unsigned end = a + 4u + (mode == Attr::Cutscene ? 32u : 64u);
                if (mode == Attr::Cutscene) end = (end < limit && rom.read(bank, static_cast<u16>(end)) == 0xFF) ? end + 1 : end + 32;
                end = std::min<unsigned>(end, limit);  // the rest would be the next text's bytes
                for (unsigned k = a; k < end; ++k) out.tail.push_back(rom.read(bank, static_cast<u16>(k)));
                return true;
            }
            out.lines.push_back({rom.read16(bank, static_cast<u16>(a + 1)), {}});
            a = static_cast<u16>(a + 3);
            continue;
        }
        if (b == 0xFD || out.lines.empty()) return false;
        out.lines.back().chars.push_back(b);
        ++a;
    }
    return false;
}

// Texts behind a pointer table (entries first..first+count-1), in ROM order; `of` gets entry -> text.
bool readPool(const Rom& rom, int bank, u16 lo, u16 hi, int first, int count, u16 pool, u16 poolEnd, Attr mode,
              std::vector<TextBlock>& blocks, std::vector<int>& of, bool keepUnused = false) {
    std::vector<u16> addrs;
    for (int i = 0; i < count; ++i) {
        const u16 a = pointer(rom, bank, lo, hi, first + i);
        if (a < pool || a >= poolEnd) return false;
        addrs.push_back(a);
    }
    std::vector<u16> sorted = addrs;
    if (keepUnused) {
        // Texts no entry points at (a kind of item the game has none of now) are still there among the others.
        for (int a = pool; a < poolEnd && rom.read(bank, static_cast<u16>(a)) == 0xFE; ++a) {
            sorted.push_back(static_cast<u16>(a));
            while (a < poolEnd && rom.read(bank, static_cast<u16>(a)) != 0xFF) a += rom.read(bank, static_cast<u16>(a)) == 0xFE ? 3 : 1;
        }
    }
    std::sort(sorted.begin(), sorted.end());
    sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
    blocks.assign(sorted.size(), {});
    for (std::size_t k = 0; k < sorted.size(); ++k)
        if (!parseStream(rom, bank, sorted[k], k + 1 < sorted.size() ? sorted[k + 1] : poolEnd, mode, blocks[k])) return false;
    of.clear();
    for (u16 a : addrs) of.push_back(static_cast<int>(std::lower_bound(sorted.begin(), sorted.end(), a) - sorted.begin()));
    return true;
}

bool readFixed(const Rom& rom, int bank, u16 a, u16 end, TextBlock& out) {
    return parseStream(rom, bank, a, end, Attr::Cutscene, out) && out.tail == std::vector<u8>{0xFF};
}

// Writes `blocks` one after another into [pool, poolEnd) (at its end when `alignEnd`), the rest $FF.
// Returns each block's address, or nothing when they do not fit.
std::optional<std::vector<u16>> packPool(Rom& rom, int bank, u16 pool, u16 poolEnd, const std::vector<const TextBlock*>& blocks,
                                         bool alignEnd) {
    std::vector<u8> blob;
    std::vector<u16> at;
    for (const TextBlock* b : blocks) {
        at.push_back(static_cast<u16>(blob.size()));
        const auto e = b->encode();
        blob.insert(blob.end(), e.begin(), e.end());
    }
    const std::size_t cap = poolEnd - pool;
    if (blob.size() > cap) return std::nullopt;
    const std::size_t start = alignEnd ? cap - blob.size() : 0;
    for (std::size_t i = 0; i < cap; ++i)
        rom.write(bank, static_cast<u16>(pool + i), i >= start && i - start < blob.size() ? blob[i - start] : 0xFF);
    for (auto& a : at) a = static_cast<u16>(pool + start + a);
    return at;
}

void writePointers(Rom& rom, int bank, u16 lo, u16 hi, int first, const std::vector<u16>& addrOfEntry) {
    for (std::size_t i = 0; i < addrOfEntry.size(); ++i) {
        rom.write(bank, static_cast<u16>(lo + first + static_cast<int>(i)), static_cast<u8>(addrOfEntry[i] & 0xFF));
        rom.write(bank, static_cast<u16>(hi + first + static_cast<int>(i)), static_cast<u8>(addrOfEntry[i] >> 8));
    }
}

bool writeFixed(Rom& rom, int bank, u16 a, u16 end, const TextBlock& b) {
    const auto e = b.encode();
    if (e.size() > static_cast<std::size_t>(end - a)) return false;
    for (u16 k = a; k < end; ++k) rom.write(bank, k, k - a < static_cast<int>(e.size()) ? e[static_cast<std::size_t>(k - a)] : 0xFF);
    return true;
}

std::vector<u8> encodeCredits(const std::vector<std::vector<u8>>& lines) {
    std::vector<u8> out;
    for (const auto& l : lines) {
        if (l.empty()) {
            out.push_back(0xFE);
            continue;
        }
        for (int i = 0; i < kCreditsLineWidth; ++i) out.push_back(i < static_cast<int>(l.size()) ? l[static_cast<std::size_t>(i)] : 0x00);
    }
    out.push_back(0xFF);
    return out;
}

int blockBytes(const std::vector<TextBlock>& v) {
    int n = 0;
    for (const auto& b : v) n += static_cast<int>(b.bytes());
    return n;
}

}  // namespace

std::size_t TextBlock::bytes() const {
    std::size_t n = tail.empty() ? 1 : tail.size();
    for (const auto& l : lines) n += 3 + l.chars.size();
    return n;
}

std::vector<u8> TextBlock::encode() const {
    std::vector<u8> out;
    for (const auto& l : lines) {
        out.push_back(0xFE);
        out.push_back(static_cast<u8>(l.ppu & 0xFF));
        out.push_back(static_cast<u8>(l.ppu >> 8));
        out.insert(out.end(), l.chars.begin(), l.chars.end());
    }
    if (tail.empty()) out.push_back(0xFF);
    else out.insert(out.end(), tail.begin(), tail.end());
    return out;
}

bool TextBlock::attributes(std::array<u8, 64>& out) const {
    if (tail.size() < 5 || tail[0] != 0xFE || tail[3] != 0xFD) return false;
    const int at = (tail[1] | (tail[2] << 8)) - 0x23C0;
    if (at < 0 || at >= 64) return false;
    out.fill(0);
    std::vector<u8> v(tail.begin() + 4, tail.end());
    if (v.size() == 33 && v.back() == 0xFF) {  // sub_870F_draw_text_lines: $FF = the other 32 bytes are $55
        v.pop_back();
        v.insert(v.end(), 32, 0x55);
    }
    for (std::size_t i = 0; i < v.size() && at + static_cast<int>(i) < 64; ++i) out[static_cast<std::size_t>(at) + i] = v[i];
    return true;
}

const char* portraitName(int portrait) { return portrait >= 0 && portrait < kPortraits ? kPortraitData[portrait].name : "?"; }

bool setCutscenePortrait(GameTexts& t, int entry, int portrait) {
    if (!t.cutsceneScenesOk || entry < 0 || entry >= kCutsceneTexts || portrait < 0 || portrait >= kPortraits) return false;
    const PortraitData& p = kPortraitData[portrait];
    const auto e = static_cast<std::size_t>(entry);
    std::vector<u8>& tail = t.cutscene[e].tail;
    const auto pal = std::find(t.cutscenePalAddr.begin(), t.cutscenePalAddr.end(), p.pal);
    // $FE $C0 $23 $FD, then the attributes.
    if (pal == t.cutscenePalAddr.end() || tail.size() < 4 + p.attr.size() || tail[0] != 0xFE || tail[1] != 0xC0 || tail[2] != 0x23 || tail[3] != 0xFD)
        return false;
    std::copy(p.attr.begin(), p.attr.end(), tail.begin() + 4);
    t.cutscenePalOf[e] = static_cast<int>(pal - t.cutscenePalAddr.begin());
    t.cutscenePortrait[e] = portrait;
    return true;
}

void swapCutscenes(GameTexts& t, int a, int b) {
    if (!t.cutsceneScenesOk || a == b || a < 0 || b < 0 || a >= kCutsceneTexts || b >= kCutsceneTexts) return;
    const auto x = static_cast<std::size_t>(a), y = static_cast<std::size_t>(b);
    std::swap(t.cutscene[x], t.cutscene[y]);
    std::swap(t.cutscenePalOf[x], t.cutscenePalOf[y]);
    std::swap(t.cutscenePortrait[x], t.cutscenePortrait[y]);
    std::swap(t.cutsceneTime[x], t.cutsceneTime[y]);
    auto follow = [&](auto& list) {
        for (int& i : list) i = i == a ? b : i == b ? a : i;
    };
    follow(t.cutsceneOrder);  // the texts stay where they are in the ROM
    follow(t.endingCutscenes);
}

namespace {
// Moves an entry to another number; the ones between shift by one.
int renumberCutscene(GameTexts& t, int from, int to) {
    for (; from < to; ++from) swapCutscenes(t, from, from + 1);
    for (; from > to; --from) swapCutscenes(t, from, from - 1);
    return to;
}
}  // namespace

int moveInOpening(GameTexts& t, int entry, bool later) {
    if (!t.cutsceneScenesOk || entry < 0 || entry >= t.openingTotal()) return -1;
    auto& n = t.openingCutscenes;
    if (later && entry == n[0] - 1) return --n[0], ++n[1], entry;
    if (!later && entry == n[0]) return ++n[0], --n[1], entry;
    const int to = later ? entry + 1 : entry - 1;
    return to < 0 || to >= t.openingTotal() ? -1 : renumberCutscene(t, entry, to);
}

int removeFromOpening(GameTexts& t, int entry) {
    if (!t.cutsceneScenesOk || entry < 0 || entry >= t.openingTotal()) return -1;
    const bool first = entry < t.openingCutscenes[0];
    entry = renumberCutscene(t, entry, t.openingTotal() - 1);
    --t.openingCutscenes[first ? 0 : 1];
    return entry;
}

int addToOpening(GameTexts& t, int entry) {
    if (!t.cutsceneScenesOk || entry < t.openingTotal() || entry >= kCutsceneTexts) return -1;
    entry = renumberCutscene(t, entry, t.openingTotal());
    ++t.openingCutscenes[1];
    return entry;
}

void setOriginalCutscenes(GameTexts& t) {
    if (!t.cutsceneScenesOk) return;
    t.cutscenePortrait = kOriginalPortraits;
    for (std::size_t i = 0; i < t.cutscenePalOf.size(); ++i) {
        const auto pal = std::find(t.cutscenePalAddr.begin(), t.cutscenePalAddr.end(), kPortraitData[kOriginalPortraits[i]].pal);
        if (pal != t.cutscenePalAddr.end()) t.cutscenePalOf[i] = static_cast<int>(pal - t.cutscenePalAddr.begin());
    }
    t.cutsceneTime = kOriginalTimes;
    t.openingCutscenes = kOriginalOpening;
    t.endingCutscenes = kOriginalEnding;
}

std::vector<TextSpace> textSpace(const GameTexts& t) {
    std::vector<TextSpace> out;
    out.push_back({"Cut-scenes", blockBytes({t.cutscene.begin(), t.cutscene.end()}), kCutPoolEnd - kCutPool});
    out.push_back({"Title credits", blockBytes({t.title.begin(), t.title.end()}), kTitlePoolEnd - kTitlePool});
    out.push_back({"Game over", static_cast<int>(t.gameOver.bytes()), kGameOverEnd - kGameOver});
    out.push_back({"Continue", static_cast<int>(t.continues.bytes()), kContinueEnd - kContinue});
    out.push_back({"Staff message", static_cast<int>(t.staffMessage.bytes()), kStaffEnd - kStaff});
    out.push_back({"Big picture texts", blockBytes(t.bigText), kBigPoolEnd - kBigPool});
    out.push_back({"Ending credits", static_cast<int>(encodeCredits(t.credits).size()), kCreditsEnd - kCredits});
    out.push_back({"The end screen", static_cast<int>(t.endScreen.bytes()), kEndScreenEnd - kEndScreen});
    return out;
}

GameTexts readTexts(const Rom& rom) {
    GameTexts t;
    if (rom.bytes().size() < Rom::kHeaderSize + 4 * Rom::kBankSize || !codeLooksOriginal(rom)) return t;
    std::vector<TextBlock> blocks;
    std::vector<int> of;

    // Cut-scenes: one text each.
    if (!readPool(rom, kBank1, kCutTextLo, kCutTextHi, 1, kCutsceneTexts, kCutPool, kCutPoolEnd, Attr::Cutscene, blocks, of) ||
        blocks.size() != kCutsceneTexts)
        return {};
    for (int i = 0; i < kCutsceneTexts; ++i) {
        t.cutscene[static_cast<std::size_t>(i)] = blocks[static_cast<std::size_t>(of[static_cast<std::size_t>(i)])];
        t.cutsceneOrder[static_cast<std::size_t>(of[static_cast<std::size_t>(i)])] = i;
    }
    auto addCutPal = [&](u16 kept, u16 a) {
        std::array<u8, 32> p{};
        for (int k = 0; k < 32; ++k) p[static_cast<std::size_t>(k)] = rom.read(kBank1, static_cast<u16>(a + k));
        t.cutscenePalAddr.push_back(kept);
        t.cutscenePals.push_back(p);
    };
    // The original ones first, also when no entry uses one now: a portrait can be chosen again.
    for (int p : {kPrincessOpening, kShadaxPortrait, kMorbiusPortrait, kPrincessEnding})
        addCutPal(kPortraitData[p].pal, addrOf(kBank1, kPortraitData[p].pal));
    for (int i = 0; i < kCutsceneTexts; ++i) {
        const u16 a = pointer(rom, kBank1, kCutPalLo, kCutPalHi, i + 1);
        if (a < 0x8000 || a > 0xFFFF - 32) return {};
        const u16 kept = originalOf(kBank1, a);  // kept as the original game's address (layout.hpp)
        auto it = std::find(t.cutscenePalAddr.begin(), t.cutscenePalAddr.end(), kept);
        if (it == t.cutscenePalAddr.end()) {
            addCutPal(kept, a);
            it = t.cutscenePalAddr.end() - 1;
        }
        t.cutscenePalOf[static_cast<std::size_t>(i)] = static_cast<int>(it - t.cutscenePalAddr.begin());
    }

    t.cutsceneScenesOk = sceneCodeLooksOriginal(rom);
    if (t.cutsceneScenesOk) {
        for (int i = 0; i < kCutsceneTexts; ++i) {
            const u16 chr = originalOf(kBank1, pointer(rom, kBank1, kCutChrLo, kCutChrHi, i + 1));
            const u16 data = originalOf(kBank1, pointer(rom, kBank1, kCutDataLo, kCutDataHi, i + 1));
            int& p = t.cutscenePortrait[static_cast<std::size_t>(i)];
            p = -1;
            for (int k = 0; k < kPortraits; ++k)
                if (kPortraitData[k].chr == chr && kPortraitData[k].data == data) p = k;
            t.cutsceneTime[static_cast<std::size_t>(i)] = rom.read(kBank0, static_cast<u16>(kCutTime + i + 1));
        }
        readOpening(rom, t.openingCutscenes);
        for (std::size_t i = 0; i < t.endingCutscenes.size(); ++i)
            t.endingCutscenes[i] = screenCall(rom, static_cast<u16>(kEndingLoads[i] + 2)) == 1
                                       ? rom.read(kBank0, static_cast<u16>(addrOfVerified(kBank0, kEndingLoads[i]) + 1)) - 1
                                       : -1;
    }
    t.titlePicturePalOk = pointer(rom, kBank1, kCutPalLo, kCutPalHi, 0) == addrOf(kBank1, kTitlePicturePal);
    if (t.titlePicturePalOk)
        for (int k = 0; k < 32; ++k) t.titlePicturePal[static_cast<std::size_t>(k)] = rom.read(kBank1, static_cast<u16>(addrOf(kBank1, kTitlePicturePal) + k));
    t.staffPalOk = staffColoursLookOriginal(rom);
    if (t.staffPalOk)
        for (std::size_t i = 0; i < 3; ++i) t.staffPal[i] = rom.read(kBank0, static_cast<u16>(addrOfVerified(kBank0, kStaffColours) + 1 + 5 * i));

    // Title credits: entries 0 and 1 are page 2, entry 2 page 1 (entry 3 points at code).
    if (!readPool(rom, kBank2, kTitleLo, kTitleHi, 0, 3, kTitlePool, kTitlePoolEnd, Attr::Bytes64, blocks, of) || blocks.size() != 2 ||
        of[0] != of[1] || of[1] == of[2])
        return {};
    t.title[0] = blocks[static_cast<std::size_t>(of[2])];
    t.title[1] = blocks[static_cast<std::size_t>(of[1])];
    for (int i = 0; i < 16; ++i) t.titlePal[static_cast<std::size_t>(i)] = rom.read(kBank0, static_cast<u16>(kTitlePal + i));

    if (!readFixed(rom, kBank2, kGameOver, kGameOverEnd, t.gameOver) || !readFixed(rom, kBank2, kContinue, kContinueEnd, t.continues) ||
        !readFixed(rom, kBank2, kStaff, kStaffEnd, t.staffMessage) || !readFixed(rom, kBank1, kEndScreen, kEndScreenEnd, t.endScreen))
        return {};

    // Ending credits.
    for (u16 a = kCredits;;) {
        if (a >= kCreditsEnd) return {};
        const u8 b = rom.read(kBank1, a);
        if (b == 0xFF) break;
        if (b == 0xFE) {
            t.credits.emplace_back();
            ++a;
            continue;
        }
        if (a + kCreditsLineWidth > kCreditsEnd) return {};
        std::vector<u8> l;
        for (int i = 0; i < kCreditsLineWidth; ++i) l.push_back(rom.read(kBank1, static_cast<u16>(a + i)));
        while (!l.empty() && l.back() == 0) l.pop_back();  // trailing spaces
        if (l.empty()) l.push_back(0);                      // (a line of spaces is not a blank line)
        t.credits.push_back(std::move(l));
        a = static_cast<u16>(a + kCreditsLineWidth);
    }
    for (int i = 0; i < 16; ++i) t.endPal[static_cast<std::size_t>(i)] = rom.read(kBank0, static_cast<u16>(kEndPal + i));

    // Big picture.
    if (!readPool(rom, kBank2, kBigTextLo, kBigTextHi, 0, kBigPictureItems, kBigPool, kBigPoolEnd, Attr::Cutscene, blocks, of, true)) return {};
    t.bigText = blocks;
    for (int i = 0; i < kBigPictureItems; ++i) t.bigTextOf[static_cast<std::size_t>(i)] = of[static_cast<std::size_t>(i)];
    for (const auto& b : t.bigText)
        if (b.tail != std::vector<u8>{0xFF}) return {};
    auto addPal = [&](u16 kept, u16 a) {
        std::array<u8, 41> p{};
        for (int k = 0; k < 41; ++k) p[static_cast<std::size_t>(k)] = rom.read(kBank2, static_cast<u16>(a + k));
        t.bigPalAddr.push_back(kept);
        t.bigPals.push_back(p);
    };
    // The original ones first, also when no item uses one now: hat & credit, boots, key, staff, yellow, blue, green, purple.
    for (int kept : {0xAA61, 0xAA0F, 0xA9E6, 0xAA38, 0xA96B, 0xA9BD, 0xA942, 0xA994})
        addPal(static_cast<u16>(kept), addrOf(kBank2, static_cast<u16>(kept)));
    for (int i = 0; i < kBigPictureItems; ++i) {
        const u16 a = pointer(rom, kBank2, kBigPalLo, kBigPalHi, i);
        if (a < 0x8000 || a > 0xFFFF - 41) return {};
        const u16 kept = originalOf(kBank2, a);
        auto it = std::find(t.bigPalAddr.begin(), t.bigPalAddr.end(), kept);
        if (it == t.bigPalAddr.end()) {
            addPal(kept, a);
            it = t.bigPalAddr.end() - 1;
        }
        t.bigPalOf[static_cast<std::size_t>(i)] = static_cast<int>(it - t.bigPalAddr.begin());
    }

    for (int i = 0; i < kHiddenMessageSize; ++i) t.hidden[static_cast<std::size_t>(i)] = rom.read(kBank2, static_cast<u16>(kHidden + i));
    t.loaded = true;
    return t;
}

bool textsConsistent(const GameTexts& t) {
    auto inRange = [](const auto& of, std::size_t n) {
        return std::all_of(of.begin(), of.end(), [&](int i) { return i >= 0 && static_cast<std::size_t>(i) < n; });
    };
    std::array<int, kCutsceneTexts> order = t.cutsceneOrder;
    std::sort(order.begin(), order.end());
    for (int i = 0; i < kCutsceneTexts; ++i)
        if (order[static_cast<std::size_t>(i)] != i) return false;
    if (t.cutsceneScenesOk) {
        for (int e : t.endingCutscenes)
            if (e < -1 || e >= kCutsceneTexts) return false;
        for (int n : t.openingCutscenes)
            if (n < 0 || n > kCutsceneTexts) return false;
        if (t.openingTotal() > kCutsceneTexts) return false;
        for (int p : t.cutscenePortrait)
            if (p < -1 || p >= kPortraits) return false;
    }
    return t.cutscenePals.size() == t.cutscenePalAddr.size() && t.bigPals.size() == t.bigPalAddr.size() &&
           inRange(t.cutscenePalOf, t.cutscenePals.size()) && inRange(t.bigTextOf, t.bigText.size()) && inRange(t.bigPalOf, t.bigPals.size());
}

bool writeTexts(Rom& rom, const GameTexts& t, std::string* error) {
    if (!t.loaded) return true;
    if (!textsConsistent(t)) {
        if (error) *error = "the text tables are inconsistent";
        return false;
    }
    for (const auto& s : textSpace(t))
        if (s.used > s.capacity) {
            if (error) *error = std::string(s.what) + " need " + std::to_string(s.used) + " bytes but only " + std::to_string(s.capacity) + " are available";
            return false;
        }
    Rom out = rom;
    {
        std::vector<const TextBlock*> v;
        for (int i : t.cutsceneOrder) v.push_back(&t.cutscene[static_cast<std::size_t>(i)]);
        const auto at = packPool(out, kBank1, kCutPool, kCutPoolEnd, v, false);
        if (!at) return false;
        std::vector<u16> ptrs(kCutsceneTexts);
        for (std::size_t k = 0; k < v.size(); ++k) ptrs[static_cast<std::size_t>(t.cutsceneOrder[k])] = (*at)[k];
        writePointers(out, kBank1, kCutTextLo, kCutTextHi, 1, ptrs);
    }
    if (t.cutsceneScenesOk) {
        if (!sceneCodeLooksOriginal(out)) {
            if (error) *error = "the cut-scene code differs from the original game";
            return false;
        }
        auto put = [&](u16 lowTable, u16 highTable, int i, u16 value) {
            out.write(kBank1, static_cast<u16>(lowTable + i + 1), lo(value));
            out.write(kBank1, static_cast<u16>(highTable + i + 1), hi(value));
        };
        for (int i = 0; i < kCutsceneTexts; ++i) {
            const auto k = static_cast<std::size_t>(i);
            put(kCutPalLo, kCutPalHi, i, addrOf(kBank1, t.cutscenePalAddr[static_cast<std::size_t>(t.cutscenePalOf[k])]));
            if (const int p = t.cutscenePortrait[k]; p >= 0) {
                put(kCutChrLo, kCutChrHi, i, addrOf(kBank1, kPortraitData[p].chr));
                put(kCutDataLo, kCutDataHi, i, addrOf(kBank1, kPortraitData[p].data));
            }
            out.write(kBank0, static_cast<u16>(kCutTime + i + 1), t.cutsceneTime[k]);
        }
        int first = 1;
        for (std::size_t k = 0; k < 2; ++k) {
            // The loops run at least once: without screens, once around a call that does nothing.
            const OpeningLoop& l = kOpeningLoops[k];
            const int n = t.openingCutscenes[k];
            out.write(kBank0, static_cast<u16>(addrOfVerified(kBank0, l.load) + 1), static_cast<u8>(first));
            out.write(kBank0, static_cast<u16>(addrOfVerified(kBank0, l.compare) + 1), static_cast<u8>(first + std::max(n, 1)));
            setScreenCall(out, l.call, n > 0);
            first += n;
        }
        for (std::size_t i = 0; i < t.endingCutscenes.size(); ++i) {
            const int e = t.endingCutscenes[i];
            if (e >= 0) out.write(kBank0, static_cast<u16>(addrOfVerified(kBank0, kEndingLoads[i]) + 1), static_cast<u8>(e + 1));
            setScreenCall(out, static_cast<u16>(kEndingLoads[i] + 2), e >= 0);
        }
    }
    if (t.titlePicturePalOk)
        for (int k = 0; k < 32; ++k) out.write(kBank1, static_cast<u16>(addrOf(kBank1, kTitlePicturePal) + k), t.titlePicturePal[static_cast<std::size_t>(k)]);
    if (t.staffPalOk) {
        if (!staffColoursLookOriginal(out)) {
            if (error) *error = "the staff message's code differs from the original game";
            return false;
        }
        for (std::size_t i = 0; i < 3; ++i) out.write(kBank0, static_cast<u16>(addrOfVerified(kBank0, kStaffColours) + 1 + 5 * i), t.staffPal[i]);
    }
    for (std::size_t i = 0; i < t.cutscenePals.size(); ++i)
        for (int k = 0; k < 32; ++k) out.write(kBank1, static_cast<u16>(addrOf(kBank1, t.cutscenePalAddr[i]) + k), t.cutscenePals[i][static_cast<std::size_t>(k)]);
    {
        // Page 2 then page 1, at the end of the space: page 2's attribute table runs on into page 1 and
        // page 1's into the code after it, as in the original.
        const auto at = packPool(out, kBank2, kTitlePool, kTitlePoolEnd, {&t.title[1], &t.title[0]}, true);
        if (!at) return false;
        writePointers(out, kBank2, kTitleLo, kTitleHi, 0, {(*at)[0], (*at)[0], (*at)[1]});
    }
    for (int i = 0; i < 16; ++i) out.write(kBank0, static_cast<u16>(kTitlePal + i), t.titlePal[static_cast<std::size_t>(i)]);
    if (!writeFixed(out, kBank2, kGameOver, kGameOverEnd, t.gameOver) || !writeFixed(out, kBank2, kContinue, kContinueEnd, t.continues) ||
        !writeFixed(out, kBank2, kStaff, kStaffEnd, t.staffMessage) || !writeFixed(out, kBank1, kEndScreen, kEndScreenEnd, t.endScreen))
        return false;
    {
        const auto c = encodeCredits(t.credits);
        for (u16 a = kCredits; a < kCreditsEnd; ++a)
            out.write(kBank1, a, a - kCredits < static_cast<int>(c.size()) ? c[static_cast<std::size_t>(a - kCredits)] : 0xFF);
    }
    for (int i = 0; i < 16; ++i) out.write(kBank0, static_cast<u16>(kEndPal + i), t.endPal[static_cast<std::size_t>(i)]);
    {
        std::vector<const TextBlock*> v;
        for (const auto& b : t.bigText) v.push_back(&b);
        const auto at = packPool(out, kBank2, kBigPool, kBigPoolEnd, v, false);
        if (!at) return false;
        std::vector<u16> ptrs;
        for (int i : t.bigTextOf) ptrs.push_back((*at)[static_cast<std::size_t>(i)]);
        writePointers(out, kBank2, kBigTextLo, kBigTextHi, 0, ptrs);
    }
    {
        std::vector<u16> ptrs;
        for (int p : t.bigPalOf) ptrs.push_back(addrOf(kBank2, t.bigPalAddr[static_cast<std::size_t>(p)]));
        writePointers(out, kBank2, kBigPalLo, kBigPalHi, 0, ptrs);
    }
    for (std::size_t i = 0; i < t.bigPals.size(); ++i)
        for (int k = 0; k < 41; ++k) out.write(kBank2, static_cast<u16>(addrOf(kBank2, t.bigPalAddr[i]) + k), t.bigPals[i][static_cast<std::size_t>(k)]);
    for (int i = 0; i < kHiddenMessageSize; ++i) out.write(kBank2, static_cast<u16>(kHidden + i), t.hidden[static_cast<std::size_t>(i)]);
    rom = std::move(out);
    return true;
}

// --- Characters -----------------------------------------------------------------------------------

namespace {
const char* charOf(u8 v) {
    static const char* const kDigits[] = {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9"};
    static char letters[52][2];
    static bool init = false;
    if (!init) {
        for (int i = 0; i < 26; ++i) letters[i][0] = static_cast<char>('a' + i), letters[26 + i][0] = static_cast<char>('A' + i);
        init = true;
    }
    if (v == 0x00) return " ";
    if (v <= 0x0A) return kDigits[v - 1];
    if (v <= 0x24) return letters[v - 0x0B];
    if (v <= 0x3E) return letters[26 + v - 0x25];
    switch (v) {
        case 0x3F: return "\xC2\xA9";  // ©
        case 0x40: return ".";
        case 0x41: return "!";
        case 0x44: return "?";
        case 0x45: return ",";
        default: return nullptr;
    }
}
u8 quoteAt(const std::vector<u8>& before) { return before.empty() || before.back() == 0x00 ? 0x42 : 0x43; }
}  // namespace

std::string decodeText(const std::vector<u8>& chars) {
    std::string s;
    std::vector<u8> before;
    for (u8 v : chars) {
        char buf[8];
        if ((v == 0x42 || v == 0x43) && quoteAt(before) == v) s += '"';
        else if (const char* c = charOf(v); c && v != 0x42 && v != 0x43) s += c;
        else {
            std::snprintf(buf, sizeof buf, "[%02X]", v);
            s += buf;
        }
        before.push_back(v);
    }
    return s;
}

std::optional<std::vector<u8>> encodeText(const std::string& text, std::string* bad) {
    std::vector<u8> out;
    auto hex = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
    for (std::size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c == '[') {
            if (i + 3 < text.size() + 0 && hex(text[i + 1]) >= 0 && hex(text[i + 2]) >= 0 && text[i + 3] == ']') {
                const int v = hex(text[i + 1]) * 16 + hex(text[i + 2]);
                if (v < 0xFD) {
                    out.push_back(static_cast<u8>(v));
                    i += 4;
                    continue;
                }
            }
            if (bad) *bad = "[ (write a character code as [XX], $00-$FC)";
            return std::nullopt;
        }
        if (c == '"') {
            out.push_back(quoteAt(out));
            ++i;
            continue;
        }
        if (c == 0xC2 && i + 1 < text.size() && static_cast<unsigned char>(text[i + 1]) == 0xA9) {
            out.push_back(0x3F);
            i += 2;
            continue;
        }
        if (c == 0xE2 && i + 2 < text.size() && static_cast<unsigned char>(text[i + 1]) == 0x80 &&
            (static_cast<unsigned char>(text[i + 2]) == 0x9C || static_cast<unsigned char>(text[i + 2]) == 0x9D)) {
            out.push_back(static_cast<unsigned char>(text[i + 2]) == 0x9C ? 0x42 : 0x43);
            i += 3;
            continue;
        }
        int v = -1;
        if (c == ' ') v = 0x00;
        else if (c >= '0' && c <= '9') v = 0x01 + (c - '0');
        else if (c >= 'a' && c <= 'z') v = 0x0B + (c - 'a');
        else if (c >= 'A' && c <= 'Z') v = 0x25 + (c - 'A');
        else if (c == '.') v = 0x40;
        else if (c == '!') v = 0x41;
        else if (c == '?') v = 0x44;
        else if (c == ',') v = 0x45;
        if (v < 0) {
            if (bad) {
                std::size_t n = 1;
                if (c >= 0xC0) n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2;
                *bad = text.substr(i, n);
            }
            return std::nullopt;
        }
        out.push_back(static_cast<u8>(v));
        ++i;
    }
    return out;
}

bool textCharAllowed(unsigned c) {
    if (c >= 'a' && c <= 'z') return true;
    if (c >= 'A' && c <= 'Z') return true;
    if (c >= '0' && c <= '9') return true;
    switch (c) {
        case ' ': case '.': case '!': case '?': case ',': case '"': case '[': case ']': case 0xA9: case 0x201C: case 0x201D: return true;
        default: return false;
    }
}

bool textGlyph(const Rom& rom, int v, bool endScreen, std::array<u8, 64>& px) {
    std::size_t at;
    if (v >= 0 && v < (kFontEnd - kFont) / 16) at = rom.offset(kBank2, static_cast<u16>(kFont + v * 16));
    else if (endScreen && v >= 0x48 && v <= 0x5E) at = rom.offset(kBank1, static_cast<u16>(kEndFont + (v - 0x48) * 16));
    else return false;
    const auto& b = rom.bytes();
    if (at + 16 > b.size()) return false;
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x) {
            const int bit = 7 - x;
            px[static_cast<std::size_t>(y * 8 + x)] =
                static_cast<u8>(((b[at + static_cast<std::size_t>(y)] >> bit) & 1) | (((b[at + 8 + static_cast<std::size_t>(y)] >> bit) & 1) << 1));
        }
    return true;
}

}  // namespace sol
