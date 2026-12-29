#include "snow_crust.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>

namespace boarder {
namespace {
// Wobble FX Snow, snow/docs/snow/crystals.mjs, at 23a6b012003b0ae1994ba65cafcb7a7c25182bf7.
constexpr int size = snow_crust_size;
constexpr int pixels = size * size;
constexpr float clod_slope_range = 6.f;

std::uint8_t unorm(float value) {
    return static_cast<std::uint8_t>(255.f * std::clamp(value, 0.f, 1.f) + .5f);
}

std::uint8_t signed_unorm(float value) {
    return static_cast<std::uint8_t>(127.f * std::clamp(value, -1.f, 1.f) + 128.5f);
}

int wrapped_pixel(int coordinate) {
    return static_cast<unsigned>(coordinate) % size;
}

struct Point {
    float x, y, z;
    Point operator-(Point rhs) const { return {x - rhs.x, y - rhs.y, z - rhs.z}; }
    Point operator*(float scale) const { return {x * scale, y * scale, z * scale}; }
};
using Face = std::array<Point, 3>;

struct Rotation {
    Point x, y, z;
    Point apply(Point p) const {
        return {p.x * x.x + p.y * y.x + p.z * z.x,
                p.x * x.y + p.y * y.y + p.z * z.y,
                p.x * x.z + p.y * y.z + p.z * z.z};
    }
};

Rotation crystal_rotation(float tilt_x, float yaw, float tilt_z) {
    const float cx = std::cos(tilt_x), sx = std::sin(tilt_x);
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    const float cz = std::cos(tilt_z), sz = std::sin(tilt_z);
    // Upstream's YXZ Euler order, with the basis columns kept explicitly.
    return {{cy * cz + sy * sx * sz, cx * sz, -sy * cz + cy * sx * sz},
            {-cy * sz + sy * sx * cz, cx * cz, sy * sz + cy * sx * cz},
            {sy * cx, -sx, cy * cx}};
}

std::array<Face, 24> prism(float top, float bottom, float half_height, bool needle) {
    const auto turn = [needle](Point p) { return needle ? Point{-p.y, p.x, p.z} : p; };
    constexpr float h = .8660254037844386f;
    constexpr std::array<Point, 6> rim{{{0, 0, 1}, {h, 0, .5f}, {h, 0, -.5f},
                                       {0, 0, -1}, {-h, 0, -.5f}, {-h, 0, .5f}}};
    const auto at = [&](int i, float radius, float y) { return turn({rim[i].x * radius, y, rim[i].z * radius}); };
    const Point upper = turn({0, half_height, 0}), lower = turn({0, -half_height, 0});
    std::array<Face, 24> faces;
    for (int i = 0; i < 6; ++i) {
        const int next = (i + 1) % 6;
        const Point a = at(i, top, half_height), b = at(next, top, half_height);
        const Point c = at(i, bottom, -half_height), d = at(next, bottom, -half_height);
        faces[4 * i] = {a, c, b};
        faces[4 * i + 1] = {c, d, b};
        faces[4 * i + 2] = {upper, a, b};
        faces[4 * i + 3] = {lower, d, c};
    }
    return faces;
}

std::array<Face, 30> star() {
    std::array<Face, 30> faces;
    std::size_t next = 0;
    const auto bar = [&](float x, float z, float direction, float length, float width) {
        const float ex = std::cos(direction), ez = std::sin(direction);
        const float nx = -ez * width, nz = ex * width;
        faces[next++] = {{{x + nx, 0, z + nz}, {x - nx, 0, z - nz}, {x + ex * length, 0, z + ez * length}}};
    };
    constexpr float sixth = std::numbers::pi_v<float> / 3.f;
    for (int i = 0; i < 6; ++i) {
        const float angle = i * sixth, x = std::cos(angle), z = std::sin(angle);
        bar(0, 0, angle, 1.f, .13f);
        bar(x * .45f, z * .45f, angle - sixth, .38f, .07f);
        bar(x * .45f, z * .45f, angle + sixth, .38f, .07f);
        bar(x * .70f, z * .70f, angle - sixth, .24f, .07f);
        bar(x * .70f, z * .70f, angle + sixth, .24f, .07f);
    }
    return faces;
}

std::array<Face, 20> grain() {
    // The same unit icosahedron as Three's unrefined IcosahedronGeometry.
    constexpr float t = 1.618033988749895f;
    constexpr std::array<Point, 12> vertices{{{-1,t,0}, {1,t,0}, {-1,-t,0}, {1,-t,0}, {0,-1,t}, {0,1,t},
                                              {0,-1,-t}, {0,1,-t}, {t,0,-1}, {t,0,1}, {-t,0,-1}, {-t,0,1}}};
    constexpr std::array<std::array<int, 3>, 20> indices{{
        {0,11,5}, {0,5,1}, {0,1,7}, {0,7,10}, {0,10,11}, {1,5,9}, {5,11,4}, {11,10,2}, {10,7,6}, {7,1,8},
        {3,9,4}, {3,4,2}, {3,2,6}, {3,6,8}, {3,8,9}, {4,9,5}, {2,4,11}, {6,2,10}, {8,6,7}, {9,8,1}}};
    const float unit = 1.f / std::sqrt(1.f + t * t);
    std::array<Face, 20> faces;
    for (std::size_t i = 0; i < faces.size(); ++i)
        for (int j = 0; j < 3; ++j) faces[i][j] = vertices[indices[i][j]] * unit;
    return faces;
}

void stamp_face(std::vector<std::uint8_t>& tile, std::vector<float>& top, const Face& face,
                Rotation rotation, Point center, float scale) {
    const Point origin = rotation.apply(face[0]);
    const Point u = rotation.apply(face[1] - face[0]), v = rotation.apply(face[2] - face[0]);
    const Point normal{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
    if (normal.y == 0) return;
    const float texels = scale * size;
    const float x = center.x + origin.x * texels, z = center.z + origin.z * texels;
    const float ux = u.x * texels, uz = u.z * texels, vx = v.x * texels, vz = v.z * texels;
    const int first_x = static_cast<int>(std::ceil(std::min({x, x + ux, x + vx}) - .5f));
    const int last_x = static_cast<int>(std::floor(std::max({x, x + ux, x + vx}) - .5f));
    const int first_z = static_cast<int>(std::ceil(std::min({z, z + uz, z + vz}) - .5f));
    const int last_z = static_cast<int>(std::floor(std::max({z, z + uz, z + vz}) - .5f));
    if (first_x > last_x || first_z > last_z) return;

    // The highest projected triangle wins, like the upstream top-down depth pass.
    const float inverse = -1.f / (normal.y * texels);
    const float up = std::copysign(1.f, normal.y) /
                     std::sqrt(normal.x * normal.x + normal.y * normal.y + normal.z * normal.z);
    const std::uint8_t r = signed_unorm(normal.x * up), g = signed_unorm(normal.z * up);
    const float y = center.y + scale * origin.y, uy = scale * u.y, vy = scale * v.y;
    for (int row = first_z; row <= last_z; ++row) {
        const int start = wrapped_pixel(row) * size;
        const float dz = row + .5f - z;
        for (int col = first_x; col <= last_x; ++col) {
            const float dx = col + .5f - x;
            const float a = (dx * v.z - dz * v.x) * inverse, b = (dz * u.x - dx * u.z) * inverse;
            if (a < 0 || b < 0 || a + b > 1) continue;
            const float height = y + a * uy + b * vy;
            // Wrapping rasterized texels is equivalent to stamping the border copies.
            const int i = start + wrapped_pixel(col);
            if (height <= top[i]) continue;
            top[i] = height;
            tile[4 * i] = r;
            tile[4 * i + 1] = g;
            tile[4 * i + 2] = unorm(height * 16.f + .5f);
        }
    }
}

// Mulberry32 (Tommy Ettinger), the generator used to place upstream's crystals.
double crystal_random(std::uint32_t& seed) {
    seed += 0x6d2b79f5u;
    std::uint32_t t = (seed ^ (seed >> 15)) * (seed | 1u);
    t ^= t + (t ^ (t >> 7)) * (t | 61u);
    return (t ^ (t >> 14)) / 4294967296.0;
}

// Chris Wellons' lowbias32, used with the same cell hash and random sequence as the clod pass.
std::uint32_t scramble(std::uint32_t bits) {
    bits = (bits ^ (bits >> 16)) * 0x7feb352du;
    bits = (bits ^ (bits >> 15)) * 0x846ca68bu;
    return bits ^ (bits >> 16);
}

float clod_random(std::uint32_t& seed) {
    seed = scramble(seed + 0x9e3779b9u);
    return (seed >> 8) * (1.f / 16777216.f);
}

struct Clod {
    float x, z;
    float cosine, sine, stretch, height, slant;
    bool block;

    float at(float sample_x, float sample_z) const {
        const float dx = sample_x - x, dz = sample_z - z;
        const float u = (cosine * dx + sine * dz) * stretch, v = cosine * dz - sine * dx;
        if (block) {
            const float edge = (1.f - std::max(std::abs(u), std::abs(v)) / .86f) / .16f;
            if (edge <= 0) return 0;
            const float t = std::min(edge, 1.f);
            return height * (t * t * (3.f - 2.f * t)) * (.82f + slant * (u + v));
        }
        const float dome = 1.f - (u * u + v * v);
        return dome > 0 ? height * std::pow(dome, .42f) : 0.f;
    }
};

Clod make_clod(int x, int z, int across, int salt) {
    const auto key = [&](int coordinate) { return static_cast<std::uint32_t>((coordinate + across) % across + salt); };
    std::uint32_t seed = scramble(key(x) + scramble(key(z) + 0x9e3779b9u));
    const float center_x = x + .1f + .8f * clod_random(seed);
    const float center_z = z + .1f + .8f * clod_random(seed);
    const float radius_roll = clod_random(seed), radius = .24f + .62f * radius_roll * radius_roll;
    const float stretch = .7f + .6f * clod_random(seed);
    const float angle = 6.283f * clod_random(seed);
    const float tall = .35f + .65f * clod_random(seed);
    const float slant = .5f * (clod_random(seed) - .5f);
    return {center_x, center_z, std::cos(angle) / radius, std::sin(angle) / radius,
            stretch, tall * radius, slant, clod_random(seed) < .7f};
}

void add_clod_layer(std::vector<float>& heap, int across, int salt, float offset, float weight) {
    // Precompute each hashed cell once, plus a one-cell periodic halo for the 3x3 lookups.
    const int span = across + 2;
    std::vector<Clod> cells;
    cells.reserve(span * span);
    for (int z = -1; z <= across; ++z)
        for (int x = -1; x <= across; ++x) cells.push_back(make_clod(x, z, across, salt));

    struct Sample { float position; int cell; };
    std::array<Sample, size> axis;
    for (int i = 0; i < size; ++i) {
        float position = ((i + .5f) / size + offset) * across;
        if (position >= across) position -= across;
        axis[i] = {position, static_cast<int>(position)};
    }
    auto dst = heap.begin();
    for (const auto& z : axis) {
        for (const auto& x : axis) {
            float top = 0;
            const Clod* row = cells.data() + z.cell * span + x.cell;
            for (int dz = 0; dz < 3; ++dz) {
                const Clod* neighbors = row + dz * span;
                for (int dx = 0; dx < 3; ++dx) top = std::max(top, neighbors[dx].at(x.position, z.position));
            }
            *dst++ += weight * top;
        }
    }
}
} // namespace

std::vector<std::uint8_t> snow_crystals() {
    std::vector<std::uint8_t> tile(4 * pixels);
    std::vector<float> top(pixels, std::numeric_limits<float>::lowest());
    for (int i = 0; i < pixels; ++i) {
        tile[4 * i] = tile[4 * i + 1] = 128;
        tile[4 * i + 2] = unorm(.3f);
        tile[4 * i + 3] = 255;
    }
    std::uint32_t seed = 7;
    const auto pile = [&](const auto& shape, int count, double small, double large) {
        for (int i = 0; i < count; ++i) {
            const float x = crystal_random(seed) * size, z = crystal_random(seed) * size;
            const float y = (crystal_random(seed) - .5) * .022;
            const float scale = small + (large - small) * std::pow(crystal_random(seed), 2.2);
            const float tilt_x = (crystal_random(seed) - .5) * 2.1;
            const float yaw = crystal_random(seed) * 6.283;
            const float tilt_z = (crystal_random(seed) - .5) * 2.1;
            const Rotation rotation = crystal_rotation(tilt_x, yaw, tilt_z);
            for (const auto& face : shape) stamp_face(tile, top, face, rotation, {x, y, z}, scale);
            crystal_random(seed); // Keep the upstream, hand-picked placement sequence.
        }
    };
    pile(prism(1, 1, .08f, false), 2600, .0036, .0100);
    pile(star(), 1900, .0055, .0130);
    pile(prism(.13f, .10f, 1, true), 2400, .0040, .0100);
    pile(grain(), 5200, .0016, .0042);
    return tile;
}

std::vector<std::uint8_t> snow_clods() {
    std::vector<float> height(pixels);
    add_clod_layer(height, 22, 0, 0, .62f);
    add_clod_layer(height, 47, 91, .37f, .34f);
    add_clod_layer(height, 103, 517, .11f, .19f);
    add_clod_layer(height, 219, 41, 0, .10f);

    constexpr float gradient = size / 1.1f * .03f / clod_slope_range;
    std::vector<std::uint8_t> tile(4 * pixels);
    for (int z = 0; z < size; ++z) {
        const int row = z * size, next_row = wrapped_pixel(z + 1) * size;
        for (int x = 0; x < size; ++x) {
            const int i = row + x;
            const float here = height[i];
            tile[4 * i] = signed_unorm((height[row + wrapped_pixel(x + 1)] - here) * gradient);
            tile[4 * i + 1] = signed_unorm((height[next_row + x] - here) * gradient);
            tile[4 * i + 2] = unorm(here);
            tile[4 * i + 3] = 255;
        }
    }
    return tile;
}
} // namespace boarder
