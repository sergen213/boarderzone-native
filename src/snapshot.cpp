#include "snapshot.hpp"
#include <charconv>
#include <fcntl.h>
#include <fstream>
#include <stdexcept>

namespace boarder {
void write_new(const fs::path& file, std::string_view bytes) {
    std::ofstream stream(file, std::ios::binary | std::ios::noreplace);
    stream.write(bytes.data(), bytes.size());
    stream.close();
    if (!stream) throw std::runtime_error("Could not write " + file.string());
}

void require_directory(const fs::path& path) {
    if (!fs::is_directory(fs::symlink_status(path)))
        throw std::runtime_error("Expected a save folder: " + path.string());
}

fs::path snapshot_directory(const fs::path& root, unsigned revision) {
    return root / ("round-" + std::to_string(revision));
}

unsigned latest_revision(const fs::path& root) {
    require_directory(root);
    unsigned latest = 0;
    for (const auto& entry : fs::directory_iterator(root)) {
        const auto name = entry.path().filename().string();
        if (!name.starts_with("round-")) continue;
        unsigned value;
        const auto last = name.data() + name.size();
        const auto [end, ec] = std::from_chars(name.data() + 6, last, value);
        if (ec == std::errc{} && end == last && value > latest && name[6] != '0') latest = value;
    }
    if (!latest) throw std::runtime_error("No saved rounds in " + root.string());
    return latest;
}

namespace {
fs::path destination(const fs::path& root, unsigned next) {
    if (!next) throw std::runtime_error("Too many rounds");
    if (next == 1) return root;
    if (latest_revision(root) != next - 1) throw std::runtime_error("Save changed: reopen the profile");
    return snapshot_directory(root, next);
}
} // namespace

Snapshot::Snapshot(const fs::path& root, unsigned current)
    : next_(current + 1), destination_(destination(root, next_)), staging_(destination_),
      directory_(current ? staging_.root : snapshot_directory(staging_.root, next_)),
      saves_(directory_ / "Saved_Data") {
    fs::create_directories(saves_);
}

void publish_save_folder(Workspace& staging, const fs::path& destination) {
    if (renameat2(AT_FDCWD, staging.root.c_str(), AT_FDCWD, destination.c_str(), RENAME_NOREPLACE))
        throw fs::filesystem_error("Choose a new folder or reopen the current profile", destination,
                                   std::error_code(errno, std::generic_category()));
    staging.root.clear();
}

unsigned Snapshot::publish() {
    publish_save_folder(staging_, destination_);
    return next_;
}
} // namespace boarder
