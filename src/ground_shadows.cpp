#include "ground_shadows.hpp"
#include "installation.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace boarder {
namespace {
constexpr std::uint64_t max_shadow_samples = 4 * 1024 * 1024;

std::uint32_t receiver_index(float position, float inverse_spacing, std::uint32_t count) {
    // G 100cb6d8..100cb6fd: store the shifted coordinate as float, then
    // round to a signed dword. Invalid conversions yield INT_MIN before
    // clamping, so even positive overflow must select the first control.
    const auto cell = std::nearbyint(float(double(position) * inverse_spacing - .5));
    if (!(cell > 0 && cell < 0x1p31f)) return 0;
    return std::min(std::uint32_t(cell), count - 1);
}
}

std::optional<ShadowBake> GroundShadows::begin_bake(const HeightField& grid, glm::vec3 towards_sun) {
    if (!bake_allowed_ || !depth_.empty()) return std::nullopt;
    const auto count = std::uint64_t(width_) * height_;
    if (!count || count > max_shadow_samples) throw std::runtime_error("Invalid generated shadow map dimensions");
    depth_.resize(count);
    return ShadowBake(grid, towards_sun, width_, height_, depth_);
}

float GroundShadows::visibility(float x, float z) const {
    // G 10048010: round to the nearest two-metre sample, then require all four neighbours.
    const auto column = std::nearbyint(x * 0.5f);
    const auto row = std::nearbyint(z * 0.5f);
    if (!(column >= 0 && row >= 0 && column + 1 < width_ && row + 1 < height_)) return 0;
    if (depth_.empty()) return 1;
    const auto i = unsigned(row) * width_ + unsigned(column);
    return 1.f - (depth_[i] + depth_[i + 1] + depth_[i + width_] + depth_[i + width_ + 1]) / 1024.f;
}

float GroundShadows::volume_visibility(const HeightField& grid, float x, float y, float z) const {
    // G 10047f70, 100cb6d0: one clamped control, not the spline surface.
    const float scale = 1.f / grid.spacing;
    const auto col = receiver_index(x, scale, grid.columns);
    const auto row_index = receiver_index(z, scale, grid.rows);
    const float ground = grid.heights[row_index * grid.columns + col];
    // The original scales Y (not the difference) in this test. Preserve the
    // x87 intermediate at the cutoff and the separate one-byte height test.
    // G 10047fa5 tests C0: an unordered comparison also takes the filter.
    if (!(ground - double(.1f) * y >= .5)) return visibility(x, z);
    const auto column = std::nearbyint(x * .5f);
    const auto row = std::nearbyint(z * .5f);
    unsigned depth = 0;
    if (!depth_.empty() && column >= 0 && column < width_ && row >= 0 && row < height_)
        depth = depth_[unsigned(row) * width_ + unsigned(column)];
    return ground - double(.1f) * depth > y ? 1.f : 0.f;
}

GroundShadows read_ground_shadows(const Installation& game, const HeightField& grid, const std::string& resource,
                                  std::set<std::string>& warnings) {
    const auto name = resource_key(resource + ".bin");
    // Both editions store the reciprocal as a float (G 100cb610), then
    // divide by it before truncation (10047b4c..10047b94). Multiplying by
    // spacing instead can add a column or row on custom courses.
    const float inverse_spacing = 1.f / grid.spacing;
    const auto dimension = [&](std::uint32_t samples) {
        const double size = samples * 0.5 / inverse_spacing;
        if (!(size >= 0 && size <= std::numeric_limits<std::uint32_t>::max()))
            throw std::runtime_error("Invalid ground shadow dimensions: " + name);
        return static_cast<std::uint32_t>(size);
    };
    GroundShadows shadows;
    shadows.width_ = dimension(grid.columns);
    shadows.height_ = dimension(grid.rows);

    // G 10047cb7..10047d50 clears both absent and incompatible maps. Enter's
    // second probe (1004b8a0) checks only whether the file opens, not its header.
    // The original output stream (1004b5d0) must open before casting.
    // Keep its missing-parent gate without writing to the installation.
    const auto entry = game.files().find(name);
    std::ifstream file;
    if (entry != game.files().end()) file.open(entry->second, std::ios::binary);
    if (!file.is_open()) {
        warnings.insert("Missing baked ground shadows: " + name);
        const auto slash = name.rfind('/');
        const auto parent = slash == name.npos ? std::string_view{} : std::string_view(name).substr(0, slash);
        shadows.bake_allowed_ = game.contains_directory(parent);
        return shadows;
    }
    // G 10047cd4 checks the version before reading dimensions. Require each
    // word needed for that decision to be complete, unlike the unchecked reads.
    const auto read_word = [&] {
        std::uint32_t value;
        if (!file.read(reinterpret_cast<char*>(&value), sizeof(value)))
            throw std::runtime_error("Truncated shadow header: " + name);
        if constexpr (std::endian::native == std::endian::big) return std::byteswap(value);
        return value;
    };
    if (read_word() != 1) {
        warnings.insert("Ignoring baked ground shadows of an unsupported version: " + name);
        return shadows;
    }
    if (read_word() != shadows.width_ || read_word() != shadows.height_) {
        warnings.insert("Ignoring baked ground shadows of the wrong dimensions: " + name);
        return shadows;
    }
    // G 10047d25 reads only the grid bytes, ignoring any suffix. Reject a
    // short payload instead of letting unread samples retain undefined data.
    const auto count = std::uint64_t(shadows.width_) * shadows.height_;
    if (!count || count > max_shadow_samples)
        throw std::runtime_error("Invalid baked shadow map: " + name);
    shadows.depth_.resize(count);
    if (!file.read(reinterpret_cast<char*>(shadows.depth_.data()), count))
        throw std::runtime_error("Truncated baked shadow map: " + name);
    return shadows;
}
} // namespace boarder
