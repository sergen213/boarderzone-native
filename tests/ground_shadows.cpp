#include "ground_shadows.hpp"
#include "installation.hpp"
#include "mesh_lighting.hpp"

#include <fstream>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
const boarder::HeightField grid{7, 9, 1, std::vector<float>(63)}; // Truncate to 3 by 4, not 4 by 5.

struct Fixture {
    fs::path root = fs::temp_directory_path() / ("boarderzone-shadows-" + std::to_string(std::random_device{}()));

    Fixture() {
        if (!fs::create_directory(root)) throw std::runtime_error("Cannot create shadow fixture");
    }
    ~Fixture() {
        std::error_code error;
        fs::remove_all(root, error);
    }

    void write(std::initializer_list<std::uint32_t> words, std::initializer_list<int> bytes = {}) const {
        std::ofstream output(root / "Shade.BIN", std::ios::binary);
        output.exceptions(std::ios::badbit | std::ios::failbit);
        for (auto word : words)
            for (unsigned shift = 0; shift < 32; shift += 8) output.put(static_cast<char>(word >> shift));
        for (int byte : bytes) output.put(static_cast<char>(byte));
    }

    boarder::GroundShadows load(std::set<std::string>& warnings, const boarder::HeightField& field = grid,
                               const std::string& resource = "shade") const {
        return boarder::read_ground_shadows(boarder::Installation(root), field, resource, warnings);
    }
};

void edges(const boarder::GroundShadows& shadows) {
    if (shadows.visibility(3, 0) != 0 || shadows.visibility(0, 6) != 0 ||
        shadows.visibility(-1.1f, 0) != 0 || shadows.visibility(0, -2) != 0 ||
        shadows.visibility(std::numeric_limits<float>::quiet_NaN(), 0) != 0 ||
        shadows.visibility(0, std::numeric_limits<float>::infinity()) != 0)
        throw std::runtime_error("Out-of-grid shadow samples admitted sunlight");
}

const glm::vec3 towards_sun{.6f, -.8f, 0};

void unavailable(const Fixture& fixture, bool should_bake, const std::string& resource = "shade") {
    std::set<std::string> warnings;
    auto shadows = fixture.load(warnings, grid, resource);
    if (warnings.empty() || shadows.visibility(0, 0) != 1 || shadows.visibility(2, 5) != 1)
        throw std::runtime_error("Unavailable shadows did not warn and clear the expected grid");
    edges(shadows);
    if (shadows.generated()) throw std::runtime_error("Reported a generated grid before baking");
    auto bake = shadows.begin_bake(grid, {0, -1, 0});
    if (bake.has_value() != should_bake || shadows.generated() != should_bake || shadows.begin_bake(grid, towards_sun))
        throw std::runtime_error("Only a missing map with an existing parent should produce a shadow writer");
    if (shadows.visibility(0, 0) != 1 || shadows.visibility(2, 5) != 1)
        throw std::runtime_error("New shadow grid did not start clear");
    if (bake) {
        // Vertical rays from this small elevated caster hit only the last
        // depth byte. The last complete neighbourhood should include it.
        bake->triangle({4, -4, 6}, {3.75f, -4, 6}, {4, -4, 5.75f});
        if (shadows.visibility(2, 4) != 1.f - 255.f / 1024 || shadows.visibility(0, 4) != 1 ||
            shadows.visibility(2, 2) != 1)
            throw std::runtime_error("Generated shadows did not reach the expected in-memory sample");
    }
    edges(shadows);
}

void missing_parent(const Fixture& fixture) {
    const auto course = fixture.root / "COURSE";
    fs::create_directory(course);
    const std::string resource = "course\\morning\\shade";
    unavailable(fixture, false, resource);

    const auto parent = course / "MoRNiNg";
    fs::create_directory(parent);
    unavailable(fixture, true, resource);
    if (!fs::is_empty(parent))
        throw std::runtime_error("Generated a shadow file in the installation");
}

