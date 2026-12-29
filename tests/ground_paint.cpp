#include "ground_paint.hpp"
#include "ground_strip.hpp"
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void expect(bool ok, const char* message) {
    if (!ok) throw std::logic_error(message);
}
void rejects(auto operation, std::string_view reason) {
    try { operation(); }
    catch (const std::runtime_error& error) {
        if (std::string_view(error.what()).contains(reason)) return;
        throw;
    }
    throw std::logic_error("Accepted malformed ground paint: " + std::string(reason));
}
void write(const fs::path& file, std::string_view bytes) {
    fs::create_directories(file.parent_path());
    std::ofstream output(file, std::ios::binary);
    output.exceptions(std::ios::badbit | std::ios::failbit);
    output << bytes;
}
struct Scratch {
    fs::path path;
    Scratch() {
        auto pattern = (fs::temp_directory_path() / "boarder-paint-XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::runtime_error("Cannot create paint fixture");
        path = pattern;
    }
    ~Scratch() { std::error_code ignored; fs::remove_all(path, ignored); }
};
const std::string key = "data/hill/paint.bin", path = "Data\\Hill\\PAINT.BIN";

std::string word(unsigned value) {
    std::string bytes;
    for (int shift = 0; shift < 32; shift += 8) bytes += static_cast<char>(value >> shift);
    return bytes;
}
std::string solid(unsigned id, unsigned weight = 255, unsigned second = 0, unsigned other = 0) {
    return word(1) + word(1) + word(1) + static_cast<char>(weight) + static_cast<char>(other) +
           static_cast<char>(id) + static_cast<char>(second);
}

// Three by five base tiles. Every filtered stream has partial tiles on both axes.
unsigned weight(unsigned x, unsigned z) { return 1 + (x + 17 * z) % 254; }
std::string pattern(unsigned level) {
    const unsigned width = 48 >> level, height = 80 >> level;
    std::string data = word((width + 15) / 16) + word((height + 15) / 16);
    for (unsigned top = 0; top < height; top += 16) {
        for (unsigned left = 0; left < width; left += 16) {
            data += word(3);
            for (unsigned i = 0; i < 256; ++i)
                data += static_cast<char>(weight(left + i % 16, top + i / 16));
            for (unsigned i = 0; i < 256; ++i) {
                const bool padding = left + i % 16 >= width || top + i / 16 >= height;
                data += static_cast<char>(padding ? 0xff : level + 1);
            }
        }
    }
    return data;
}

void levels() {
    Scratch scratch;
    write(scratch.path / key, pattern(0));
    for (unsigned level = 1; level <= 3; ++level)
        write(scratch.path / (key + std::to_string(level)), pattern(level));
    const Installation game(scratch.path);
    const MaterialMap base(game.require(path));
    std::set<std::string> warnings;
    unsigned validated = 0;
    for (unsigned level = 0; level <= 3; ++level) {
        const unsigned width = 48 >> level, height = 80 >> level;
        const GroundPaint paint(game, path, base, width, height, 1u << level, 5, warnings, validated);
        validated = paint.base_materials();
        expect(validated == 3 && paint.used_materials() == (3u | (1u << (level + 1))),
               "Wrong base/display material union");
        for (unsigned z = 0; z <= height; ++z) {
            for (unsigned x = 0; x <= width; ++x) {
                const auto blend = paint.sample(x, z);
                constexpr unsigned edge_rows[]{2, 1, 0, 0}; // Last tiles of widths 48, 24, 12, 6.
                unsigned row = std::min(z, height - 1);
                if (x >= width - 1) row = row / 16 * 16 + (row & edge_rows[level]);
                const auto expected = weight(std::min(x, width - 1), row);
                expect(blend.first == level + 1 && blend.second == 0 && blend.first_weight == expected &&
                       blend.second_weight == 255 - expected, "Wrong level, coordinate or boundary fill");
            }
        }
    }
    const GroundPaint fine(game, path, base, 96, 160, 1, 5, warnings);
    expect(fine.sample(3, 5).first_weight == weight(1, 2) && fine.sample(94, 160).first_weight == weight(47, 79) &&
           fine.sample(95, 160).first_weight == weight(47, 66) && fine.sample(96, 160).first_weight == weight(47, 66),
           "Base boundary fill did not begin at the final repetition");
    const GroundPaint repeated(game, path, base, 48, 80, 2, 5, warnings);
    expect(repeated.sample(45, 7).first == 2 && repeated.sample(45, 7).first_weight == weight(22, 3) &&
           repeated.sample(46, 79).first_weight == weight(23, 39) && repeated.sample(47, 79).first_weight == weight(23, 33),
           "World step must select a filtered map even when mesh and base have equal dimensions");
    const GroundPaint mixed(game, path, base, 24, 20, 2, 5, warnings);
    expect(mixed.sample(1, 3).first_weight == weight(1, 6) && mixed.used_materials() == 7,
           "Row density changed the horizontal paint level");
    const GroundPaint seam(game, path, base, 12, 20, 4, 5, warnings);
    expect(seam.sample_seam(3, 5).first_weight == weight(2, 2) &&
           seam.sample_seam(5, 7).first_weight == weight(2, 4),
           "Transition paint must round halfway coordinates to even in the selected mip");
    const auto edge = seam.sample_seam(24, 40);
    expect(edge.first == 3 && edge.first_weight == weight(11, 19),
           "Transition paint must clamp logical bounds without repeating the strip edge row");
    expect(warnings.empty() && base.sample(47, 79).first == 1, "Display selection disturbed the base map");
}

void malformed() {
    Scratch scratch;
    const auto file = scratch.path / key, level = scratch.path / (key + "1");
    write(file, solid(1));
    write(level, solid(2));
    const Installation game(scratch.path);
    std::set<std::string> warnings;
    const auto load = [&] {
        const MaterialMap base(file);
        const GroundPaint paint(game, path, base, 8, 8, 2, 3, warnings);
    };
    write(level, word(2) + word(1) + word(0) + word(0));
    rejects(load, "dimensions");
    write(level, word(1) + word(1) + word(3));
    rejects(load, "Truncated");
    write(level, solid(1, 53, 3, 17));
    rejects(load, "material ID");
    write(level, solid(3, 0, 1, 255));
    rejects(load, "material ID");
    write(level, solid(2));
    write(file, solid(3));
    rejects(load, "material ID");
    write(file, solid(3, 0, 1, 255));
    rejects(load, "material ID");
}

void overlays() {
    Scratch scratch;
    const auto root = scratch.path / "game", project = scratch.path / "studio", mod = scratch.path / "mod";
    write(root / key, solid(0));
    write(project / key, pattern(0));
    const auto fallback = [&](const Installation& game) {
        std::set<std::string> warnings;
        const MaterialMap base(game.require(path));
        const GroundPaint paint(game, path, base, 24, 40, 2, 5, warnings);
        expect(paint.used_materials() == 3 && paint.sample(1, 3).first_weight == weight(2, 6) &&
               paint.sample(24, 40).first_weight == weight(47, 79), "Lost the edited base paint");
        expect(warnings.size() == 1 && warnings.begin()->contains(key + "1"), "Missing paint fallback diagnostic");
    };
    fallback(Installation(root, {project}));
    write(root / (key + "1"), "obsolete stream");
    fallback(Installation(root, {project}));
    write(mod / (key + "1"), pattern(1));
    fallback(Installation(root, {project, mod}));

    // A complete replacement from one owner is authoritative, even when
    // its parent directories use different capitalization in the archive.
    write(project / key, solid(1, 255, 4));
    const auto level = project / "Data/Hill/Paint.BIN1";
    write(level, solid(2, 255, 4));
    const Installation game(root, {mod, project});
    const MaterialMap base(game.require(path));
    std::set<std::string> warnings;
    const GroundPaint paint(game, path, base, 8, 8, 2, 5, warnings);
    expect(paint.sample(0, 0).first == 2 && paint.used_materials() == 6 && warnings.empty(),
           "Failed to use matching overlay level or included the unused second ID");
    write(level, solid(2, 0, 3, 255));
    const GroundPaint zero_first(game, path, base, 8, 8, 2, 5, warnings);
    const auto raw = zero_first.sample_seam(0, 0);
    expect(raw.first == 2 && raw.first_weight == 0 && raw.second == 3 &&
           zero_first.used_materials() == 14,
           "A zero-weight first ID still supplies a transition base material");
}

void independent_weights() {
    Scratch scratch;
    const auto root = scratch.path / "game", overlay = scratch.path / "edited";
    write(root / key, solid(1));
    write(overlay / key, solid(0, 53, 1, 17));
    // Exercise independent weights in both authored base and coarse maps.
    // A zero secondary weight still means a solid corner with an unused ID.
    write(overlay / (key + "1"), solid(0, 0, 0xff, 0));
    const Installation game(root, {overlay});
    const MaterialMap base(game.require(path));
    std::set<std::string> warnings;
    const GroundPaint fine(game, path, base, 16, 16, 1, 2, warnings);
    const auto raw = fine.sample(0, 0);
    expect(raw.first == 0 && raw.second == 1 && raw.first_weight == 53 && raw.second_weight == 17 &&
           fine.used_materials() == 3, "The edited base map lost one of its independent weights");
    const auto pair = GroundPair::choose(raw, raw, raw, raw);
    expect(pair.base == 0 && pair.overlay == 1 && pair.weights(raw) == std::array<unsigned, 2>{53, 202},
           "Mixed shading must use the base weight and its complement, not the raw contact weights");
    const GroundPaint coarse(game, path, base, 8, 8, 2, 2, warnings);
    const auto solid = coarse.sample_seam(0, 0);
    expect(solid.first == 0 && solid.second == 0xff && solid.first_weight == 0 && solid.second_weight == 0 &&
           GroundPair::choose(solid, solid, solid, solid).weights(solid) == std::array<unsigned, 2>{256, 0} &&
           warnings.empty(), "A coarse solid corner must keep its raw weights and ignore the unused ID");
}
} // namespace

int main() try {
    levels();
    malformed();
    overlays();
    independent_weights();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
