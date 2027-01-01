#pragma once

#include "rider_body.hpp"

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
};

struct PowderContact {
    glm::vec3 center{}, edge{}, velocity{};
    glm::vec3 up{0, -1, 0};
    float radius = 0;
    bool airborne = false;
    glm::vec3 deck_half_length{}; // half of the deck's long axis in the terrain tangent plane
};

// What one tick feeds the plume: the board's contact and, for a rider with a
// posed body, its capsules and the parts lying in the snow.
struct PowderInput {
    PowderInput(const PowderContact& contact) : contact(contact) {}
    PowderInput(const PowderContact& contact, const std::optional<RiderBodyTick>& body, const BodyImprints& imprints)
        : contact(contact), body(body), imprints(imprints) {}
    PowderContact contact;
    std::optional<RiderBodyTick> body;
    BodyImprints imprints;
};

class PowderPlume {
public:
    enum class Detail { rider, background };
    static constexpr unsigned max_mist = 640;
    static constexpr unsigned rider_clumps = 6000; // The largest clump ring.
    // A thrown grain or clump. It never changes, and its flight, landing and
    // look follow from it and the clock alone (kernels/snow_plume.comp, which
    // reads these records as they are).
    struct Launch {
        glm::vec3 position, velocity;
        std::uint32_t tick;
        float luck;
    };
    static_assert(sizeof(Launch) == 32);
    struct Puff {
        Launch launch;
        float radius, opacity, out;
    };
    struct Deposit {
        glm::vec3 position, velocity;
        float radius, out, amount;
    };
    // The body is the same one step() was given, for the solids in the air.
    using FlowObserver = void (*)(void*, std::size_t, std::span<const Deposit>, const RiderBodyTick* body);
    static constexpr std::size_t flow_reset = std::numeric_limits<std::size_t>::max();
    struct Shape {
        glm::vec3 center;
        float radius, opacity;
    };

    PowderPlume(float wind, glm::vec3 toward_sun, Detail detail = Detail::rider);
    unsigned grain_capacity() const { return grain_capacity_; }
    unsigned clump_capacity() const { return clump_capacity_; }
    // For mirrors of the two rings: launch n since the last reset sits in slot
    // n % capacity, and no slot changes until the ring comes round to it.
    std::uint64_t grains_launched() const { return grains_launched_; }
    std::uint64_t clumps_launched() const { return clumps_launched_; }
    unsigned resets() const { return resets_; }
    // The tick the newest launches carry.
    std::size_t now() const { return next_tick_ ? next_tick_ - 1 : 0; }
    glm::vec3 wind() const { return wind_; }
    void reset();
    void break_contact();
    // A null body: no posed rider this tick.
    void step(const PowderGround& ground, const PowderContact& contact, const RiderBodyTick* body = nullptr,
              std::span<const BodyImprint> imprints = {});
    // Add a launch to its ring, as contacts do. Grain ticks must not decrease:
    // visible_grain_ranges relies on their order.
    void throw_grain(const Launch& launch);
    void throw_clump(const Launch& launch);
    void set_flow_observer(void* context, FlowObserver observer);
    bool flow_observed() const { return flow_observer_ != nullptr; }
    // All clients consume the same 100 Hz samples, even if presentation skips,
    // reverses, or repeats frames. The sampler returns a PowderContact or a
    // PowderInput, and may break contact at an edit cut.
    template<class Sample>
    void seek(const PowderGround& ground, std::size_t tick, Sample sample) {
        if (next_tick_ && tick < next_tick_ - 1) reset();
        while (next_tick_ <= tick) {
            const PowderInput input = sample(next_tick_);
            step(ground, input.contact, input.body ? &*input.body : nullptr, input.imprints.all());
        }
    }

    std::span<const Launch> clumps() const { return clumps_; }
    std::span<const Launch> grains() const { return grains_; }
    // Storage order, with only the grains that can still contribute to the picture.
    std::array<std::span<const Launch>, 2> visible_grain_ranges() const;
    std::span<const Puff> mist() const { return mist_; }
    std::optional<Shape> sample(const Puff& puff, const PowderGround& visible_surface) const;

private:
    struct Carrier {
        glm::vec3 position, velocity;
        float size, left, gathered;
    };
    float random();
    float grain_share() const;
    void plough(const PowderGround& ground, const PowderContact& contact, glm::vec3 speed, float fast, float depth,
                float size);
    // `size` scales what is thrown against the donor's ball; a `lying` footprint
    // keeps the deck_half_length shape even when nothing slides.
    void splash(const PowderGround& ground, const PowderContact& contact, float impact, float depth, float size,
                bool lying);
    void strike(const PowderGround& ground, const BodyImprint& part);
    void deposit(glm::vec3 position, glm::vec3 velocity, float size, float out, float amount);
    void cloud_mesh(glm::vec3 position, glm::vec3 velocity, float size, float out, float amount);
    void lump(const PowderGround& ground, glm::vec3 position, glm::vec3 velocity, float size,
              unsigned* replaced = nullptr);
    void drag(const PowderGround& ground);

    glm::vec3 wind_;
    float sun_angle_;
    unsigned grain_capacity_, clump_capacity_;
    std::size_t next_tick_ = 0;
    // The body's own random stream and lumps: the board sprays the same with
    // or without it.
    std::uint32_t seed_ = 3, body_seed_ = 5;
    bool airborne_ = false;
    glm::vec3 approach_{};
    std::optional<glm::vec3> last_plough_;
    unsigned next_clump_ = 0, next_grain_ = 0, next_mist_ = 0, resets_ = 0;
    std::uint64_t grains_launched_ = 0, clumps_launched_ = 0;
    std::vector<Launch> clumps_, grains_;
    std::vector<Puff> mist_;
    std::vector<Carrier> carriers_, body_carriers_;
    static constexpr unsigned max_carriers = 140;
    // A tick's lumps of board and body and the centre cloud of each splash.
    std::array<Deposit, 2 * max_carriers + 1 + body_parts> deposits_;
    std::size_t deposited_ = 0;
    void* flow_context_ = nullptr;
    FlowObserver flow_observer_ = nullptr;
};
} // namespace boarder
