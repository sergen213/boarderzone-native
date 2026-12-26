#pragma once
#include "installation.hpp"
#include "unlocks.hpp"

class QComboBox;

namespace boarder {
void apply_promotions(Unlocks& unlocks, const fs::path& root);
Unlocks menu_unlocks(const Installation& game, const fs::path& root);
bool save_promotion(const fs::path& root, int club);

// Resource browsers are unrestricted. Only the local player's choices use
// the saved menu order and flags; remote players and CPU riders do not.
void populate_equipment(QComboBox& riders, QComboBox& boards, const Catalog& catalog, const Unlocks& unlocks);
bool course_unlocked(const Unlocks& unlocks, std::string_view config);
std::string default_course(const CourseDefaults& defaults);
} // namespace boarder
