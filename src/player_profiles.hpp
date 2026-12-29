#pragma once
#include "championship.hpp"
#include <QStringList>
#include <map>
#include <string_view>

namespace boarder {
// Shared between the original selectors, the folder manager and direct launches.
Championship new_championship(const Installation& game, const fs::path& root, std::uint32_t seed,
                              std::string name, std::string character, std::string board,
                              CareerRosterCursor* cursor = nullptr);
Championship import_championship(const Installation& game, const fs::path& root, std::uint32_t seed,
                                 const fs::path& file);
Championship start_indexed_championship(const Installation& game, const fs::path& root,
                                        std::uint32_t seed, const fs::path& missing_slot,
                                        CareerRosterCursor* cursor = nullptr);

// A Windows slot is read from its actual case-sensitive path. Only a missing
// file can start a fresh season; ambiguous names and non-regular files cannot.
class WindowsSaveSlots {
public:
    explicit WindowsSaveSlots(const fs::path& directory);
    fs::path find(std::string_view filename) const;
private:
    std::map<std::string, fs::path, std::less<>> files_;
};

class PlayerProfiles {
public:
    PlayerProfiles(const Installation& game, const fs::path& root);
    QStringList folders() const;
    bool remember(const fs::path& folder) const;
    bool forget(const fs::path& folder) const;
    Championship read(const fs::path& folder) const;
    fs::path publish(Championship& profile) const;
private:
    const Installation& game_;
    const fs::path root_;
    const QString key_;
    bool update(const fs::path& folder, bool keep) const;
};
} // namespace boarder
