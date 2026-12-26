#pragma once
#include "stream_column.hpp"
#include <span>
#include <vector>

namespace boarder {
class SnowStream {
    auto points(this auto& self, unsigned slot) {
        const unsigned height = self.config_.rows + 1;
        return std::span{self.points_}.subspan(slot * height, height);
    }

public:
    explicit SnowStream(StreamConfig config);
    void reset();
    void step(bool airborne, const DustSource* due);
    const StreamConfig& config() const { return config_; }

    // G 10119430: draw newest first, with no edges between separate strips.
    template<class Visitor> void visit(Visitor&& visit) const {
        for (unsigned i = strip_count_; i > 0; --i) {
            const auto& strip = strips_[i - 1];
            if (strip.count < 2) continue;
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
    void launch(const DustSource& source);
    void prune();
};
} // namespace boarder
