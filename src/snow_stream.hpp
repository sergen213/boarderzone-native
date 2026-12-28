#pragma once
#include "stream_column.hpp"
#include <span>
#include <vector>

namespace boarder {
// G 10110990: choose from the ordered lamp cell at the top of a column,
// not the camera's nearest lights or the lights used to tint the ribbon.
class StreamShadowLight {
public:
    explicit StreamShadowLight(glm::vec3 top) : top_(top) {}
    void consider(glm::vec3 position, float intensity);
    glm::vec3 direction(glm::vec3 toward_sun, float sun_intensity) const;

private:
    glm::vec3 top_, lamp_{};
    float score_ = 0;
    bool selected_ = false;
};

constexpr unsigned stream_shadow_rows(unsigned rows) {
    // G 10110580 returns for zero cells. With one or two, 10110733
    // skips initialization of the height span. Omit only that shadow.
    return rows < 6 ? 0 : rows / 2;
}

// G 10110580: only the top casts a ray. Start at the bottom's XZ and
// fit one slope to the first three cells, even for a taller custom grid.
template<class Height, class AppendVertex>
void emit_stream_shadow(std::span<const StreamPoint> points, StreamOpacity opacity, glm::vec3 projected_top,
                        float blend, float lift, Height&& height, AppendVertex&& append_vertex) {
    if (points.empty()) return;
    const unsigned rows = stream_shadow_rows(unsigned(points.size() - 1));
    if (!rows) return;

    auto position = points.front().position;
    const float dx = float((double(projected_top.x) - position.x) / rows);
    const float dz = float((double(projected_top.z) - position.z) / rows);
    position.y = float(height(position.x, position.z) - lift);
    const double slope = (height(position.x + 3.0 * dx, position.z + 3.0 * dz) - lift - position.y) / 3;
    float shade = blend * opacity.bottom;
    const float fade = float((double(blend * opacity.top) - shade) / rows);
    for (unsigned row = 0; row < rows; ++row) {
        append_vertex(row, position, shade);
        position.x += dx;
        position.y = float(position.y + slope);
        position.z += dz;
        shade += fade;
    }
    append_vertex(rows, position, 0.f);
}

class SnowStream {
    auto points(this auto& self, unsigned slot) {
        const unsigned height = self.config_.rows + 1;
        return std::span{self.points_}.subspan(slot * height, height);
    }

public:
    explicit SnowStream(StreamConfig config);
    void reset();
    void begin_dispatch(bool airborne);
    void break_strip() { pending_break_ = true; }
    void launch(const DustSource& source);
    void present(float dt);
    const StreamConfig& config() const { return config_; }

    // G 10119430: draw newest first, with no edges between separate strips.
    template<class Visitor> void visit(Visitor&& visit) const {
        visit_strips([](unsigned) { return true; }, visit);
    }

    // G 10072e10 admits complete shadow grids. Rejecting a strip also
    // stops older strips, even when a smaller one would still fit.
    template<class BeginStrip, class Visitor>
    void visit_strips(BeginStrip&& begin_strip, Visitor&& visit) const {
        for (unsigned i = strip_count_; i > 0; --i) {
            const auto& strip = strips_[i - 1];
            if (strip.count < 2) continue;
            if (!begin_strip(strip.count)) break;
            unsigned slot = strip.newest;
            for (unsigned j = 0; j < strip.count; ++j) {
                const auto& column = columns_[slot];
                visit(j == 0, strip.phase + j, column.opacity, points(slot));
                slot = column.older;
            }
        }
    }

private:
    // Slots never move. The free list reuses the link toward older columns.
    struct Column {
        StreamOpacity opacity;
        unsigned older, newer;
    };
    struct Strip {
        unsigned count, newest, oldest, phase;
    };
    StreamConfig config_;
    std::vector<StreamPoint> points_;
    std::vector<Column> columns_;
    std::vector<Strip> strips_; // oldest first
    unsigned free_, strip_count_, phase_;
    bool pending_break_;

    void recycle_oldest(Strip& strip);
    void remove_strip(unsigned index);
    void start_strip();
    void prune();
};
} // namespace boarder
