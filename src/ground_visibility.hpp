#pragma once

#include "ground_strip.hpp"
#include <array>
#include <optional>

namespace boarder {
// One selection per chunk: promote the whole shared-edge mesh if even part
// of it belongs to a finer strip. Scenery uses its own visibility rules.
class GroundVisibility {
public:
    GroundVisibility(float width, GroundDetail detail, glm::vec3 eye,
                     const glm::mat4& view, const glm::mat4& projection);
    std::optional<unsigned> select(glm::vec3 center, glm::vec2 half_span) const;

private:
    struct Polygon {
        // Eight source points. Each cut discards at least one vertex and
        // can add two directed crossings on each of two boundary edges.
        static constexpr unsigned capacity = 8 + 2 * 3;
        std::array<glm::vec2, capacity> vertices;
        unsigned count = 0;
        float first_row = 0, last_row = 0, right_edge = 0;

        void add(glm::vec2 point);
        bool supports_edge(unsigned a, unsigned b) const;
        bool straight_vertex(unsigned index) const;
        void hull();
        void split(glm::vec2 point, glm::vec2 normal, Polygon& front, Polygon* back) const;
        bool overlaps(glm::vec2 low, glm::vec2 high, unsigned stride) const;
    };

    glm::vec2 eye_;
    float limit_squared_;
    unsigned outer_level_ = 0;
    std::array<Polygon, 2> bands_;
};
} // namespace boarder
