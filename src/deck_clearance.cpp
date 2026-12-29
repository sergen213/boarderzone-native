#include "deck_clearance.hpp"

#include <algorithm>

namespace boarder {
namespace {
// The Village Ramp observation bounds the actual vertex penetration by
// 39.90 - 5.06 = 34.84 mm. Clear that range fully; do not try to rescue
// substantially buried geometry. These are presentation limits, not physics.
constexpr float full_depth = .04f, ignored_depth = .08f;
constexpr float full_distance = 12.f, ignored_distance = 24.f;

struct Footprint {
    glm::vec2 low, high;

    bool overlaps(glm::vec2 other_low, glm::vec2 other_high) const {
        return low.x <= other_high.x && high.x >= other_low.x &&
               low.y <= other_high.y && high.y >= other_low.y;
    }
    bool contains(glm::vec2 point) const { return overlaps(point, point); }
};

struct Sample {
    glm::vec3 position;
    bool covered;
};

glm::vec2 xz(glm::vec3 point) { return {point.x, point.z}; }

double cross(glm::dvec2 a, glm::dvec2 b) { return a.x * b.y - a.y * b.x; }

float fade(float progress) { return 1.f - progress * progress * (3.f - 2.f * progress); }
} // namespace

float deck_clearance_lift(std::span<const hr::render::Vertex> deck, const glm::mat4& deck_to_world,
                          std::span<const hr::render::Vertex> near_ground,
                          std::span<const DeckTerrainSlab> slabs, glm::vec3 eye) {
    if (deck.empty() || slabs.empty()) return 0;
    const auto offset = glm::vec3(deck_to_world[3]) - eye;
    const float distance_squared = glm::dot(offset, offset);
    constexpr float full_squared = full_distance * full_distance, ignored_squared = ignored_distance * ignored_distance;
    if (distance_squared >= ignored_squared) return 0;

    double deepest = 0;
    // Transform each source vertex once. Most decks fit in one batch; larger
    // authored decks still work without resizing a buffer or keeping history.
    std::array<Sample, 64> storage;
    while (!deck.empty()) {
        const auto batch = std::span(storage).first(std::min(storage.size(), deck.size()));
        const auto first = glm::vec3(deck_to_world * glm::vec4(deck.front().position, 1.f));
        Footprint footprint{xz(first), xz(first)};
        batch.front() = {first, false};
        for (std::size_t i = 1; i < batch.size(); ++i) {
            const auto point = glm::vec3(deck_to_world * glm::vec4(deck[i].position, 1.f));
            batch[i] = {point, false};
            footprint.low = glm::min(footprint.low, xz(point));
            footprint.high = glm::max(footprint.high, xz(point));
        }
        deck = deck.subspan(batch.size());

        for (const auto& slab : slabs) {
            if (!footprint.overlaps(slab.low, slab.high)) continue;
            for (const auto indices : slab.indices) {
                for (std::size_t i = 0; i < indices.size(); i += 3) {
                    const auto a = near_ground[indices[i]].position;
                    const auto b = near_ground[indices[i + 1]].position;
                    const auto c = near_ground[indices[i + 2]].position;
                    const Footprint triangle{glm::min(xz(a), glm::min(xz(b), xz(c))),
                                             glm::max(xz(a), glm::max(xz(b), xz(c)))};
                    if (!footprint.overlaps(triangle.low, triangle.high)) continue;
                    const glm::dvec2 origin = xz(a);
                    const auto ab = glm::dvec2(xz(b)) - origin, ac = glm::dvec2(xz(c)) - origin;
                    const double signed_area = cross(ab, ac);
                    if (signed_area == 0) continue; // A vertical triangle has no height at an X/Z point.
                    const double sign = signed_area < 0 ? -1 : 1;
                    const double area = sign * signed_area;
                    for (auto& sample : batch) {
                        const auto point = xz(sample.position);
                        if (!triangle.contains(point)) continue;
                        const auto ap = glm::dvec2(point) - origin;
                        const double u = sign * cross(ap, ac), v = sign * cross(ab, ap);
                        if (u < 0 || v < 0 || u + v > area) continue;
                        sample.covered = true;
                        const double surface = a.y + (u * (double(b.y) - a.y) + v * (double(c.y) - a.y)) / area;
                        deepest = std::max(deepest, sample.position.y - surface);
                        if (deepest >= ignored_depth) return 0;
                    }
                }
            }
        }
        // A clipped edge or hole is not evidence that the whole deck is close
        // to the surface. Do not lift based on a partial or absent footprint.
        if (!std::ranges::all_of(batch, &Sample::covered)) return 0;
    }
    if (deepest <= 0) return 0;

    // No vertical padding or delayed spring: crossing safe contact gives
    // exactly zero, even after pause, seek, or a change of frame cadence.
    const auto depth = float(deepest);
    const float contact = depth <= full_depth ? depth
        : full_depth * fade((depth - full_depth) / (ignored_depth - full_depth));
    return distance_squared <= full_squared ? contact
        : contact * fade((distance_squared - full_squared) / (ignored_squared - full_squared));
}
} // namespace boarder
