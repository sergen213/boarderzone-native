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

    // The diagonal's squared length rounds to 49 only when one Z factor
    // retains the subtraction precision. Three steps from low land just
    // below z=3; walking the opposite way lands just above it.
    const glm::vec3 high{7.6f, -3, 5.4f}, low{2, -3, 1.2f}, corner{7.6f, -3, 1.2f};
    depth.fill(0);
    bake.triangle(high, low, corner);
    if (depth[16 * 2 + 2] || depth[16 * 2 + 3] != 255)
        throw std::runtime_error("Forward edge crossed the texel boundary too early");
    depth.fill(0);
    bake.triangle(low, high, corner);
    if (depth[16 * 2 + 2] != 255)
        throw std::runtime_error("Reversed edge missed its boundary texel");

    // The fifth step on this 3-4-5 edge reaches just beyond z=9. The
    // exact vertex itself rounds to row 4, so it cannot supply this mark.
    depth.fill(0);
    bake.triangle({4, -3, 9}, {1, -3, 5}, {1, -3, 9});
    if (depth[16 * 5 + 2] != 255)
        throw std::runtime_error("Caster lost its final accumulated edge sample");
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
