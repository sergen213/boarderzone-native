#include "board_dust.hpp"
#include <cmath>
#include <glm/geometric.hpp>
#include <stdexcept>

namespace boarder {
namespace {
constexpr float tick = .01f;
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
    return emitter_.color * (1.f - emitter_.light_weight) + light * emitter_.light_weight;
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
    if (airborne) elapsed_ = emitter_.interval;
    else elapsed_ += tick;
    // G 10110f30 tests the *previous* probe. A failed distance test
    // leaves the emitter due. The stream can still move the probe below.
    const bool due = emitter_.enabled && !airborne && elapsed_ >= emitter_.interval &&
                     glm::distance(cached_, last_emission_) >= emitter_.minimum_distance;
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
    : limit_(limit), minimum_alpha_(minimum_alpha), travel_((1.f + .5f * resistance) * tick) {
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
        motion.size += tick * motion.growth;
        motion.alpha -= tick * motion.fade_rate;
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
        motion.position += motion.velocity * travel_;
        ++i;
    }
}
} // namespace boarder
