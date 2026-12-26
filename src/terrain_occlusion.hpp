#pragma once
#include "installation.hpp"

#include <algorithm>
#include <cmath>
#include <glm/geometric.hpp>
#include <glm/vec3.hpp>

namespace boarder {
// One course-wide field, shared by all chunks and discarded after mesh upload.
class TerrainOcclusion {
public:
    explicit TerrainOcclusion(const HeightField& grid)
        : columns_(grid.columns), rows_(grid.rows), spacing_(grid.spacing) {
        // Keep both outer controls even when the last interval is shorter.
        const auto samples = [&](unsigned count) { return (count - 1 + stride_ - 1) / stride_ + 1; };
        while (std::size_t(samples(columns_)) * samples(rows_) > 512 * 1024) stride_ *= 2;
        width_ = samples(columns_);
        const auto height = samples(rows_);
        visibility_.reserve(width_ * height);
        for (unsigned row = 0; row < height; ++row) {
            const unsigned z = std::min(row * stride_, rows_ - 1);
            for (unsigned column = 0; column < width_; ++column) {
                const unsigned x = std::min(column * stride_, columns_ - 1);
                visibility_.push_back(sky_visibility(grid, x, z));
            }
        }
    }

    float visibility(float world_x, float world_z) const {
        const auto x = interval(world_x, columns_);
        const auto z = interval(world_z, rows_);
        const auto across = [&](unsigned row) {
            const auto start = row * width_;
            return std::lerp(visibility_[start + x.first], visibility_[start + x.second], x.fraction);
        };
        return std::lerp(across(z.first), across(z.second), z.fraction);
    }

private:
    struct Interval {
        unsigned first, second;
        float fraction;
    };

    Interval interval(float world, unsigned count) const {
        // The spline's middle control at world cell i is height sample i - 1.
        const float position = std::clamp(world / spacing_ - 1.f, 0.f, float(count - 1));
        const unsigned first = unsigned(position) / stride_;
        const unsigned start = first * stride_;
        const unsigned length = std::min(stride_, count - 1 - start);
        if (!length) return {first, first, 0};
        return {first, first + 1, (position - start) / length};
    }

    static float sky_visibility(const HeightField& grid, int x, int z) {
        // Use doubles through the squared projections: Alpine's last row can
        // contain finite control heights whose squares overflow a float.
        const auto height = [&](int column, int row) -> double {
            return grid.heights[row * grid.columns + column];
        };
        const int left = std::max(x - 1, 0), right = std::min(x + 1, int(grid.columns) - 1);
        const int top = std::max(z - 1, 0), bottom = std::min(z + 1, int(grid.rows) - 1);
        // +Y is down. A one-sided derivative at an edge keeps a planar
        // mountainside tangent to every sightline, even at the course limits.
        const glm::dvec3 normal((height(right, z) - height(left, z)) / std::max(1, right - left),
                                -grid.spacing,
                                (height(x, bottom) - height(x, top)) / std::max(1, bottom - top));
        const double center = height(x, z);
        double blocked = 0;
        for (int dz = -1; dz <= 1; ++dz) {
            for (int dx = -1; dx <= 1; ++dx) {
                if (!dx && !dz) continue;
                double horizon = 0;
                for (int step : {1, 2, 3, 4, 6, 8, 12, 16}) {
                    const int column = x + dx * step, row = z + dz * step;
                    if (unsigned(column) >= grid.columns || unsigned(row) >= grid.rows) break;
                    const double distance = double(grid.spacing) * step;
                    const glm::dvec3 ray(dx * distance, height(column, row) - center, dz * distance);
                    const double above = glm::dot(normal, ray);
                    if (above > 0) horizon = std::max(horizon, above * above / glm::dot(ray, ray));
                }
                blocked += horizon;
            }
        }
        // Cosine-weighted obstruction is sin²(horizon) in each of eight
        // directions. Normalize once and retain half the ambient for snow bounce.
        return float(1.0 - 0.5 * blocked / (8.0 * glm::dot(normal, normal)));
    }

    unsigned columns_, rows_, width_, stride_ = 1;
    float spacing_;
    std::vector<float> visibility_;
};
} // namespace boarder
