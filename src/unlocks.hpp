#pragma once
#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace boarder {
class Installation;

// Track buttons, level items and board items have independent saved states.
struct Unlocks {
    unsigned track_mask = 3;
    std::array<bool, 3> levels{true, false, false};
    std::vector<std::pair<std::string, bool>> boards;
    bool operator==(const Unlocks&) const = default;
};

// Original course menu selection, independent of the enabled track buttons.
struct CourseDefaults {
    std::string environment, difficulty, weather;
    bool goofy = false;
    unsigned ghosts = 7;
    bool lock_ghosts = false, guide = false;
    unsigned hall_track = 0; // Easy, Medium, Hard, Pipe, Air; independent of race locks.
    std::string character = "Akiko", board = "Board_1";
};
CourseDefaults read_course_defaults(const Installation& game);
bool track_available(const Unlocks& unlocks, std::string_view difficulty);

Unlocks read_unlocks(const Installation& game);
// Windows keeps its player list and equipment flags beside the slot in Saved_Data.
struct CareerCompanions {
    Unlocks unlocks;
    std::optional<std::string> indexed_name;
};
CareerCompanions import_career_companions(const Installation& game, const std::filesystem::path& slot, int club);
void promote_unlocks(Unlocks& unlocks, int new_club);

// Earned separately for this installation. Reaching club three through an
// imported player need not have enabled the club-two level item.
struct ClubPromotions {
    bool second = false;
    bool third = false;

    void apply(Unlocks& unlocks) const {
        if (second) promote_unlocks(unlocks, 2);
        if (third) promote_unlocks(unlocks, 3);
    }
};
// A native generation always contains all three files in its Saved_Data folder.
void write_unlocks(const std::filesystem::path& saved_data, const Unlocks& unlocks);
Unlocks load_unlocks(const std::filesystem::path& saved_data);
// Write first in an empty Windows Saved_Data staging directory.
void write_windows_unlocks(const std::filesystem::path& saved_data, const Unlocks& unlocks,
                           const CourseDefaults& defaults);
} // namespace boarder
