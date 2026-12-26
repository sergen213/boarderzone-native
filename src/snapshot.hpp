#pragma once
#include "workspace.hpp"
#include <string_view>

namespace boarder {
namespace fs = std::filesystem;
void require_directory(const fs::path& path);
void write_new(const fs::path& file, std::string_view bytes);
void publish_save_folder(Workspace& staging, const fs::path& destination);
fs::path snapshot_directory(const fs::path& root, unsigned revision);
unsigned latest_revision(const fs::path& root);

// The first revision also publishes the profile folder, never replacing a
// pre-existing path. Later ones publish a single complete round in that folder.
class Snapshot {
public:
    Snapshot(const fs::path& root, unsigned current);
    const fs::path& directory() const { return directory_; }
    const fs::path& saves() const { return saves_; }
    unsigned publish();
private:
    unsigned next_;
    fs::path destination_;
    Workspace staging_;
    fs::path directory_, saves_;
};
} // namespace boarder
