#pragma once
#include "championship.hpp"
#include "menu_data.hpp"

namespace boarder {
// Selected player's Text_Shower values, in the installed menu font's Latin-1 encoding.
std::map<std::string, std::string> player_info(const MenuStrings& strings,
                                              const Championship& profile, Discipline discipline);
} // namespace boarder