void reciprocal_spacing(const Fixture& fixture) {
    // 1 / 1.5 rounds upwards in the field. Dividing half the control counts
    // by this value produces just under 3 and 6, truncated to 2 and 5.
    const boarder::HeightField field{4, 8, 1.5f, std::vector<float>(32)};
    fixture.write({1, 2, 5}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 255});
    std::set<std::string> warnings;
    auto shadows = fixture.load(warnings, field);
    if (!warnings.empty() || shadows.visibility(0, 6) != 1.f - 255.f / 1024 ||
        shadows.visibility(2, 6) != 0 || shadows.visibility(0, 8) != 0)
        throw std::runtime_error("Shadow dimensions lost the rounded reciprocal of the control spacing");
}

void oversized_missing(const Fixture& fixture) {
    const boarder::HeightField field{2048, 2049, 2, {}};
    std::set<std::string> warnings;
    auto shadows = fixture.load(warnings, field);
    try {
        shadows.begin_bake(field, towards_sun);
    } catch (const std::runtime_error&) {
        if (!shadows.generated()) return;
    }
    throw std::runtime_error("Allowed an oversized generated shadow map");
}

void control_rounding(const boarder::GroundShadows& shadows) {
    const auto sample = [&shadows](unsigned columns, unsigned rows, float spacing) {
        boarder::HeightField field{columns, rows, spacing, std::vector<float>(columns * rows, -10.f)};
        field.heights[columns + 1] = 1;
        return shadows.volume_visibility(field, spacing, 0, spacing);
    };
    // Both products round to 1 as floats. After the half-cell shift the
    // first is just above .5, while the second rounds to exactly .5.
    if (sample(7, 10, .875f) != 1 || sample(9, 11, .75f) != 1.f - 447.f / 1024)
        throw std::runtime_error("Volume sampled the wrong control at a fractional grid boundary");
}

void receiver_limits(const boarder::GroundShadows& shadows) {
    boarder::HeightField field{7, 9, 1, std::vector<float>(63, -10.f)};
    // Only control zero reaches the one-byte test. Off-map depth is zero,
    // whereas the four-byte filter returns no light beyond the map.
    field.heights[0] = .5f;
    constexpr float last_signed = 0x1.fffffep30f;
    constexpr float overflow = 0x1p31f;
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    if (shadows.volume_visibility(field, last_signed, 0, 0) != 0 ||
        shadows.volume_visibility(field, 0, 0, last_signed) != 0 ||
        shadows.volume_visibility(field, overflow, 0, 0) != 1 ||
        shadows.volume_visibility(field, 0, 0, overflow) != 1 ||
        shadows.volume_visibility(field, nan, 0, 0) != 1)
        throw std::runtime_error("Volume clamped a control before signed conversion");
    if (shadows.volume_visibility(field, 0, nan, 0) != 1.f - 447.f / 1024)
        throw std::runtime_error("Unordered receiver height skipped the ground filter");
}

