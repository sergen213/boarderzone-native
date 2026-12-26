#pragma once
#include <cerrno>
#include <cstdlib>
#include <filesystem>

namespace boarder {
// The containing directory stays private until a complete tree can be
// published by one rename on the destination filesystem.
struct Workspace {
    std::filesystem::path root;
    explicit Workspace(const std::filesystem::path& destination) {
        auto pattern = destination.string() + ".previous.XXXXXX";
        if (!mkdtemp(pattern.data())) throw std::filesystem::filesystem_error("Cannot create staging directory",
            destination, std::error_code(errno, std::generic_category()));
        root = pattern;
    }
    Workspace(const Workspace&) = delete;
    Workspace& operator=(const Workspace&) = delete;
    ~Workspace() {
        std::error_code ignored;
        if (!root.empty()) std::filesystem::remove_all(root, ignored);
    }
};
} // namespace boarder
