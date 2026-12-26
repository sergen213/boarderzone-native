#include "menu_progress.hpp"
#include "roster_items.hpp"
#include <QComboBox>
#include <QFile>
#include <QSettings>
#include <algorithm>

namespace boarder {
namespace {
QString promotion_prefix(const fs::path& root) {
    return "promotions" + QFile::decodeName(fs::canonical(root).c_str()) + '/';
}

void add_item(QComboBox& choices, const std::vector<std::string>& catalog, std::string_view id) {
    const auto found = std::ranges::find(catalog, id, roster_item_id);
    if (found == catalog.end()) return;
    auto label = QString::fromUtf8(id.data(), static_cast<qsizetype>(id.size()));
    choices.addItem(label.replace('_', ' '), QString::fromStdString(*found));
}
} // namespace

void apply_promotions(Unlocks& unlocks, const fs::path& root) {
    const auto prefix = promotion_prefix(root);
    QSettings settings("boarderzone-native", "viewer");
    settings.sync();
    for (int club : {2, 3})
        if (settings.value(prefix + QString::number(club), false).toBool()) promote_unlocks(unlocks, club);
}

Unlocks menu_unlocks(const Installation& game, const fs::path& root) {
    auto unlocks = read_unlocks(game);
    apply_promotions(unlocks, root);
    return unlocks;
}

bool save_promotion(const fs::path& root, int club) {
    // Independent keys make simultaneous promotions additive. A demotion,
    // profile switch or Windows save import must never clear earned content.
    QSettings settings("boarderzone-native", "viewer");
    settings.setValue(promotion_prefix(root) + QString::number(club), true);
    settings.sync();
    return settings.status() == QSettings::NoError;
}

void populate_equipment(QComboBox& riders, QComboBox& boards, const Catalog& catalog, const Unlocks& unlocks) {
    riders.clear();
    boards.clear();
    for (const auto id : playable_riders) add_item(riders, catalog.characters, id);
    for (const auto& [id, enabled] : unlocks.boards)
        if (enabled) add_item(boards, catalog.boards, id);
}

bool course_unlocked(const Unlocks& unlocks, std::string_view config) {
    const auto mode = course_mode(config);
    if (mode != CourseMode::Downhill) return mode != CourseMode::Preview;
    config.remove_suffix(config.size() - config.rfind('/'));
    return track_available(unlocks, config.substr(config.rfind('/') + 1));
}

std::string default_course(const CourseDefaults& defaults) {
    return "data/levels/" + defaults.environment + "/tracks/" + defaults.difficulty + "/resource_config.txt";
}
} // namespace boarder
