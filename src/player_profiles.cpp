#include "player_profiles.hpp"
#include "menu_progress.hpp"
#include <QFile>
#include <QSettings>
#include <stdexcept>

namespace boarder {
Championship new_championship(const Installation& game, const fs::path& root, std::uint32_t seed,
                              std::string name, std::string character, std::string board) {
    Championship session;
    session.seed = seed;
    session.unlocks = menu_unlocks(game, root);
    session.career = create_career(game, std::move(name), std::move(character), std::move(board), session.seed);
    session.equip(game, session.career.human.board);
    return session;
}

Championship import_championship(const Installation& game, const fs::path& root, std::uint32_t seed,
                                 const fs::path& file) {
    Championship session;
    session.seed = seed;
    session.career = read_career(file);
    session.highest_club = session.career.human.standings[0].club;
    auto companions = import_career_companions(game, file, session.highest_club);
    if (companions.indexed_name) session.career.human.name = std::move(*companions.indexed_name);
    session.unlocks = std::move(companions.unlocks);
    apply_promotions(*session.unlocks, root);
    require_career_items(game, session.career);
    return session;
}

PlayerProfiles::PlayerProfiles(const Installation& game, const fs::path& root)
    : game_(game), root_(fs::canonical(root)), key_("championships/" + QString::fromStdString(game_edition(game))
                                                    + QFile::decodeName(root_.c_str()) + "/profiles") {}

QStringList PlayerProfiles::folders() const {
    return QSettings("boarderzone-native", "viewer").value(key_).toStringList();
}

bool PlayerProfiles::update(const fs::path& folder, bool keep) const {
    QSettings settings("boarderzone-native", "viewer");
    settings.sync();
    if (settings.status() != QSettings::NoError) return false;
    auto paths = settings.value(key_).toStringList();
    const auto path = QFile::decodeName(folder.c_str());
    if (keep && !paths.isEmpty() && paths.first() == path) return true;
    paths.removeAll(path);
    if (keep) paths.prepend(path);
    settings.setValue(key_, paths);
    settings.sync();
    return settings.status() == QSettings::NoError;
}

bool PlayerProfiles::remember(const fs::path& folder) const { return update(folder, true); }
bool PlayerProfiles::forget(const fs::path& folder) const { return update(folder, false); }

Championship PlayerProfiles::read(const fs::path& folder) const {
    auto profile = load_championship(championship_profile_path(root_, folder));
    require_career_items(game_, profile.career);
    return profile;
}

fs::path PlayerProfiles::publish(Championship& profile) const {
    const auto home = championship_profile_path(root_, default_installation().parent_path() / "championships");
    if (fs::exists(fs::symlink_status(home / "round-1")))
        throw std::runtime_error("Cannot create a player inside another profile: " + home.string());
    fs::create_directories(home);
    // Player names are display text, never path components. A forgotten
    // folder is still taken. Snapshot publication never replaces a rival writer.
    fs::path folder;
    unsigned slot = 0;
    do { folder = home / ("player-" + std::to_string(++slot)); } while (fs::exists(fs::symlink_status(folder)));
    save_championship(folder, profile);
    if (!remember(folder))
        throw std::runtime_error("Player saved but not listed. Use Resume folder to open " + folder.string());
    return folder;
}
} // namespace boarder
