#include "core/extras.hpp"

#include <algorithm>
#include <initializer_list>
#include <utility>

#include "core/layout.hpp"

namespace sol {

namespace {

constexpr int kBank0 = 0, kBank2 = 2;

// Addresses in the original game; RomAddr gives where they are now (core/layout.hpp).
// bank 0 operands
constexpr RomAddr kStartPotions{0, 0x8D1B}, kContinuePotions{0, 0x814C}, kStartLives{0, 0x8D46}, kContinueLives{0, 0x812B};
// bank 0 palettes
constexpr RomAddr kPlayerPal{0, 0xB7D9}, kPausePal{0, 0xB7F9}, kIntroPal{0, 0x86D5}, kPresentsPal{0, 0xBC30},
    kPresentsPalAfter{0, 0xBC50};
// bank 2: presents screen (sub_8404_draw_tilemap tables, entries $49 and $4A)
constexpr RomAddr kMapPpuLo{2, 0x8452}, kMapPpuHi{2, 0x849D}, kMapLo{2, 0x84E8}, kMapHi{2, 0x8533}, kMapWidth{2, 0x857E},
    kMapRows{2, 0x85C9}, kMapAdd{2, 0x8614};
constexpr RomAddr kDrawTilemap{2, 0x8404};
constexpr int kLogoEntry = 0x49, kPresentsEntry = 0x4A;
constexpr RomAddr kPresentsChr{2, 0xB058};
constexpr RomAddr kSpriteY{2, 0xB026}, kSpriteTile{2, 0xB02B}, kSpriteX{2, 0xB035};  // LDA # operands
// bank 2: completion rate. The points for 100% are the divisor of two divisions (whole percents, then decimals).
constexpr RomAddr kItemPoints{2, 0x816E};  // ADC #
constexpr RomAddr kFullLo[2] = {{2, 0x820C}, {2, 0x823F}}, kFullHi[2] = {{2, 0x8210}, {2, 0x8243}};  // LDA #
// bank 2: cheat
constexpr RomAddr kCheatLength{2, 0xBC1B}, kCheatLives{2, 0xBC1F}, kCheatPotions{2, 0xBC24}, kCheatTable{2, 0xBC3F};
constexpr int kCheatMax = 64;  // $BC3F-$BC7E: the table and unused $FF bytes after it

// The bytes at `originalPc` (an address in the original game) are `bytes`.
bool is(const Rom& rom, int bank, u16 originalPc, std::initializer_list<u8> bytes) {
    u16 pc = addrOfVerified(bank, originalPc);
    for (u8 b : bytes)
        if (rom.read(bank, pc++) != b) return false;
    return true;
}

bool valuesCode(const Rom& rom) {
    return is(rom, kBank0, 0x8D1A, {0xA9}) && is(rom, kBank0, 0x8D1C, {0xA2, 0x03, 0x9D, 0x84, 0x07}) &&
           is(rom, kBank0, 0x814B, {0x69}) && is(rom, kBank0, 0x814D, {0xC9, 0x05}) &&
           is(rom, kBank0, 0x8D45, {0xA9}) && is(rom, kBank0, 0x8D47, {0x8D, 0x89, 0x07}) &&
           is(rom, kBank0, 0x812A, {0xA9}) && is(rom, kBank0, 0x812C, {0x8D, 0x89, 0x07});
}
bool palettesCode(const Rom& rom) {
    return is(rom, kBank0, 0xBC0F, {0xBD, lo(kPlayerPal), hi(kPlayerPal)}) && is(rom, kBank0, 0x8CC4, {0xBD, lo(kPausePal), hi(kPausePal)}) &&
           is(rom, kBank0, 0x8459, {0xA2, lo(kIntroPal), 0xA0, hi(kIntroPal)}) &&
           is(rom, kBank0, 0x85D9, {0xA2, lo(kIntroPal), 0xA0, hi(kIntroPal)});
}
bool presentsCode(const Rom& rom) {
    return is(rom, kBank2, 0xB008, {0xA9, lo(kPresentsChr), 0x85, 0x22, 0xA9, hi(kPresentsChr)}) &&
           is(rom, kBank2, 0xB01B, {0xA2, 0x49, 0x20, lo(kDrawTilemap), hi(kDrawTilemap)}) &&
           is(rom, kBank2, 0xB020, {0xA2, 0x4A, 0x20, lo(kDrawTilemap), hi(kDrawTilemap)}) &&
           is(rom, kBank2, 0x8404, {0xBD, lo(kMapPpuLo), hi(kMapPpuLo)}) &&
           is(rom, kBank2, 0xB025, {0xA9}) && is(rom, kBank2, 0xB027, {0x8D, 0x00, 0x02, 0xA9}) &&
           is(rom, kBank2, 0xB02C, {0x8D, 0x01, 0x02}) && is(rom, kBank2, 0xB034, {0xA9}) && is(rom, kBank2, 0xB036, {0x8D, 0x03, 0x02}) &&
           is(rom, kBank0, 0xBCD3, {0xA2, lo(kPresentsPal), 0xA0, hi(kPresentsPal)}) &&
           is(rom, kBank0, 0xBCE2, {0xA2, lo(kPresentsPalAfter), 0xA0, hi(kPresentsPalAfter)});
}
bool completionCode(const Rom& rom) {
    return is(rom, kBank2, 0x8136, {0xE6, 0x11}) && is(rom, kBank2, 0x816A, {0xA5, 0x11, 0x18, 0x69}) &&
           is(rom, kBank2, 0x816F, {0x85, 0x11, 0x90, 0x02, 0xE6, 0x12}) &&
           is(rom, kBank2, 0x81F8, {0xA9, 0x64, 0x85, 0x0D, 0xA9, 0x00, 0x85, 0x0E}) &&
           is(rom, kBank2, 0x820B, {0xA9}) && is(rom, kBank2, 0x820D, {0x85, 0x11, 0xA9}) && is(rom, kBank2, 0x8211, {0x85, 0x12, 0x20}) &&
           is(rom, kBank2, 0x822B, {0xA9, 0x64, 0x85, 0x0D, 0xA9, 0x00, 0x85, 0x0E}) &&
           is(rom, kBank2, 0x823E, {0xA9}) && is(rom, kBank2, 0x8240, {0x85, 0x11, 0xA9}) && is(rom, kBank2, 0x8244, {0x85, 0x12, 0x20});
}
bool cheatCode(const Rom& rom) {
    return is(rom, kBank2, 0xBBFF, {0xBD, lo(kCheatTable), hi(kCheatTable)}) && is(rom, kBank2, 0xBC0F, {0xBD, lo(kCheatTable), hi(kCheatTable)}) &&
           is(rom, kBank2, 0xBC1A, {0xC9}) && is(rom, kBank2, 0xBC1E, {0xA9}) && is(rom, kBank2, 0xBC20, {0x8D, 0x89, 0x07}) &&
           is(rom, kBank2, 0xBC23, {0xA9}) && is(rom, kBank2, 0xBC25, {0x8D, 0x84, 0x07});
}

std::array<u8, 32> read32(const Rom& rom, int bank, u16 a) {
    std::array<u8, 32> p{};
    for (std::size_t i = 0; i < p.size(); ++i) p[i] = rom.read(bank, static_cast<u16>(a + i));
    return p;
}
void write32(Rom& rom, int bank, u16 a, const std::array<u8, 32>& p) {
    for (std::size_t i = 0; i < p.size(); ++i) rom.write(bank, static_cast<u16>(a + i), p[i]);
}

u16 mapData(const Rom& rom, int e) {
    return static_cast<u16>(rom.read(kBank2, static_cast<u16>(kMapLo + e)) | rom.read(kBank2, static_cast<u16>(kMapHi + e)) << 8);
}

bool readMap(const Rom& rom, int e, PresentsMap& m) {
    m.ppu = static_cast<u16>(rom.read(kBank2, static_cast<u16>(kMapPpuLo + e)) | rom.read(kBank2, static_cast<u16>(kMapPpuHi + e)) << 8);
    m.width = rom.read(kBank2, static_cast<u16>(kMapWidth + e));
    m.rows = rom.read(kBank2, static_cast<u16>(kMapRows + e));
    const u16 a = mapData(rom, e);
    if (rom.read(kBank2, static_cast<u16>(kMapAdd + e)) != 0 || m.width < 1 || m.width > 32 || m.rows < 1 || m.rows > 30 ||
        a < 0x8000 || a + m.width * m.rows > 0x10000)
        return false;
    m.tiles.clear();
    for (int i = 0; i < m.width * m.rows; ++i) m.tiles.push_back(rom.read(kBank2, static_cast<u16>(a + i)));
    return true;
}

}  // namespace

GameExtras readExtras(const Rom& rom) {
    GameExtras e;
    if (valuesCode(rom)) {
        e.valuesOk = true;
        e.startPotions = rom.read(kBank0, kStartPotions);
        e.continuePotions = rom.read(kBank0, kContinuePotions);
        e.startLives = rom.read(kBank0, kStartLives);
        e.continueLives = rom.read(kBank0, kContinueLives);
    }
    if (palettesCode(rom)) {
        e.palettesOk = true;
        e.playerPal = read32(rom, kBank0, kPlayerPal);
        e.pausePal = read32(rom, kBank0, kPausePal);
        e.introPal = read32(rom, kBank0, kIntroPal);
    }
    if (presentsCode(rom) && readMap(rom, kLogoEntry, e.logo) && readMap(rom, kPresentsEntry, e.presents)) {
        e.presentsOk = true;
        e.presentsPal = read32(rom, kBank0, kPresentsPal);
        e.presentsPalAfter = read32(rom, kBank0, kPresentsPalAfter);
        e.spriteX = rom.read(kBank2, kSpriteX);
        e.spriteY = rom.read(kBank2, kSpriteY);
        e.spriteTile = rom.read(kBank2, kSpriteTile);
    }
    if (completionCode(rom)) {
        auto full = [&](int k) { return static_cast<u16>(rom.read(kBank2, kFullLo[k]) | rom.read(kBank2, kFullHi[k]) << 8); };
        if (full(0) == full(1) && full(0) != 0) {
            e.completionOk = true;
            e.itemPoints = rom.read(kBank2, kItemPoints);
            e.fullPoints = full(0);
        }
    }
    if (cheatCode(rom)) {
        const int len = rom.read(kBank2, kCheatLength);
        int cap = std::max(32, len);
        while (cap < kCheatMax && rom.read(kBank2, static_cast<u16>(kCheatTable + cap)) == 0xFF) ++cap;
        bool ok = len >= 1 && len <= cap && cap <= kCheatMax;
        for (int i = 0; ok && i < len; ++i) {
            const u8 v = rom.read(kBank2, static_cast<u16>(kCheatTable + i));
            if (v > 1) ok = false;
            e.cheatSequence.push_back(v);
        }
        if (ok) {
            e.cheatOk = true;
            e.cheatCapacity = cap;
            e.cheatLives = rom.read(kBank2, kCheatLives);
            e.cheatPotions = rom.read(kBank2, kCheatPotions);
        } else {
            e.cheatSequence.clear();
        }
    }
    return e;
}

bool writeExtras(Rom& rom, const GameExtras& e, std::string* error) {
    auto fail = [&](const std::string& m) {
        if (error) *error = m;
        return false;
    };
    if (e.valuesOk) {
        if (e.startPotions > kPotionMax || e.continuePotions > kPotionMax) return fail("potions: at most 4");
        if (e.startLives < 1 || e.continueLives < 1) return fail("lives: at least 1");
    }
    if (e.cheatOk) {
        const auto n = e.cheatSequence.size();
        if (n < 1 || n > static_cast<std::size_t>(e.cheatCapacity) || e.cheatCapacity > kCheatMax)
            return fail("cheat: the sequence needs 1 to " + std::to_string(e.cheatCapacity) + " presses");
        for (u8 v : e.cheatSequence)
            if (v > 1) return fail("cheat: presses are B (0) or Start (1)");
        if (e.cheatPotions > kPotionMax) return fail("cheat potions: at most 4");
        if (e.cheatLives < 1) return fail("cheat lives: at least 1");
    }
    if (e.completionOk && e.fullPoints < 1) return fail("completion rate: 100% needs at least 1 point");
    const GameExtras now = readExtras(rom);
    if (e.presentsOk) {
        // Where the tilemaps go comes from the ROM (a JSON import only carries the tiles).
        if (!now.presentsOk || now.logo.tiles.size() != e.logo.tiles.size() || now.presents.tiles.size() != e.presents.tiles.size())
            return fail("presents screen: the ROM's tilemaps differ in size");
    }
    if ((e.valuesOk && !now.valuesOk) || (e.palettesOk && !now.palettesOk) || (e.cheatOk && !now.cheatOk) ||
        (e.completionOk && !now.completionOk))
        return fail("extras: this ROM's code differs from the original");

    if (e.valuesOk) {
        rom.write(kBank0, kStartPotions, e.startPotions);
        rom.write(kBank0, kContinuePotions, e.continuePotions);
        rom.write(kBank0, kStartLives, e.startLives);
        rom.write(kBank0, kContinueLives, e.continueLives);
    }
    if (e.palettesOk) {
        write32(rom, kBank0, kPlayerPal, e.playerPal);
        write32(rom, kBank0, kPausePal, e.pausePal);
        write32(rom, kBank0, kIntroPal, e.introPal);
    }
    if (e.presentsOk) {
        for (auto [ent, m] : {std::pair{kLogoEntry, &e.logo}, std::pair{kPresentsEntry, &e.presents}}) {
            const u16 a = mapData(rom, ent);
            for (std::size_t i = 0; i < m->tiles.size(); ++i) rom.write(kBank2, static_cast<u16>(a + i), m->tiles[i]);
        }
        write32(rom, kBank0, kPresentsPal, e.presentsPal);
        write32(rom, kBank0, kPresentsPalAfter, e.presentsPalAfter);
        rom.write(kBank2, kSpriteX, e.spriteX);
        rom.write(kBank2, kSpriteY, e.spriteY);
        rom.write(kBank2, kSpriteTile, e.spriteTile);
    }
    if (e.completionOk) {
        rom.write(kBank2, kItemPoints, e.itemPoints);
        for (int k = 0; k < 2; ++k) {
            rom.write(kBank2, kFullLo[k], lo(e.fullPoints));
            rom.write(kBank2, kFullHi[k], hi(e.fullPoints));
        }
    }
    if (e.cheatOk) {
        rom.write(kBank2, kCheatLength, static_cast<u8>(e.cheatSequence.size()));
        rom.write(kBank2, kCheatLives, e.cheatLives);
        rom.write(kBank2, kCheatPotions, e.cheatPotions);
        for (int i = 0; i < e.cheatCapacity; ++i)
            rom.write(kBank2, static_cast<u16>(kCheatTable + i),
                      static_cast<std::size_t>(i) < e.cheatSequence.size() ? e.cheatSequence[static_cast<std::size_t>(i)] : 0xFF);
    }
    return true;
}

bool presentsGlyph(const Rom& rom, int t, std::array<u8, 64>& px) {
    if (t < 0 || t >= kPresentsTiles) return false;
    const u16 a = static_cast<u16>(kPresentsChr + t * 16);
    for (int y = 0; y < 8; ++y) {
        const u8 lo = rom.read(kBank2, static_cast<u16>(a + y)), hi = rom.read(kBank2, static_cast<u16>(a + 8 + y));
        for (int x = 0; x < 8; ++x)
            px[static_cast<std::size_t>(y * 8 + x)] = static_cast<u8>(((lo >> (7 - x)) & 1) | (((hi >> (7 - x)) & 1) << 1));
    }
    return true;
}

std::string cheatText(const std::vector<u8>& seq) {
    std::string s;
    for (std::size_t i = 0; i < seq.size(); ++i) {
        if (i && i % 3 == 0) s += ' ';
        s += seq[i] ? 'S' : 'B';
    }
    return s;
}

bool parseCheat(const std::string& text, std::vector<u8>& seq) {
    std::vector<u8> out;
    for (char c : text) {
        if (c == ' ') continue;
        if (c == 'B' || c == 'b') out.push_back(0);
        else if (c == 'S' || c == 's') out.push_back(1);
        else return false;
    }
    seq = std::move(out);
    return true;
}

}  // namespace sol
