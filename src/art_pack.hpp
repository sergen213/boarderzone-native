#pragma once

#include <filesystem>
#include <memory>
#include <span>
#include <string_view>

namespace boarder {
bool art_pack_installed();
bool art_pack_enabled();
void set_art_pack_enabled(bool enabled);
void install_art_pack(const std::filesystem::path& source);

class ArtPack {
public:
    // Missing, disabled or damaged packs leave the original textures in use.
    static ArtPack load();
    bool empty() const { return !contents_; }
    // Normalized game key before texture detail selection. The first lookup
    // reads and verifies the image; returned views live with the pack.
    std::span<const unsigned char> find(std::string_view logical_resource) const;
private:
    struct Contents;
    std::shared_ptr<const Contents> contents_;
};
} // namespace boarder
