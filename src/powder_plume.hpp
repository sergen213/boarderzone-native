#pragma once

#include <glm/glm.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace boarder {
struct PowderGround {
    const void* context;
    float (*height)(const void*, glm::vec2);
    float (*depth)(const void*, glm::vec2);
    // A draw surface may rule out displacement along a clump's straight XZ path.
    bool (*may_displace)(const void*, glm::vec2 from, glm::vec2 to) = nullptr;
};

struct PowderContact {
    glm::vec3 center{}, edge{}, velocity{};
    glm::vec3 up{0, -1, 0};
    float radius = 0;
    bool airborne = false;
    glm::vec3 deck_half_length{}; // half of the deck's long axis in the terrain tangent plane
};

class PowderPlume {
public:
    enum class Detail { rider, background };
    static constexpr unsigned max_mist = 640;
    struct Launch {
        glm::vec3 position, velocity;
        std::size_t tick;
        float luck;
    };
    struct Clump {
        Launch launch;
        float touchdown;
        glm::vec3 settled;
        bool stays_on_snow;
    };
    struct Puff {
        Launch launch;
        float radius, opacity, out;
        bool grain;
    };
    struct Deposit {
        glm::vec3 position, velocity;
        float radius, out, amount;
    };
    using FlowObserver = void (*)(void*, std::size_t, std::span<const Deposit>);
    static constexpr std::size_t flow_reset = std::numeric_limits<std::size_t>::max();
    struct Shape {
        glm::vec3 center;
        float radius, opacity, spin = 0;
        bool settled = false;
        glm::vec3 streak{}; // world displacement during this exposure, clipped to launch
        float light_gain = 1;
        float flying = 1;
    };

    PowderPlume(float wind, glm::vec3 toward_sun, Detail detail = Detail::rider);
    unsigned grain_capacity() const { return grain_capacity_; }
    unsigned clump_capacity() const { return clump_capacity_; }
    void reset();
    void break_contact();
    void step(const PowderGround& ground, const PowderContact& contact);
    void set_flow_observer(void* context, FlowObserver observer);
    bool flow_observed() const { return flow_observer_ != nullptr; }
    // All clients consume the same 100 Hz samples, even if presentation skips,
    // reverses, or repeats frames. The sampler may break contact at an edit cut.
    template<class Sample>
    void seek(const PowderGround& ground, std::size_t tick, Sample sample) {
        if (next_tick_ && tick < next_tick_ - 1) reset();
        while (next_tick_ <= tick) {
            const auto contact = sample(next_tick_);
            step(ground, contact);
        }
    }

    std::span<const Clump> clumps() const { return clumps_; }
    std::span<const Puff> grains() const { return grains_; }
    // Storage order, with only the grains that can still contribute to the picture.
    std::array<std::span<const Puff>, 2> visible_grain_ranges() const;
    std::span<const Puff> mist() const { return mist_; }
    // A null visible surface uses the landing cached against the ride terrain.
    std::optional<Shape> sample(const Clump& clump, float refill_rate = 0,
                                std::optional<glm::vec3> eye = std::nullopt,
                                const PowderGround* visible_surface = nullptr) const;
    std::optional<Shape> sample(const Puff& puff, const PowderGround& visible_surface) const;

private:
    struct Carrier {
        glm::vec3 position, velocity;
        float size, left, gathered;
    };
    float random();
    float grain_share() const;
    float age(const Launch& launch) const;
    void plough(const PowderGround& ground, const PowderContact& contact, glm::vec3 speed, float fast, float depth);
    void splash(const PowderGround& ground, const PowderContact& contact, float impact, float depth);
    void throw_clump(const PowderGround& ground, const Launch& launch);
    void deposit(glm::vec3 position, glm::vec3 velocity, float size, float out, float amount);
    void cloud_mesh(glm::vec3 position, glm::vec3 velocity, float size, float out, float amount);
    void lump(const PowderGround& ground, glm::vec3 position, glm::vec3 velocity, float size,
              unsigned* replaced = nullptr);
    void drag(const PowderGround& ground);

    glm::vec3 wind_;
    float sun_angle_;
    unsigned grain_capacity_, clump_capacity_;
    std::size_t next_tick_ = 0;
    std::uint32_t seed_ = 3;
    bool airborne_ = false;
    glm::vec3 approach_{};
    std::optional<glm::vec3> last_plough_;
    unsigned next_clump_ = 0, next_grain_ = 0, next_mist_ = 0;
    std::vector<Clump> clumps_;
    std::vector<Puff> grains_, mist_;
    std::vector<Carrier> carriers_;
    static constexpr unsigned max_carriers = 140;
    std::array<Deposit, max_carriers + 1> deposits_;
    std::size_t deposited_ = 0;
    void* flow_context_ = nullptr;
    FlowObserver flow_observer_ = nullptr;
};
} // namespace boarder
