#pragma once
// Sanity checks for room data that the game will not report itself.
#include <string>
#include <vector>

#include "core/roombank.hpp"

namespace sol {

struct LintIssue {
    enum class Level { Info, Warning, Error } level = Level::Warning;
    std::string text;
};

// rom: for object sizes (teleporter arrival checks); may be null.
std::vector<LintIssue> lintRoom(const RoomBank& bank, int roomId, const Rom* rom = nullptr);

}  // namespace sol