void volumes(const boarder::GroundShadows& shadows) {
    boarder::HeightField field{7, 9, 1, std::vector<float>(63, -10.f)};
    // The low part of the course uses the four-byte ground sampler.
    if (shadows.volume_visibility(field, 0, -11, 0) != 1.f - 447.f / 1024)
        throw std::runtime_error("Volume skipped filtered ground visibility");
    // At x=2 the clamped control lookup rounds 1.5 to 2. The single
    // depth byte there is 64, so the shadow ends 6.4 units above ground.
    field.heights[2] = 1;
    if (shadows.volume_visibility(field, 2, -5, 0) != 0 ||
        shadows.volume_visibility(field, 2, -6, 0) != 1)
        throw std::runtime_error("Volume height test used the wrong control, depth or scale");
    // The last byte is available to the height test, even though the
    // filtered lookup cannot gather a complete neighbourhood there.
    field.heights[6 * field.columns + 4] = 1;
    if (shadows.volume_visibility(field, 4, -20, 6) != 0 ||
        shadows.volume_visibility(field, 4, -26, 6) != 1)
        throw std::runtime_error("Volume used the ground filter's narrower bounds");

    const std::array positions{glm::vec3(0, -6, 0), glm::vec3(2, -5, 2)};
    const boarder::MeshShadowVolume volume(shadows, field, positions);
    const float near_left = 1.f - 447.f / 1024;
    const float far_left = 1.f - 641.f / 1024;
    const float far_right = 1.f - 767.f / 1024;
    if (volume.visibility({0, -6, 0}) != far_left || volume.visibility({0, -5, 2}) != near_left ||
        volume.visibility({2, -5, 0}) != 0 || volume.visibility({2, -5, 2}) != 1 ||
        volume.visibility({1, -5.5f, 1}) != (near_left + far_left + far_right + .5f) * .25f)
        throw std::runtime_error("Volume lost the original corner order or interpolation");
    // At these fractional coordinates, rounding both slices or neither
    // gives 0x1.f5cedap-2 instead of the batch path's first-slice spill.
    if (volume.visibility({.2f, -5.2f, .3f}) != 0x1.f5ced8p-2f)
        throw std::runtime_error("Volume rounded the wrong shadow slice before blending across X");
    const boarder::MeshShadowVolume point(shadows, field, std::span(positions).first(1));
    if (point.visibility(positions.front()) != near_left)
        throw std::runtime_error("Collapsed volume axes did not retain the sampled light");
}

void malformed(const Fixture& fixture, const boarder::HeightField& field = grid) {
    std::set<std::string> warnings;
    try {
        fixture.load(warnings, field);
    } catch (const std::runtime_error&) {
        return;
    }
    throw std::runtime_error("Accepted malformed baked ground shadows");
}
} // namespace

int main() try {
    const Fixture fixture;
    unavailable(fixture, true);
    oversized_missing(fixture);
    if (!fs::is_empty(fixture.root)) throw std::runtime_error("Generated missing shadows in the installation");
    missing_parent(fixture);
    reciprocal_spacing(fixture);
    fixture.write({2, 3, 4}, {255, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 255});
    unavailable(fixture, false);
    fixture.write({1, 2, 4}, {255, 0, 0, 0, 0, 0, 0, 255});
    unavailable(fixture, false);
    fixture.write({1, 3, 3}, {255, 0, 0, 0, 0, 0, 0, 0, 255});
    unavailable(fixture, false);
    fixture.write({1, 4, 3});
    unavailable(fixture, false);
    // A complete incompatible field takes priority over later missing fields.
    fixture.write({2});
    unavailable(fixture, false);
    fixture.write({1, 2});
    unavailable(fixture, false);
    fixture.write({}, {1, 0, 0});
    malformed(fixture);
    fixture.write({1});
    malformed(fixture);
    fixture.write({1, 3});
    malformed(fixture);
    fixture.write({1, 3, 4}, {0, 1, 2});
    malformed(fixture);
    fixture.write({1, 2048, 2049});
    fs::resize_file(fixture.root / "Shade.BIN", 12 + 2048 * 2049);
    malformed(fixture, {2048, 2049, 2, {}});

    // The grid is authoritative even when the file has extra trailing bytes.
    fixture.write({1, 3, 4}, {0, 64, 1, 128, 255, 2, 3, 255, 255, 4, 255, 255, 17, 221});
    std::set<std::string> warnings;
    auto shadows = fixture.load(warnings);
    if (shadows.begin_bake(grid, towards_sun) || shadows.generated())
        throw std::runtime_error("Replaced a valid baked shadow map");
    edges(shadows);
    control_rounding(shadows);
    receiver_limits(shadows);
    volumes(shadows);
    if (!warnings.empty() || shadows.visibility(-1, 1) != 1.f - 447.f / 1024 ||
        shadows.visibility(1.1f, 0) != 1.f - 322.f / 1024 || shadows.visibility(2, 5) != 1.f / 256)
        throw std::runtime_error("Incorrect rounding, stride or attenuation of baked shadows");
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
