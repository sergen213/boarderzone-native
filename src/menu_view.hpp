#pragma once
#include "installation.hpp"
#include <nlohmann/json_fwd.hpp>

namespace boarder {
class NetworkSession;
using NetworkRide = nlohmann::json(const Installation&, NetworkSession&);
void show_original_menu(const fs::path& root, const std::vector<fs::path>& overlays, const fs::path& capture,
                        NetworkRide& ride);
} // namespace boarder
