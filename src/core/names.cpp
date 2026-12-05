#include "core/names.hpp"

namespace sol {


const char* wallGraphicsName(std::uint8_t value) {
    static const char* const kNames[] = {
        "Main castle 1",
        "Main castle 1 (alt)",
        "Caves of doomed souls",
        "Wood-like wall",
        "Castle walls, odd shading",
        "Castle walls",
        "Blood gardens",
        "Main castle 2",
        "Stonehenge gardens",
        "Stonehenge gardens, taller",
        "Stonehenge gardens, middle",
        "Stonehenge gardens, lower",
        "Gardens of pain, cut trees",
        "Gardens of pain, trees",
        "Gardens of pain, trees, taller",
        "Caves, tall",
        "Caves, tall (2)",
        "Caves, tall (3)",
        "Main castle 2 (later areas)",
        "Main castle 2 (later areas, 2)",
        "Blood gardens (2)",
        "Blood gardens, tall",
        "Gardens of pain wood, tall",
    };
    const unsigned i = value & 0x7Fu;
    return i < sizeof(kNames) / sizeof(kNames[0]) ? kNames[i] : "?";
}

const char* floorGraphicsName(std::uint8_t value) {
    static const char* const kNames[] = {
        "Basic tiles",         "Small spikes",         "Dithered small tiles", "Dot pattern",
        "Dot pattern (outline)", "Rounded-edge tiles", "Cave dot pattern",     "Dithered small & large tiles",
        "Small tiles",         "Small spikes (outline)", "Hole / nothing",     "Dot pattern (outline 2)",
    };
    const unsigned i = value & 0x7Fu;
    return i < sizeof(kNames) / sizeof(kNames[0]) ? kNames[i] : "?";
}

const char* blockGraphicsName(std::uint8_t value) {
    static const char* const kNames[] = {
        "Square block",      "Oreo circle",        "Marshmallow block",  "Escalator (NW/SW)",
        "Escalator (SW/NE)", "Outline block",      "Square oreo block",  "Square fried egg",
        "Square fried egg (2)", "Upside-down fried egg", "Spikes",       "Chimney",
        "Chimney base",      "Cactus base",        "Cactus tip",         "Teleporter top",
        "Teleporter base",   "Nothing / transparent",
    };
    return value < sizeof(kNames) / sizeof(kNames[0]) ? kNames[value] : "?";
}

const char* specialTypeName(std::uint8_t type) {
    static const char* const kNames[] = {
        "Escalator -> SE", "Escalator -> SW", "Escalator -> NW", "Escalator -> NE",
        "Disappears when touched", "Appears when touched", "Large spikes", "Teleporter",
    };
    return kNames[type & 7];
}

}  // namespace sol
