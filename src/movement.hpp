#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <glm/vec3.hpp>

namespace boarder {
// Keep the two signed device samples intact across recordings and LAN peers.
// X goes right, Y goes down. A centered stick is not a released keyboard.
struct StickAxes {
    std::int16_t x, y;
    bool operator==(const StickAxes&) const = default;
};

// DI reports absolute counters after applying relative motion and recentering.
struct MouseAxes {
    static constexpr unsigned maximum = 1023;
    std::uint16_t x = 512, y = 512;
    bool operator==(const MouseAxes&) const = default;
};

struct RideActions {
    bool left = false, right = false, forward = false, backward = false;
    bool cant = false, trick = false, jump = false;
    std::optional<StickAxes> stick{};
    std::optional<MouseAxes> mouse{};
    bool valid() const {
        if (!stick && !mouse) return true;
        if (left || right || forward || backward || trick) return false;
        // Joystick B sets cant and trick together. Mouse only has jump.
        return !mouse || (!stick && !cant && mouse->x <= MouseAxes::maximum && mouse->y <= MouseAxes::maximum);
    }
    bool operator==(const RideActions&) const = default;
};

struct RideInputState {
    float steering = 0;
    float horizontal = 0, longitudinal = 0;
    bool push = false, crouch = false, cant = false, trick = false, jump = false;
    bool joystick = false, mouse = false;

    void poll(RideActions keys);
    RideInputState finish_turn() const;
};

// Three contiguous rows, as stored in the physics object. Not a GLM column matrix.
using RideBasis = std::array<float, 9>;
RideBasis multiply_ride_basis(const RideBasis& left, const RideBasis& right, bool transpose_right = false);
struct RideBody {
    glm::vec3 position, momentum, angular_momentum;
    RideBasis rotation, inverse_inertia;
    float inverse_mass;
};
struct RideVelocity {
    glm::vec3 linear, angular;
    glm::vec3 acceleration{};
};

glm::vec3 angular_velocity(const RideBody& body);
glm::vec3 ride_world_vector(const RideBasis& rotation, glm::vec3 vector);
glm::vec3 ride_local_vector(const RideBasis& rotation, glm::vec3 vector);
// G 10016030: world-space impulse at a body-local offset.
void apply_ride_impulse(RideBody& body, RideVelocity& velocity, glm::vec3 impulse, glm::vec3 local_offset);

glm::vec3 gravity_force(float mass);
// G 100158b0, before angular limiting, collision corrections and contact impulses.
RideVelocity integrate_body(RideBody& body, std::span<const glm::vec3> forces, float seconds);
} // namespace boarder
