#include "installation.hpp"
#include "shadow_bake.hpp"

#include <algorithm>
#include <array>
#include <iostream>
#include <stdexcept>

int main() try {
    using namespace boarder;
    const HeightField ground{16, 16, 2, std::vector<float>(256, 0.f)};
    std::array<std::uint8_t, 256> depth{};
    ShadowBake bake(ground, {0, -1, 0}, 16, 16, depth);
    const glm::vec3 left{2, -3, 2}, right{24, -3, 2}, bottom{2, -3, 24};
    bake.triangle(left, left, left);
    if (std::ranges::any_of(depth, [](auto value) { return value != 0; }))
        throw std::runtime_error("Collapsed triangle left a mark");
    bake.triangle(left, right, bottom);
    if (depth[16 + 6] != 255 || depth[16 * 6 + 1] != 255 || depth[16 * 6 + 7] != 255)
        throw std::runtime_error("Caster lost a projected edge");
    if (depth[16 * 4 + 4] || depth[16 * 12 + 12])
        throw std::runtime_error("Caster filled its interior or projected beyond its bounds");
    try {
        bake.triangle({1e20f, -3, 2}, left, right);
    } catch (const std::runtime_error&) {
        return 0;
    }
    throw std::runtime_error("Unbounded edge accepted");
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
