#include "snow_stream.hpp"

namespace boarder {
SnowStream::SnowStream(StreamConfig config)
    : config_(config), points_(config.max_columns * (config.rows + 1)),
      columns_(config.max_columns), strips_(config.max_columns / 2) {
    reset();
}

void SnowStream::reset() {
    for (unsigned i = 0; i < columns_.size(); ++i) columns_[i].older = i + 1;
    free_ = 0;
    strip_count_ = 1;
    strips_[0] = {};
    phase_ = 0;
    pending_break_ = false;
}

void SnowStream::recycle_oldest(Strip& strip) {
    const unsigned slot = strip.oldest;
    strip.oldest = columns_[slot].newer;
    --strip.count;
    columns_[slot].older = free_;
    free_ = slot;
}

void SnowStream::remove_strip(unsigned index) {
    --strip_count_;
    for (; index < strip_count_; ++index) strips_[index] = strips_[index + 1];
}

// G 10118f00: only a new strip is seeded from the global phase. An empty
// strip (including a discarded singleton) keeps its previous phase.
void SnowStream::start_strip() {
    auto& strip = strips_[strip_count_ - 1];
    if (strip.count == 1) recycle_oldest(strip);
    if (strip.count >= 2 && strip_count_ < strips_.size())
        strips_[strip_count_++] = {0, 0, 0, phase_};
}

void SnowStream::launch(const DustSource& source) {
    phase_ = (phase_ + 1) % config_.texture_columns;
    // G 10118d00: even a rejected attempt costs two oldest columns, or
    // the entire oldest strip if a pair would leave fewer than two.
    if (free_ == columns_.size()) {
        auto& oldest = strips_[0];
        const unsigned remove = oldest.count >= 4 ? 2 : oldest.count;
        for (unsigned i = 0; i < remove; ++i) recycle_oldest(oldest);
        if (!oldest.count && strip_count_ > 1) remove_strip(0);
    }
    const auto opacity = config_.launch(source, points(free_));
    if (!opacity) {
        pending_break_ = true;
        return;
    }
    auto& strip = strips_[strip_count_ - 1];
    const unsigned slot = free_;
    auto& column = columns_[slot];
    free_ = column.older;
    column.opacity = *opacity;
    column.older = strip.newest;
    if (strip.count) columns_[strip.newest].newer = slot;
    else strip.oldest = slot;
    strip.newest = slot;
    ++strip.count;
    if (!strip.phase) strip.phase = 2 * config_.texture_columns;
    --strip.phase;
}

void SnowStream::prune() {
    const auto dead = [this](unsigned slot) {
        const auto& opacity = columns_[slot].opacity;
        return opacity.bottom == 0 && opacity.top == 0;
    };
    for (unsigned i = strip_count_; i > 0; --i) {
        auto& strip = strips_[i - 1];
        if (strip.count < 2 || !dead(strip.oldest)) continue;
        // Retain one transparent endpoint next to the live columns.
        while (strip.count > 1 && dead(columns_[strip.oldest].newer)) recycle_oldest(strip);
        if (strip.count == 1) {
            recycle_oldest(strip);
            if (strip_count_ > 1) remove_strip(i - 1);
            // G 101193e4 takes the successor from the free list after removal.
            break;
        }
    }
}

void SnowStream::step(bool airborne, const DustSource* due) {
    if (!config_.enabled) return;
    if (pending_break_) start_strip();
    pending_break_ = airborne;
    if (due) launch(*due);
    for (unsigned i = strip_count_; i > 0; --i) {
        const auto& strip = strips_[i - 1];
        unsigned slot = strip.newest;
        for (unsigned j = 0; j < strip.count; ++j) {
            auto& column = columns_[slot];
            config_.move(column.opacity, points(slot));
            slot = column.older;
        }
    }
    prune();
}
} // namespace boarder
