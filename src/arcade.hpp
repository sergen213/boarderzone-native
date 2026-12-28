#pragma once
#include "career.hpp"
#include <array>
#include <string_view>

namespace boarder {
enum class CourseMode;
std::string_view character_display_name(const Installation& game, std::string_view character);
std::string arcade_name(const Installation& game, std::string_view character);
std::string solo_rider_name(const Installation& game, CourseMode mode, std::string character);
std::array<float, 5> course_rival_ratings(const Installation& game, std::string_view course);
struct ArcadeRace {
    CareerPlayer human;
    std::vector<CareerPlayer> opponents;
    std::string course;
    std::uint32_t seed = 1;
};

ArcadeRace arcade_race(const Installation& game, std::string_view course, std::string_view character_config,
                       std::string_view board_config, std::uint32_t seed, std::string_view session_name = {});
} // namespace boarder
