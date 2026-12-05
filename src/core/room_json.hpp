#pragma once
// JSON form of the room model (used for project files and debugging dumps).
#include <nlohmann/json.hpp>

#include "core/roombank.hpp"

namespace sol {

nlohmann::json toJson(const Room& room);
Room roomFromJson(const nlohmann::json& j);  // throws nlohmann::json::exception on malformed input

nlohmann::json toJson(const RoomBank& bank);
RoomBank roomBankFromJson(const nlohmann::json& j);

}  // namespace sol
