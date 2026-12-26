#pragma once
#include "career.hpp"
#include <string_view>

namespace boarder {
enum class Qualifier { Skip, Time, BigAir, Halfpipe };

struct QualifyingResult {
    float seconds = 0, score = 0;
    bool finished = false;
    std::array<float, 4> components{}; // Big Air uses only the first and last slots
};
struct Qualification {
    std::vector<QualifyingResult> results; // original race_grid order, human last
    std::vector<std::size_t> order; // starting grid or event finish order, same IDs as race_grid
    std::string defaulted_file{}; // missing AI file whose built-in settings were used
};

std::string qualifier_course(std::string_view downhill_config, Qualifier type);
Qualification qualify(const Installation& game, std::string_view downhill_config, const Career& career,
                      Qualifier type, QualifyingResult human, std::uint32_t& seed);

// Exhibition events use their own clubs and judges, not downhill qualification.
std::string event_course(const Career& career, Discipline discipline);
Qualification judge_event(const Installation& game, const Career& career, Discipline discipline,
                          QualifyingResult human, std::uint32_t& seed);
} // namespace boarder
