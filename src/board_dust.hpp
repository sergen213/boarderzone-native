#pragma once
#include "dust_launch.hpp"
#include "snow_contact.hpp"
#include "snow_stream.hpp"
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace boarder {
// Dust and the board stream share a terrain probe, but not their clocks.
class DustTrail {
public:
    DustTrail(DustEmitter emitter, const StreamConfig& stream);
    void reset();
    void reposition();
    struct Probe {
        bool dust = false, stream = false;
        explicit operator bool() const { return dust || stream; }
    };
    const std::optional<SnowStream>& stream() const { return stream_; }
    // Returns the nonnegative time to accrue in the mover before scheduling.
    float begin_dispatch(float signed_time);
    Probe schedule(float dt, bool airborne, bool emitting);
    std::optional<DustLaunch> refresh(Probe action, DustSource source, const SnowCover& cover);
    void present();
    glm::vec3 tint(glm::vec3 light) const;

private:
    DustEmitter emitter_;
    std::optional<SnowStream> stream_;
    float stream_remaining_ = 0, dust_elapsed_ = 0, paint_elapsed_ = 0;
    bool prime_pending_ = true, paint_ready_ = false;
    glm::vec3 cached_{0}, last_emission_{0};
};

struct DustParticle {
    DustLaunch motion;
    std::uint32_t rgba;
    float birth_offset;
};

class DustPool {
public:
    DustPool(unsigned limit, float minimum_alpha, float resistance);
    void reset();
    bool accepts(float alpha) const { return alpha > minimum_alpha_ && particles_.size() < limit_; }
    void accumulate(float dt) { elapsed_ += dt; }
    void admit(const DustLaunch& birth, glm::vec3 color);
    void present();
    std::span<const DustParticle> particles() const { return particles_; }

private:
    void remove(std::size_t slot);

    unsigned limit_;
    float minimum_alpha_, elapsed_ = 0;
    double travel_scale_;
    std::size_t presented_ = 0;
    std::vector<DustParticle> particles_;
};
} // namespace boarder
