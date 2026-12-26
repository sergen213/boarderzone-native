#pragma once
#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace boarder {
class Installation;

// B 44ba5e..44bcc0: menu order differs from player_types.txt, which
// also contains ghosts and spectators without full movement settings.
inline constexpr std::array<std::string_view, 6> playable_riders{"Akiko", "Keith", "Vincent", "Karl", "Ulrika", "Mike"};
std::string roster_item_id(const std::string& normalized_config);
// All reserved AI names in configuration order, including duplicates and
// candidates not drawn for a particular career.
std::vector<std::string> opponent_names(const Installation& game);
// The engine uses index zero for CPUs, ghosts and guides, independent of
// the menu's saved order and the board assigned to a career roster row.
std::string first_board_config(const Installation& game);
// Resolve selected_board from config path to installed item ID. The returned
// roster order may be a shorter, reordered saved list, including locked boards.
std::vector<std::string> race_boards(const Installation& game, std::string& selected_board);
} // namespace boarder
