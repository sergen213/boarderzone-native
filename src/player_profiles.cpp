#include "player_profiles.hpp"
#include "menu_progress.hpp"
#include <QFile>
#include <QSettings>
#include <stdexcept>

namespace boarder {
Championship new_championship(const Installation& game, const fs::path& root, std::uint32_t seed,
                              std::string name, std::string character, std::string board, CareerRosterCursor* cursor) {
    Championship session;
    session.seed = seed;
    session.unlocks = menu_unlocks(game, root);
    session.career = create_career(game, std::move(name), std::move(character), std::move(board), session.seed, cursor);
    session.equip(game, session.career.human.board);
    // B/E 41c53d enables the rider's current downhill level on entry.
    session.enable_current_level();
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
    menu_promotions(root).apply(*session.unlocks);
    require_career_items(game, session.career);
    return session;
}

Championship start_indexed_championship(const Installation& game, const fs::path& root,
                                        std::uint32_t seed, const fs::path& missing_slot, CareerRosterCursor* cursor) {
    // US 44e7c0/44f202 and EU 44e7b0/44f1f2 can build a roster from an index
    // row alone. Only do this for a missing slot, never for a broken existing save.
    if (!WindowsSaveSlots(missing_slot.parent_path()).find(missing_slot.filename().native()).empty())
        throw std::runtime_error("A Windows save now exists for this player. Check the selection and try again.");
    auto companions = import_career_companions(game, missing_slot, 1);
    if (!companions.indexed_name) throw std::runtime_error("The Windows player is no longer in the index.");
    Championship session;
    session.seed = seed;
    session.career = start_indexed_career(game, std::move(*companions.indexed_name), session.seed, cursor);
    session.unlocks = std::move(companions.unlocks);
    menu_promotions(root).apply(*session.unlocks);
    return session;
}

WindowsSaveSlots::WindowsSaveSlots(const fs::path& directory) {
    if (directory.empty()) return;
    if (!fs::is_directory(fs::symlink_status(directory)))
        throw std::runtime_error("Invalid Windows save directory: " + directory.string());
    for (const auto& entry : fs::directory_iterator(directory)) {
        auto key = entry.path().filename().string();
        for (char& c : key)
            if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if (!key.starts_with("savegame_") || !key.ends_with(".sav")) continue;
        const auto [it, inserted] = files_.try_emplace(std::move(key), entry.path());
        if (!inserted) it->second.clear();
    }
}

fs::path WindowsSaveSlots::find(std::string_view filename) const {
    const auto it = files_.find(filename);
    if (it == files_.end()) return {};
    if (it->second.empty()) throw std::runtime_error("Ambiguous Windows save filename: " + std::string(filename));
    const auto status = fs::symlink_status(it->second);
    if (!fs::exists(status)) return {};
    if (!fs::is_regular_file(status)) throw std::runtime_error("Invalid Windows save file: " + it->second.string());
    return it->second;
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
    // B/E 4047aa append new entries. Opening a player activates it without
    // moving it ahead of the first survivor used after removal.
    if (keep) {
        if (paths.contains(path)) return true;
        paths.append(path);
    } else if (!paths.removeAll(path)) {
        return true;
    }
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
