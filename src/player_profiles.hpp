#pragma once
#include "championship.hpp"
#include <QStringList>

namespace boarder {
// Shared between the original selectors, the folder manager and direct launches.
Championship new_championship(const Installation& game, const fs::path& root, std::uint32_t seed,
                              std::string name, std::string character, std::string board);
Championship import_championship(const Installation& game, const fs::path& root, std::uint32_t seed,
                                 const fs::path& file);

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
