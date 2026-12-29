#pragma once

#include "installation.hpp"
#include <nlohmann/json_fwd.hpp>

class QWidget;

namespace boarder {
void show_championship_menu(QWidget* parent, const fs::path& game_root);
bool show_club_ceremony(QWidget* parent, const Installation& game, const nlohmann::json& round,
                        bool exhibition, int next_club);
} // namespace boarder
