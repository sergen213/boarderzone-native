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

bool age_dust(DustParticle& particle, float age, float minimum_alpha) {
    auto& motion = particle.motion;
    motion.alpha = float(motion.alpha - double(age) * motion.fade_rate);
    if (motion.alpha < minimum_alpha) return false;
    motion.size = float(motion.size + double(age) * motion.growth);
    particle.rgba = (particle.rgba & 0xffffffu) | (byte(motion.alpha) << 24);
    return true;
}

void move_dust(DustLaunch& motion, double travel) {
    // Both passes spill X and Y displacement before adding it, but not Z.
    motion.position.x += float(motion.velocity.x * travel);
    motion.position.y += float(motion.velocity.y * travel);
    motion.position.z = float(motion.position.z + motion.velocity.z * travel);
}
} // namespace

DustTrail::DustTrail(DustEmitter emitter, const StreamConfig& stream) : emitter_(emitter) {
    if (stream.enabled) stream_.emplace(stream);
}

void DustTrail::reset() {
    reposition();
    cached_ = last_emission_ = glm::vec3(0);
}

void DustTrail::reposition() {
    // G 10118130 / EU 10118090 reprime the cache without replacing its
    // last probe. The steady emitter reset also retains its distance anchor.
    emitter_.reset();
    if (stream_) stream_->reset();
    stream_remaining_ = dust_elapsed_ = paint_elapsed_ = 0;
    prime_pending_ = true;
    paint_ready_ = false;
}

glm::vec3 DustTrail::tint(glm::vec3 light) const {
    // G 10111474 / EU 101113d4 spills the weighted light first. HTL
    // 10002150 keeps the snow product wide through the addition.
    const auto lighting = light * emitter_.light_weight;
    const float snow_weight = 1.f - emitter_.light_weight;
    return glm::vec3(glm::dvec3(emitter_.color) * double(snow_weight) + glm::dvec3(lighting));
}

float DustTrail::begin_dispatch(float signed_time) {
    // G 10118000 primes with a zero-delta sample and skips this dispatch.
    // The first subsequent nonzero dispatch supplies the outstanding sample;
    // only presenting its accumulated time can make the probe ready.
    if (prime_pending_) {
        prime_pending_ = false;
        return 0;
    }
    const float dt = std::abs(signed_time);
    paint_elapsed_ += dt;
    return dt;
}

DustTrail::Probe DustTrail::schedule(float dt, bool airborne, bool emitting) {
    // G 101180b4 / EU 10118014 request a break without spending launch time.
    if (!paint_ready_ || !emitting) {
        if (stream_) stream_->break_strip();
        return {};
    }
    bool due = false;
    if (emitter_.enabled) {
        // G 10110eb0 compares the sum before rounding it into the clock.
        const double elapsed = airborne ? emitter_.interval : double(dust_elapsed_) + dt;
        dust_elapsed_ = float(elapsed);
        // G 10110f30 tests the *previous* probe against min_distance directly.
        // A failed test leaves the emitter due; the stream can still move the probe.
        due = !airborne && elapsed >= emitter_.interval &&
              squared_distance(cached_, last_emission_) >= emitter_.minimum_distance;
    }
    bool refresh = false;
    if (stream_) {
        stream_->begin_dispatch(airborne);
        // G 10119f00 / EU 10119e60 compare the live countdown and, when
        // negative, add one period to that same value before the final store.
        double remaining = double(stream_remaining_) - dt;
        refresh = remaining < 0;
        if (refresh) remaining += stream_->config().interval;
        stream_remaining_ = float(remaining);
    }
    return {due, refresh};
}

std::optional<DustLaunch> DustTrail::refresh(Probe action, DustSource source, const SnowCover& cover) {
    // G 101175d0 samples the previous probe before either emitter
    // refreshes it. Both launches on one tick see the same material pair.
    const auto material = cover.spray_at(cached_.x, cached_.z);
    cached_ = source.position;
    if (action.stream) {
        source.material = material.stream;
        stream_->launch(source);
    }
    if (!action.dust) return std::nullopt;
    source.material = material.dust;
    last_emission_ = cached_;
    auto birth = emitter_.launch(source);
    // G 10111320: positive flow spends one interval and advances the
    // velocity phase even if the mover later rejects the alpha or is full.
    if (birth) dust_elapsed_ -= emitter_.interval;
    return birth;
}

void DustTrail::present() {
    if (paint_elapsed_ == 0) return;
    const float dt = paint_elapsed_;
    paint_elapsed_ = 0;
    paint_ready_ = true;
    if (stream_) stream_->present(dt);
}

DustPool::DustPool(unsigned limit, float minimum_alpha, float resistance)
    : limit_(limit), minimum_alpha_(minimum_alpha), travel_scale_(1.0 + .5 * resistance) {
    if (!limit || limit > 16384 || !(minimum_alpha >= 0 && minimum_alpha <= 255) ||
        !(std::abs(resistance) <= 100)) throw std::runtime_error("Invalid dust mover limits");
    particles_.reserve(limit);
}

void DustPool::reset() {
    elapsed_ = 0;
    presented_ = 0;
    particles_.clear();
}

void DustPool::admit(const DustLaunch& birth, glm::vec3 color) {
    if (!accepts(birth.alpha)) return;
    const auto rgb = color * 255.f;
    const auto rgba = byte(rgb.r) | (byte(rgb.g) << 8) | (byte(rgb.b) << 16);
    particles_.emplace_back(birth, rgba, elapsed_);
}

void DustPool::remove(std::size_t slot) {
    // G 10114ca0 / EU 10114c00 preserve the destination color and offset.
    if (slot + 1 != particles_.size()) particles_[slot].motion = particles_.back().motion;
    particles_.pop_back();
}

void DustPool::present() {
    if (elapsed_ == 0) return;
    // G 10114eb0 / EU 10114e10 age newborns first, reusing the destination
    // birth offset if an expired newborn is replaced by the tail.
    for (std::size_t slot = presented_; slot < particles_.size();) {
        auto& particle = particles_[slot];
        const float age = elapsed_ - particle.birth_offset;
        if (!age_dust(particle, age, minimum_alpha_)) {
            remove(slot);
            continue;
        }
        move_dust(particle.motion, travel_scale_ * age);
        ++slot;
    }

    // G 10114d70 / EU 10114cd0 round the old travel scale once, and
    // shrink the old loop bound on expiry even when the tail is a newborn.
    const float old_travel = float(travel_scale_ * elapsed_);
    auto newborns = particles_.size() - presented_;
    for (std::size_t slot = 0; slot < presented_;) {
        auto& particle = particles_[slot];
        if (!age_dust(particle, elapsed_, minimum_alpha_)) {
            remove(slot);
            --presented_;
            if (newborns) {
                --newborns;
                ++slot; // The replacement already advanced in the first pass.
            }
            continue;
        }
        move_dust(particle.motion, old_travel);
        ++slot;
    }
    presented_ = particles_.size();
    elapsed_ = 0;
}
} // namespace boarder
