#include "snow_stream.hpp"
#include "ride_forces.hpp"

namespace boarder {
void StreamShadowLight::consider(glm::vec3 position, float intensity) {
    const glm::dvec3 offset = glm::dvec3(position) - glm::dvec3(top_);
    const float squared = float(glm::dot(offset, offset));
    if (squared == 0) return;
    // HTL 100054a0 supplies squared distance, not length. The winner
    // spills to float, but each candidate competes before rounding.
    const double score = double(intensity) / squared;
    if (!selected_ || score > score_) {
        selected_ = true;
        lamp_ = position;
        score_ = float(score);
    }
}

glm::vec3 StreamShadowLight::direction(glm::vec3 toward_sun, float sun_intensity) const {
    if (!selected_) return toward_sun;
    const auto offset = lamp_ - top_;
    const double y = double(lamp_.y) - top_.y;
    // G 10110aab / EU 10110a0b: spill X squared before adding it to Z² + Y².
    const float x_squared = offset.x * offset.x;
    const float squared = float(double(offset.z) * offset.z + y * y + x_squared);
    const double scale = ride_inverse_root(squared);
    // G 10110ad2: Y and Z round before weighting; X is still live.
    const glm::vec3 lamp{float(offset.x * scale * score_), float(offset.y * scale) * score_,
                         float(offset.z * scale) * score_};
    const glm::vec3 mixed(glm::dvec3(lamp) + glm::dvec3(toward_sun) * double(1.75f * sun_intensity));
    const glm::dvec3 ray(mixed);
    const float length_squared = float(glm::dot(ray, ray));
    if (length_squared == 0) return {};
    return glm::vec3(ray * ride_inverse_root(length_squared));
}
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

void SnowStream::begin_dispatch(bool airborne) {
    if (pending_break_) start_strip();
    pending_break_ = airborne;
}

void SnowStream::present(float dt) {
    // G 10119e70 / EU 10119dd0 age all columns with the saved paint time,
    // including columns inserted since the last paint and hidden riders.
    for (unsigned i = strip_count_; i > 0; --i) {
        const auto& strip = strips_[i - 1];
        unsigned slot = strip.newest;
        for (unsigned j = 0; j < strip.count; ++j) {
            auto& column = columns_[slot];
            config_.move(column.opacity, points(slot), dt);
            slot = column.older;
        }
    }
    prune();
}
} // namespace boarder
