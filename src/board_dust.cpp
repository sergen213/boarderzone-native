#include "board_dust.hpp"
#include <cmath>
#include <glm/common.hpp>
#include <stdexcept>

namespace boarder {
namespace {
constexpr float tick = .01f;

// HTL 100054a0 returns the sum of squares, without a root or float spills.
double squared_distance(glm::vec3 a, glm::vec3 b) {
    const auto delta = glm::dvec3(a) - glm::dvec3(b);
    return delta.z * delta.z + delta.y * delta.y + delta.x * delta.x;
}

std::uint32_t byte(float value) {
    return static_cast<std::uint32_t>(std::nearbyint(glm::clamp(value, 0.f, 255.f)));
}
} // namespace

DustTrail::DustTrail(DustEmitter emitter, const StreamConfig& stream) : emitter_(emitter) {
    if (stream.enabled) stream_.emplace(stream);
}

void DustTrail::reset() {
    emitter_.reset();
    if (stream_) stream_->reset();
    stream_remaining_ = elapsed_ = 0;
    warmup_ = 2;
    cached_ = last_emission_ = glm::vec3(0);
}

glm::vec3 DustTrail::tint(glm::vec3 light) const {
    // G 10111474 / EU 101113d4 spills the weighted light first. HTL
    // 10002150 keeps the snow product wide through the addition.
    const auto lighting = light * emitter_.light_weight;
    const float snow_weight = 1.f - emitter_.light_weight;
    return glm::vec3(glm::dvec3(emitter_.color) * double(snow_weight) + glm::dvec3(lighting));
}

DustTrail::Probe DustTrail::step(bool airborne, bool emitting) {
    // G 10118000 resets the adapter, then waits for the first nonzero paint.
    if (warmup_) {
        --warmup_;
        return {};
    }
    // G 10118084..c3: hidden riders keep moving old columns, break
    // continuity and spend neither the stream nor dust launch interval.
    if (!emitting) {
        if (stream_) stream_->step(true, nullptr);
        return {};
    }
    bool due = false;
    if (emitter_.enabled) {
        // G 10110eb0 compares the sum before rounding it into the clock.
        const double elapsed = airborne ? emitter_.interval : double(elapsed_) + tick;
        elapsed_ = float(elapsed);
        // G 10110f30 tests the *previous* probe against min_distance directly.
        // A failed test leaves the emitter due; the stream can still move the probe.
        due = !airborne && elapsed >= emitter_.interval &&
              squared_distance(cached_, last_emission_) >= emitter_.minimum_distance;
    }
    bool refresh = false;
    if (stream_) {
        // G 10119f00: max_distance is a period in seconds. On exact
        // equality the next column waits one more tick.
        stream_remaining_ -= tick;
        refresh = stream_remaining_ < 0;
        if (refresh) stream_remaining_ += stream_->config().interval;
        else stream_->step(airborne, nullptr);
    }
    return {due, refresh, airborne};
}

std::optional<DustLaunch> DustTrail::refresh(Probe action, DustSource source, const SnowCover& cover) {
    // G 101175d0 samples the previous probe before either emitter
    // refreshes it. Both launches on one tick see the same material pair.
    const auto material = cover.spray_at(cached_.x, cached_.z);
    cached_ = source.position;
    if (action.stream) {
        source.material = material.stream;
        stream_->step(action.airborne, &source);
    }
    if (!action.dust) return std::nullopt;
    source.material = material.dust;
    last_emission_ = cached_;
    auto birth = emitter_.launch(source);
    // G 10111320: positive flow spends one interval and advances the
    // velocity phase even if the mover later rejects the alpha or is full.
    if (birth) elapsed_ -= emitter_.interval;
    return birth;
}

DustPool::DustPool(unsigned limit, float minimum_alpha, float resistance)
    : limit_(limit), minimum_alpha_(minimum_alpha), travel_(float((1.0 + .5 * resistance) * tick)) {
    if (!limit || limit > 16384 || !(minimum_alpha >= 0 && minimum_alpha <= 255) ||
        !(std::abs(resistance) <= 100)) throw std::runtime_error("Invalid dust mover limits");
    particles_.reserve(limit);
}

void DustPool::step(const DustLaunch* birth, glm::vec3 color) {
    // G 10114340 -> 10114d70. Present at the simulation cadence so a
    // DAT seek and sequential playback have the same birth offsets.
    auto old = particles_.size();
    bool newborn = birth && accepts(birth->alpha);
    if (newborn) {
        const auto rgb = color * 255.f;
        const auto rgba = byte(rgb.r) | (byte(rgb.g) << 8) | (byte(rgb.b) << 16) | (byte(birth->alpha) << 24);
        particles_.push_back({*birth, rgba});
    }
    for (std::size_t i = 0; i < old;) {
        auto& particle = particles_[i];
        auto& motion = particle.motion;
        // G 10114dc8 rounds each updated value, not the per-tick change.
        motion.size = float(motion.size + double(tick) * motion.growth);
        motion.alpha = float(motion.alpha - double(tick) * motion.fade_rate);
        if (motion.alpha < minimum_alpha_) {
            // G 10114ca0 moves the last motion record, not the slot's
            // vertex colors. A newborn replacement has already advanced.
            motion = particles_.back().motion;
            if (newborn) {
                ++i;
                newborn = false;
            }
            particles_.pop_back();
            --old;
            continue;
        }
        particle.rgba = (particle.rgba & 0xffffffu) | (byte(motion.alpha) << 24);
        // Only X and Y displacements spill before the position add.
        motion.position.x += motion.velocity.x * travel_;
        motion.position.y += motion.velocity.y * travel_;
        motion.position.z = float(motion.position.z + double(motion.velocity.z) * travel_);
        ++i;
    }
}
} // namespace boarder
