#pragma once

#include "world.hpp"

#include <array>
#include <cstddef>
#include <span>

namespace boarder {
class LiveRide;
struct TrackPoint;

class RideMap {
public:
    struct Rider {
        unsigned slot; // Creation index (0–7), not race rank.
        glm::vec3 position;
        glm::vec3 velocity;

        static Rider live(unsigned slot, const LiveRide& ride);
        // A nonempty comparison or guide DAT, independent of mesh visibility.
        static std::size_t ghost_end(std::span<const TrackPoint> points);
        static Rider ghost(unsigned slot, std::span<const TrackPoint> points, std::size_t sample, std::size_t end);
    };

    // 1024 x 768 HUD units relative to the bottom right, Y down.
    struct Quad {
        glm::vec2 center, across, down;
    };
    struct Layout {
        glm::vec2 inset, size, metres;
        float marker_size;
        static Layout make(glm::vec2 samples, float spacing, glm::vec2 anchor,
                           float extent, float item_size);
        float fit(int width, int height, float pixels_per_unit, float clock_bottom) const;
        Quad marker(const Rider& rider) const;
    };

    explicit RideMap(const CourseSource& source);
    // After the world, before the HUD canvas. Supply riders in creation order,
    // omitting absent riders without renumbering the other slots.
    void draw(render::IRenderer& renderer, int width, int height, float pixels_per_unit,
              float clock_bottom, std::span<const Rider> riders) const;

private:
    render::MeshHandle quad_{};
    render::TextureHandle map_{};
    std::array<render::TextureHandle, 8> markers_{};
    Layout layout_{};
};
} // namespace boarder
