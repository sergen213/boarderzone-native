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
    struct Probe {
        bool dust = false, stream = false, airborne = false;
        explicit operator bool() const { return dust || stream; }
    };
    const std::optional<SnowStream>& stream() const { return stream_; }
    Probe step(bool airborne, bool emitting = true);
    std::optional<DustLaunch> refresh(Probe action, DustSource source, const SnowCover& cover);
    glm::vec3 tint(glm::vec3 light) const;

private:
    DustEmitter emitter_;
    std::optional<SnowStream> stream_;
    float stream_remaining_ = 0, elapsed_ = 0;
    unsigned warmup_ = 2;
    glm::vec3 cached_{0}, last_emission_{0};
};

struct DustParticle {
    DustLaunch motion;
    std::uint32_t rgba;
};

class DustPool {
public:
    DustPool(unsigned limit, float minimum_alpha, float resistance);
    void reset() { particles_.clear(); }
    bool accepts(float alpha) const { return alpha > minimum_alpha_ && particles_.size() < limit_; }
    void step(const DustLaunch* birth = nullptr, glm::vec3 color = glm::vec3(0));
    std::span<const DustParticle> particles() const { return particles_; }

private:
    unsigned limit_;
    float minimum_alpha_, travel_;
    std::vector<DustParticle> particles_;
};
} // namespace boarder
