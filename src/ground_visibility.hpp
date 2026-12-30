#pragma once

#include "ground_spans.hpp"
#include "ground_strip.hpp"
#include <array>
#include <optional>

namespace boarder {
class GroundVisibility {
public:
    GroundVisibility(float width, GroundDetail detail, glm::vec3 eye,
                     const glm::mat4& view, const glm::mat4& projection);
    void scan(std::array<GroundBand, 3>& bands) const;

private:
    struct Polygon {
        // Eight source points. A cut that removes points can add two
        // directed crossings at each of two edges, to each output.
        static constexpr unsigned capacity = 8 + 2 * 3;
        struct Neighbors { unsigned previous, next; };
        std::array<glm::vec2, capacity> vertices;
        std::array<Neighbors, capacity> neighbors;
        std::array<unsigned, capacity> by_row;
        unsigned count = 0, boundary_count = 0;

        void add(glm::vec2 point);
        bool supports_edge(unsigned a, unsigned b) const;
        bool straight_vertex(unsigned index) const;
        void hull();
        void split(glm::vec2 point, glm::vec2 normal, Polygon& front, Polygon& back) const;
        void scan(std::vector<GroundSpan>& rows) const;
    };

    std::array<Polygon, 3> bands_;
    std::array<unsigned, 3> submission_order_{0, 1, 2};
};

// One continuous view. The owner resets on a seek or a change of course,
// ground width, detail, viewport or projection.
class GroundVisibilityCache {
public:
    const GroundVisibility& update(float width, GroundDetail detail, glm::vec3 eye,
                                   const glm::mat4& view, const glm::mat4& projection);
    void reset() { visibility_.reset(); }

private:
    std::optional<GroundVisibility> visibility_;
    glm::vec3 eye_{}, forward_{};
};
} // namespace boarder
