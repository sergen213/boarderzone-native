#include "art_pack.hpp"
#include "art_release.hpp"
#include "installation.hpp"
#include "workspace.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
constexpr auto start = "data/levels/forest/objects/banner_texture/w_start.jpg";

void require(bool condition, const char* reason) {
    if (!condition) throw std::runtime_error(reason);
}

void reject(const fs::path& source) {
    try {
        install_art_pack(source);
    } catch (const std::runtime_error&) {
        return;
    }
    throw std::runtime_error("Unexpectedly installed " + source.string());
}

void unavailable() {
    require(!art_pack_installed() && !art_pack_enabled(), "Unavailable pack advertised as usable");
    require(ArtPack::load().find(start).empty(), "Unavailable pack overrode an original texture");
}

void installed_cases(const fs::path& source, const fs::path& target, const fs::path& invalid) {
    fs::create_symlink(source, target);
    reject(source);
    require(fs::is_symlink(target), "Installation replaced a link");
    unavailable();
    fs::remove(target);
    std::ofstream(target) << "unrelated";
    reject(source);
    std::string saved;
    std::ifstream(target) >> saved;
    require(saved == "unrelated", "Installation clobbered an unrelated file");
    fs::remove(target);

    // An earlier application can still use its own numbered archive here.
    const auto previous = target.parent_path() / "BoarderZone-Native-Art-1.tar";
    std::ofstream(previous) << "previous";
    unavailable();
    install_art_pack(source);
    require(art_pack_installed() && art_pack_enabled(), "Installation did not enable the pack");
    require(!fs::equivalent(source, target), "Installation linked the source instead of copying it");
    const auto pack = ArtPack::load();
    const auto jpeg = pack.find(start);
    require(jpeg.size() > 4 && jpeg[0] == 0xff && jpeg[1] == 0xd8 &&
            jpeg[jpeg.size() - 2] == 0xff && jpeg.back() == 0xd9, "START lookup did not return the exact JPEG");
    require(pack.find("data/levels/forest/objects/banner_texture/hires/24bit/w_start.jpg").empty(),
            "Pack unexpectedly resolved a quality-specific filename");
    for (const auto* key : {"data/levels/alpine/bgr/day/front1.tga",
                            "data/levels/alpine/objects/research_station/plate.jpg",
                            "data/boards/board_1/rossignol_stylus162.tga",
                            "data/characters/akiko/a_jacket2.tga",
                            "data/levels/alpine/objects/tree_alpine02/tree_alpine02.tga",
                            "data/levels/alpine/objects/arch_rock/arch_rock_front.tga",
                            "data/levels/alpine/objects/airplane/airplane_nokka.tga",
                            "data/levels/alpine/objects/avalanche_barrier/barrier.tga",
                            "data/main_menu/chiller_lower.tga",
                            "data/general/loading/load0.tga",
                            "data/general/loading/us/load0.tga"}) {
        const auto image = pack.find(key);
        if (image.size() < 8 || !((image[0] == 0xff && image[1] == 0xd8) ||
                                   (image[0] == 0x89 && image[1] == 'P' && image[2] == 'N' && image[3] == 'G')))
            throw std::runtime_error(std::string("Missing or invalid art texture: ") + key);
    }

    const fs::path disabled = target.string() + ".disabled";
    fs::create_symlink(source, disabled);
    bool refused = false;
    try {
        set_art_pack_enabled(false);
    } catch (const std::runtime_error&) {
        refused = true;
    }
    require(refused && fs::is_symlink(disabled) && art_pack_enabled(), "Toggle replaced a conflicting link");
    fs::remove(disabled);
    set_art_pack_enabled(false);
    require(!fs::exists(target) && fs::file_size(disabled) == art_bytes, "Disabled pack not portable");
    reject(invalid);
    require(art_pack_installed() && !art_pack_enabled() && ArtPack::load().empty(),
            "Failed installation changed the disabled pack");
    set_art_pack_enabled(true);
    require(!ArtPack::load().empty(), "Enabling did not restore textures");
    set_art_pack_enabled(false);
    install_art_pack(disabled);
    require(art_pack_enabled() && !fs::exists(disabled), "Reinstalling the disabled file did not enable it");

    std::ifstream(previous) >> saved;
    require(saved == "previous", "Installing or toggling the pack changed the previous release");
    const auto reopened = ArtPack::load();
    const auto retained = reopened.find(start);
    require(!retained.empty(), "Reinstalled art could not be read");

    // Damage only the installed copy, keeping the expected file length.
    std::fstream damage(target, std::ios::binary | std::ios::in | std::ios::out);
    const auto first = damage.get();
    damage.seekp(0);
    damage.put(static_cast<char>(first ^ 1));
    damage.close();
    require(damage.good(), "Cannot damage the private test copy");
    unavailable();
    fs::resize_file(target, 0);
    require(reopened.find("data/boards/board_13/arbord62.tga").empty(),
            "A new lookup exposed data from the truncated file");
    require(jpeg.front() == 0xff && retained.front() == 0xff,
            "Existing pack view did not retain its verified data");
}
} // namespace

int main(int argc, char** argv) try {
    using namespace boarder;
    Workspace temp(fs::absolute(fs::temp_directory_path()) / "boarderzone-art");
    require(!setenv("XDG_DATA_HOME", temp.root.c_str(), 1), "Cannot isolate pack installation");
    const auto target = default_installation().parent_path() / "art" / art_filename;
    const auto invalid = temp.root / "invalid.tar";
    unavailable();
    std::ofstream(invalid) << "short";
    reject(invalid);
    fs::resize_file(invalid, art_bytes);
    reject(invalid);
    require(!fs::exists(target), "Rejected input was published");
    fs::create_directories(target.parent_path());
    fs::create_hard_link(invalid, target);
    unavailable();
    fs::remove(target);
    if (argc == 2) installed_cases(argv[1], target, invalid);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
