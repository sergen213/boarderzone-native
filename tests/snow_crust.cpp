#include "snow_crust.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
constexpr int size = snow_crust_size;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

const std::uint8_t* texel(const std::vector<std::uint8_t>& tile, int x, int z) {
    return tile.data() + 4 * ((z % size) * size + x % size);
}

struct Sample { int x, z; std::array<int, 3> rgb; };

void reference_sample(const std::vector<std::uint8_t>& tile, const Sample& sample, const char* message) {
    const auto* pixel = texel(tile, sample.x, sample.z);
    for (int channel = 0; channel < 3; ++channel)
        require(std::abs(pixel[channel] - sample.rgb[channel]) <= 1, message);
}

void crystal_pile() {
    const auto tile = snow_crystals();
    require(tile.size() == 4 * size * size, "Crystal deposit is not a complete RGBA8 tile");
    require(tile == snow_crystals(), "Crystal placement changes between builds");
    // Interior samples of the pinned upstream pile, away from face boundaries:
    // plates, branched stars, needles and grains, each with an edge copy.
    constexpr Sample faces[] = {
        {126, 97, {183, 180, 116}}, {175, 510, {187, 170, 99}},
        {179, 216, {24, 103, 104}}, {510, 498, {119, 166, 117}},
        {401, 478, {123, 88, 156}}, {0, 180, {147, 160, 142}},
        {436, 416, {127, 103, 99}}, {511, 447, {38, 110, 116}},
    };
    for (const auto& face : faces)
        reference_sample(tile, face, "Crystal shape, placement or wrapped depth differs from the source pile");

    int old_snow = 0;
    for (int z = 0; z < size; ++z) {
        for (int x = 0; x < size; ++x) {
            const auto* p = texel(tile, x, z);
            const float nx = (p[0] - 128) / 127.f, nz = (p[1] - 128) / 127.f;
            require(nx * nx + nz * nz <= 1.012f, "Crystal slope is not a projected unit normal");
            require(p[3] == 255, "Crystal texel is transparent");
            if (nx == 0 && nz == 0 && p[2] == 77) ++old_snow;
        }
    }
    require(old_snow > size * size / 2 && old_snow < size * size * 4 / 5,
            "Crystal coverage no longer leaves pockets of older snow");

    // Pixels either side of a wrap with the same face normal must keep the
    // plane's height gradient, not reset or reverse it at the tile border.
    for (int axis = 0; axis < 2; ++axis) {
        int continuous = 0, candidates = 0;
        for (int i = 0; i < size; ++i) {
            const auto* p = axis == 0 ? texel(tile, size - 1, i) : texel(tile, i, size - 1);
            const auto* q = axis == 0 ? texel(tile, 0, i) : texel(tile, i, 0);
            if (p[0] != q[0] || p[1] != q[1] || (p[0] == 128 && p[1] == 128)) continue;
            const float nx = (p[0] - 128) / 127.f, nz = (p[1] - 128) / 127.f;
            const float up_squared = 1.f - nx * nx - nz * nz;
            if (up_squared < .2f) continue; // Quantized, nearly edge-on faces are ill-conditioned.
            const float step = -(axis == 0 ? nx : nz) / std::sqrt(up_squared) * (16.f * 255.f / size);
            ++candidates;
            if (std::abs(q[2] - p[2] - step) < 1.35f) ++continuous;
        }
        require(candidates > 30 && continuous * 10 >= candidates * 9,
                "Crystal faces do not continue cleanly across a tile seam");
    }
}

void clod_heap() {
    const auto tile = snow_clods();
    require(tile.size() == 4 * size * size, "Clod pile is not a complete RGBA8 tile");
    require(tile == snow_clods(), "Clod placement changes between builds");
    constexpr Sample samples[] = {
        {57, 95, {118, 128, 66}}, {412, 369, {130, 131, 31}},
        {511, 217, {112, 118, 62}}, {101, 511, {109, 109, 132}},
        {511, 511, {154, 135, 40}}, {0, 0, {146, 127, 47}},
    };
    for (const auto& sample : samples)
        reference_sample(tile, sample, "Clod heap differs from the source pile or its periodic border");

    constexpr float gain = size / 1.1f * .03f / 255.f;
    int steepest = 0;
    for (int z = 0; z < size; ++z) {
        for (int x = 0; x < size; ++x) {
            const auto* p = texel(tile, x, z);
            const int right = texel(tile, x + 1, z)[2] - p[2];
            const int down = texel(tile, x, z + 1)[2] - p[2];
            const int dx = p[0] - 128, dz = p[1] - 128;
            constexpr float unpack = 6.f / 127.f;
            // Allow one height bin and half a slope bin of rounding, also at both seams.
            require(std::abs(dx * unpack - right * gain) < .08f && std::abs(dz * unpack - down * gain) < .08f,
                    "Clod gradient does not track the wrapped height tile");
            require(p[3] == 255, "Clod texel is transparent");
            steepest = std::max({steepest, std::abs(dx), std::abs(dz)});
        }
    }
    require(steepest > 106 && steepest < 127, "Clod encoding flattened or clipped steep edges");
}
} // namespace

int main() {
    try {
        crystal_pile();
        clod_heap();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
