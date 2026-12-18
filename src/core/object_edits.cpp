#include "core/object_edits.hpp"

#include <algorithm>
#include <initializer_list>

#include "core/layout.hpp"
#include "core/original_defaults.hpp"
#include "core/patches.hpp"

namespace sol {

const std::array<u8, kMoverCount> kMoverIds = {0x14, 0x15, 0x17, 0x18, 0x19, 0x08, 0x16, 0x24};

namespace {

constexpr int kBank0 = 0, kBank1 = 1, kBank2 = 2;

// Addresses in the original game; RomAddr gives where they are now (core/layout.hpp).
// The movers' handlers (LDA #top / LDY #bottom / BNE), in the order of kMoverIds; $08's is the last and falls through.
constexpr std::array<u16, kMoverCount> kMoverCode = {0xA018, 0xA01E, 0xA024, 0xA02A, 0xA030, 0xA042, 0xA03C, 0xA036};
constexpr RomAddr kHandlerHi{0, 0x9EA3}, kHandlerLo{0, 0x9EE5};  // by object ID, address - 1
constexpr RomAddr kFirstFrame{0, 0x9C62};                        // by object ID - 1
constexpr std::array<u16, kClimberLooks> kLookHandler = {0x9FE0, 0x9FE6, 0x9FEC, 0x9FDA};
constexpr std::array<u8, kClimberLooks> kLookFrame = {0x0C, 0x29, 0x31, 0x60};

constexpr RomAddr kPickupLo{0, 0x93D8}, kPickupHi{0, 0x940B};  // by ID - $C0, address - 1
constexpr RomAddr kItemFrame{0, 0x9BAD}, kBlockFrame{0, 0x9BA8};
constexpr u8 kHatFrame = 0x20, kBottleFrame1 = 0x1D, kBottleFrame2 = 0x1C;
// sub_8404_draw_tilemap's tables; the big pictures are entries $16 + ID - $C0.
constexpr RomAddr kMapPpuLo{2, 0x8452}, kMapPpuHi{2, 0x849D}, kMapLo{2, 0x84E8}, kMapHi{2, 0x8533};
constexpr int kMapFirst = 0x16;
constexpr RomAddr kHatMap{2, 0xACA8}, kPotionMap{2, 0xAD38};
constexpr u16 kHatPpu = 0x20CB, kPotionPpu = 0x20AB;

constexpr RomAddr kSpriteLo{1, 0xC040}, kSpriteHi{1, 0xC0C5};  // pictures by frame, 6 tiles each
constexpr int kSpriteFrames = 0x85;

// GameTexts::bigText in the original order ("a credit", "an extra life", boots, key, staff, green, yellow, purple,
// blue) and GameTexts::bigPalAddr, for each ItemKind.
constexpr std::size_t kBigTexts = 9;
constexpr std::array<int, kItemKinds> kTextOf = {5, 6, 7, 8, 1};
constexpr std::array<u16, kItemKinds> kPalOf = {0xA942, 0xA96B, 0xA994, 0xA9BD, 0xAA61};

bool is(const Rom& rom, int bank, u16 pc, std::initializer_list<u8> bytes) {
    for (u8 b : bytes)
        if (rom.read(bank, pc++) != b) return false;
    return true;
}

int slot(int item) { return itemId(item) - 0xC0; }

// Where an item's pickup code is. The potion labels of the disassembly are all named after $9468, so the four entries
// are counted from the magic boots' code right before them.
u16 pickupCode(ItemKind k) {
    if (k == ItemKind::Hat) return addrOfVerified(kBank0, 0x9455);
    return static_cast<u16>(addrOfVerified(kBank0, 0x9459) + 6 + 3 * static_cast<int>(k));
}

u16 pointer(const Rom& rom, int bank, u16 lo, u16 hi, int i) {
    return static_cast<u16>(rom.read(bank, static_cast<u16>(lo + i)) | rom.read(bank, static_cast<u16>(hi + i)) << 8);
}
void setPointer(Rom& rom, int bank, u16 lo, u16 hi, int i, u16 v) {
    rom.write(bank, static_cast<u16>(lo + i), static_cast<u8>(v & 0xFF));
    rom.write(bank, static_cast<u16>(hi + i), static_cast<u8>(v >> 8));
}

bool readRanges(const Rom& rom, ObjectEdits& e) {
    const u16 ai = addrOfVerified(kBank0, 0xA046);
    for (std::size_t i = 0; i < kMoverIds.size(); ++i) {
        const u16 a = addrOfVerified(kBank0, kMoverCode[i]);
        if (pointer(rom, kBank0, kHandlerLo, kHandlerHi, kMoverIds[i]) != a - 1) return false;
        if (!is(rom, kBank0, a, {0xA9}) || !is(rom, kBank0, static_cast<u16>(a + 2), {0xA0})) return false;
        // Then BNE bra_A046_up_down_ai, or that code itself.
        const u16 next = static_cast<u16>(a + 4);
        if (next != ai && !is(rom, kBank0, next, {0xD0, static_cast<u8>(ai - next - 2)})) return false;
        e.ranges[i] = {rom.read(kBank0, static_cast<u16>(a + 3)), rom.read(kBank0, static_cast<u16>(a + 1))};
    }
    return is(rom, kBank0, ai, {0x85, 0x0D, 0x84, 0x0E, 0xA9, 0x80});
}

bool readClimbers(const Rom& rom, ObjectEdits& e) {
    for (u16 h : kLookHandler)
        if (!is(rom, kBank0, addrOfVerified(kBank0, h), {0x20})) return false;  // JSR sub_xxxx_set_animation_n
    for (int i = 0; i < kClimberCount; ++i) {
        const u8 id = climberId(i);
        const u16 a = static_cast<u16>(pointer(rom, kBank0, kHandlerLo, kHandlerHi, id) + 1);
        std::size_t look = 0;
        while (look < kLookHandler.size() && addrOfVerified(kBank0, kLookHandler[look]) != a) ++look;
        if (look == kLookHandler.size()) return false;
        if (rom.read(kBank0, static_cast<u16>(kFirstFrame + id - 1)) != kLookFrame[look]) return false;
        e.climbers[static_cast<std::size_t>(i)] = static_cast<ClimberLook>(look);
    }
    return true;
}

bool readItems(const Rom& rom, ObjectEdits& e) {
    if (!is(rom, kBank0, pickupCode(ItemKind::Hat), {0xEE, 0x89, 0x07, 0x60}) ||
        !is(rom, kBank0, pickupCode(ItemKind::Green), {0xA0, 0x00, 0x2C, 0xA0, 0x01, 0x2C, 0xA0, 0x02, 0x2C, 0xA0, 0x03, 0xA9}))
        return false;
    for (int i = 0; i < kItemCount; ++i) {
        const int s = slot(i);
        const u16 a = static_cast<u16>(pointer(rom, kBank0, kPickupLo, kPickupHi, s) + 1);
        int k = 0;
        while (k < kItemKinds && pickupCode(static_cast<ItemKind>(k)) != a) ++k;
        if (k == kItemKinds) return false;
        const bool hat = static_cast<ItemKind>(k) == ItemKind::Hat;
        const u8 frame = rom.read(kBank0, static_cast<u16>(kItemFrame + s));
        if (hat ? frame != kHatFrame : frame != kBottleFrame1 && frame != kBottleFrame2) return false;
        if (pointer(rom, kBank2, kMapLo, kMapHi, kMapFirst + s) != (hat ? u16{kHatMap} : u16{kPotionMap})) return false;
        e.items[static_cast<std::size_t>(i)] = static_cast<ItemKind>(k);
    }
    return true;
}

// itemPictureTilesPatch() tells the two tile sets apart by the tilemap's page: those of hats, boots and keys are on
// pages before the potions', everything else from there on.
bool canMix(const Rom& rom) {
    if (patchState(rom, itemPictureTilesPatch()) == PatchState::Conflict) return false;
    if (hi(kPotionMap) != 0xAD || hi(kHatMap) >= 0xAD) return false;
    for (int s = 0; s <= 0x32; ++s) {
        if (itemIndex(static_cast<u8>(0xC0 + s)) >= 0) continue;
        if ((rom.read(kBank2, static_cast<u16>(kMapHi + kMapFirst + s)) >= 0xAD) != (s >= 0x15)) return false;
    }
    return true;
}

u8 bottleFrame(int item) { return item >= 16 && item < 20 ? kBottleFrame1 : kBottleFrame2; }  // $DB-$DE: the first bottle

}  // namespace

int moverIndex(u8 id) {
    const auto it = std::find(kMoverIds.begin(), kMoverIds.end(), id);
    return it == kMoverIds.end() ? -1 : static_cast<int>(it - kMoverIds.begin());
}
int itemIndex(u8 id) { return id >= 0xC0 && id <= 0xCF ? id - 0xC0 : id >= 0xDB && id <= 0xEA ? id - 0xDB + 16 : -1; }
int climberIndex(u8 id) { return id >= 0x1C && id <= 0x23 ? id - 0x1C : id >= 0x38 && id <= 0x41 ? id - 0x38 + 8 : -1; }
u8 itemId(int i) { return static_cast<u8>(i < 16 ? 0xC0 + i : 0xDB + i - 16); }
u8 climberId(int i) { return static_cast<u8>(i < 8 ? 0x1C + i : 0x38 + i - 8); }
bool isSpikeBall(u8 id) {
    const int i = moverIndex(id);
    return i >= 0 && i < 5;
}

ObjectEdits::ObjectEdits() {
    ranges = {{{0x10, 0x24}, {0x20, 0x38}, {0x10, 0x20}, {0x20, 0x30}, {0x30, 0x40}, {0x08, 0x40}, {0x08, 0x2C}, {0x14, 0x2C}}};
    items.fill(ItemKind::Hat);
    using K = ItemKind;
    constexpr std::array<ItemKind, 16> potions = {K::Yellow, K::Blue,   K::Green,  K::Blue,   K::Blue,  K::Purple, K::Blue,   K::Yellow,
                                                  K::Blue,   K::Yellow, K::Purple, K::Yellow, K::Green, K::Yellow, K::Purple, K::Yellow};
    std::copy(potions.begin(), potions.end(), items.begin() + 16);
    using L = ClimberLook;
    climbers = {L::Troll, L::Ghost, L::Skeleton, L::Troll, L::Ghost, L::Skeleton, L::Skeleton, L::Ghost,   // $1C-$23
                L::Troll, L::Troll, L::Troll, L::Ghost, L::Ghost, L::Ghost, L::Skeleton, L::Skeleton,      // $38-$3F
                L::Spider, L::Ghost};                                                                      // $40, $41
}

bool ObjectEdits::mixesItems() const {
    for (int i = 0; i < kItemCount; ++i)
        if ((items[static_cast<std::size_t>(i)] == ItemKind::Hat) != (i < 16)) return true;
    return false;
}

const ObjectEdits& originalObjectEdits() {
    static const ObjectEdits e;
    return e;
}

ObjectEdits readObjectEdits(const Rom& rom) {
    ObjectEdits e, t;
    if (readRanges(rom, t)) e.ranges = t.ranges, e.rangesOk = true;
    if (readClimbers(rom, t)) e.climbers = t.climbers, e.climbersOk = true;
    if (readItems(rom, t)) e.items = t.items, e.itemsOk = true, e.mixOk = canMix(rom);
    return e;
}

bool writeObjectEdits(Rom& rom, const ObjectEdits& e, std::string* error) {
    auto fail = [&](const std::string& m) {
        if (error) *error = m;
        return false;
    };
    const ObjectEdits now = readObjectEdits(rom);
    if ((e.rangesOk && !now.rangesOk) || (e.itemsOk && !now.itemsOk) || (e.climbersOk && !now.climbersOk))
        return fail("objects: this ROM's code differs from the original");
    if (e.rangesOk)
        for (std::size_t i = 0; i < kMoverIds.size(); ++i) {
            const ZRange& r = e.ranges[i];
            if (isSpikeBall(kMoverIds[i]) && !(r == now.ranges[i]) && (r.bottom < kMinMoverZ || r.top > kMaxMoverZ || r.bottom >= r.top))
                return fail("spike balls: the lowest Z must be below the highest, both between 8 and 128");
        }
    if (e.itemsOk) {
        for (ItemKind k : e.items)
            if (static_cast<int>(k) >= kItemKinds) return fail("items: unknown kind");
        if (e.mixesItems() && !now.mixOk)
            return fail("items: a hat cannot become a potion (or a potion a hat) in this ROM, its code differs from the original");
    }
    if (e.climbersOk)
        for (ClimberLook l : e.climbers)
            if (static_cast<int>(l) >= kClimberLooks) return fail("climbers: unknown graphics");

    if (e.rangesOk)
        for (std::size_t i = 0; i < kMoverIds.size(); ++i) {
            if (!isSpikeBall(kMoverIds[i])) continue;
            const u16 a = addrOf(kBank0, kMoverCode[i]);
            rom.write(kBank0, static_cast<u16>(a + 1), e.ranges[i].top);
            rom.write(kBank0, static_cast<u16>(a + 3), e.ranges[i].bottom);
        }
    if (e.climbersOk)
        for (int i = 0; i < kClimberCount; ++i) {
            const auto look = static_cast<std::size_t>(e.climbers[static_cast<std::size_t>(i)]);
            const u8 id = climberId(i);
            setPointer(rom, kBank0, kHandlerLo, kHandlerHi, id, static_cast<u16>(addrOf(kBank0, kLookHandler[look]) - 1));
            rom.write(kBank0, static_cast<u16>(kFirstFrame + id - 1), kLookFrame[look]);
        }
    if (e.itemsOk) {
        for (int i = 0; i < kItemCount; ++i) {
            const ItemKind k = e.items[static_cast<std::size_t>(i)];
            if (k == now.items[static_cast<std::size_t>(i)]) continue;
            const bool hat = k == ItemKind::Hat;
            const int s = slot(i);
            setPointer(rom, kBank0, kPickupLo, kPickupHi, s, static_cast<u16>(pickupCode(k) - 1));
            // A potion that stays one keeps its bottle.
            const u16 frame = static_cast<u16>(kItemFrame + s);
            if (hat) rom.write(kBank0, frame, kHatFrame);
            else if (rom.read(kBank0, frame) == kHatFrame) rom.write(kBank0, frame, bottleFrame(i));
            setPointer(rom, kBank2, kMapLo, kMapHi, kMapFirst + s, hat ? u16{kHatMap} : u16{kPotionMap});
            setPointer(rom, kBank2, kMapPpuLo, kMapPpuHi, kMapFirst + s, hat ? kHatPpu : kPotionPpu);
        }
        if (e.mixesItems()) return applyPatch(rom, itemPictureTilesPatch(), error);
        revertPatch(rom, itemPictureTilesPatch());
    }
    return true;
}

void syncItemTexts(GameTexts& t, const ObjectEdits& e) {
    if (!t.loaded || !e.itemsOk || t.bigText.size() != kBigTexts) return;
    for (int i = 0; i < kItemCount; ++i) {
        const auto k = static_cast<std::size_t>(e.items[static_cast<std::size_t>(i)]);
        const auto s = static_cast<std::size_t>(slot(i));
        t.bigTextOf[s] = kTextOf[k];
        const auto pal = std::find(t.bigPalAddr.begin(), t.bigPalAddr.end(), kPalOf[k]);
        if (pal != t.bigPalAddr.end()) t.bigPalOf[s] = static_cast<int>(pal - t.bigPalAddr.begin());
    }
}

bool itemTextsMatch(const GameTexts& t, const ObjectEdits& e) {
    if (!t.loaded || !e.itemsOk || t.bigText.size() != kBigTexts) return false;
    GameTexts synced = t;
    syncItemTexts(synced, e);
    return synced.bigTextOf == t.bigTextOf && synced.bigPalOf == t.bigPalOf;
}

const char* itemKindName(ItemKind k) {
    static const char* const kNames[kItemKinds] = {"Green potion", "Yellow potion", "Purple potion", "Blue potion", "Hat"};
    return kNames[static_cast<std::size_t>(k) % kItemKinds];
}
const char* climberLookName(ClimberLook l) {
    static const char* const kNames[kClimberLooks] = {"Troll", "Ghost", "Skeleton", "Spider"};
    return kNames[static_cast<std::size_t>(l) % kClimberLooks];
}
std::array<u8, 2> itemKindColours(ItemKind k) {
    static constexpr std::array<u8, kItemKinds> kId = {0xDD, 0xDB, 0xE0, 0xDC, 0xC0};
    return defaultObjectPalette(kId[static_cast<std::size_t>(k) % kItemKinds]);
}

ObjectPicture objectPicture(const Rom& rom, u8 frame) {
    ObjectPicture px{};
    if (frame >= kSpriteFrames) return px;
    const u16 a = pointer(rom, kBank1, kSpriteLo, kSpriteHi, frame);
    for (int t = 0; t < 6; ++t)  // two tiles per row
        for (int y = 0; y < 8; ++y) {
            const u8 p0 = rom.read(kBank1, static_cast<u16>(a + t * 16 + y)), p1 = rom.read(kBank1, static_cast<u16>(a + t * 16 + 8 + y));
            for (int x = 0; x < 8; ++x)
                px[static_cast<std::size_t>((t / 2 * 8 + y) * kObjectPicW + t % 2 * 8 + x)] =
                    static_cast<u8>(((p0 >> (7 - x)) & 1) | (((p1 >> (7 - x)) & 1) << 1));
        }
    return px;
}

u8 objectFirstFrame(const Rom& rom, u8 id, const ObjectEdits& e) {
    if (const int i = itemIndex(id); i >= 0 && e.itemsOk) {
        if (e.items[static_cast<std::size_t>(i)] == ItemKind::Hat) return kHatFrame;
        const u8 f = rom.read(kBank0, static_cast<u16>(kItemFrame + id - 0xC0));
        return f == kHatFrame ? bottleFrame(i) : f;
    }
    if (const int i = climberIndex(id); i >= 0 && e.climbersOk)
        return kLookFrame[static_cast<std::size_t>(e.climbers[static_cast<std::size_t>(i)])];
    if (id >= 0xC0 && id <= 0xF2) return rom.read(kBank0, static_cast<u16>(kItemFrame + id - 0xC0));
    if (id >= 0x80 && id <= 0x84) return rom.read(kBank0, static_cast<u16>(kBlockFrame + id - 0x80));
    if (id >= 0x01 && id <= 0x41) return rom.read(kBank0, static_cast<u16>(kFirstFrame + id - 1));
    return 0xFF;
}

}  // namespace sol
