#include "dust_launch.hpp"
#include "ride_forces.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace boarder {
DustEmitter DustEmitter::load(const Settings& settings) {
    // G 10111530 registers these defaults before reading the emitter file.
    const auto parameter = [&](std::string_view name, float fallback, float low = 0, float high = 10) {
        const float value = number(settings, name, fallback);
        if (!(value >= low && value <= high)) throw std::runtime_error("Invalid spray parameter: " + std::string(name));
        return value;
    };
    DustEmitter emitter;
    emitter.enabled = number(settings, "thingie_enabled", 1) != 0;
    emitter.interval = parameter("emit_time", .03f, .01f);
    emitter.minimum_distance = parameter("min_distance", .16f, 0, 100);
    emitter.color = vector3(settings, "snow_color", glm::vec3(1));
    if (glm::any(glm::lessThan(emitter.color, glm::vec3(0))) || glm::any(glm::greaterThan(emitter.color, glm::vec3(1))))
        throw std::runtime_error("Invalid spray parameter: snow_color");
    emitter.light_weight = parameter("snow_lightning_percentage", .2f, 0, 1);
    emitter.side_amount_ = parameter("board_side_normal_amount", .2f);
    emitter.normal_amount_ = parameter("ground_normal_amount", .5f);
    emitter.direction_amount_ = parameter("board_direction_amount", .3f, -10);
    emitter.velocity_amount_ = parameter("velocity_direction_amount", 0, -10);
    emitter.speed_coefficient_ = parameter("speed_coefficient", 5);
    emitter.cant_stream_ = parameter("canting_stream_percentage", .85f, 0, 1);
    emitter.stream_length_ = parameter("canting_stream_length", 2);
    emitter.cant_boost_ = parameter("canting_boost", 1.5f);
    emitter.size_from_speed_ = parameter("initial_size_from_speed", .1f);
    emitter.minimum_size_ = parameter("minimum_size", .2f);
    emitter.material_size_weight_ = parameter("mat_amount_to_initial_size", 1, 0, 1);
    emitter.material_size_coefficient_ = parameter("mat_amount_initial_size_coef", 1);
    emitter.base_growth_ = parameter("base_growth", .5f);
    emitter.growth_linearity_ = parameter("dust_growth_speed_coef_linearity", .7f, 0, 1);
    emitter.speed_growth_ = parameter("speed_growth_rate", 1, -10);
    emitter.cant_growth_ = parameter("canting_growth", .9f, 0, 1);
    emitter.material_linearity_ = parameter("dust_material_speed_coef_linearity", .95f, 0, 1);
    emitter.speed_material_ = parameter("speed_material_amount", 1);
    emitter.cant_material_ = parameter("canting_material_amount", .9f, 0, 1);
    emitter.flow_percentage_ = parameter("material_flow_percentage", .1f, -10);
    emitter.constant_flow_ = parameter("constant_material_flow", .2f, -10);
    emitter.minimum_speed_ = parameter("minimum_position_speed_coefficient", .1f, -10);
    emitter.maximum_speed_ = parameter("maximum_position_speed_coefficient", .3f, -10);
    const float positions = number(settings, "number_of_positions", 3);
    if (positions < 1 || double(positions) > std::numeric_limits<int>::max() || std::trunc(positions) != positions)
        throw std::runtime_error("Invalid dust number_of_positions");
    emitter.positions_ = int(positions);
    return emitter;
}

std::optional<DustLaunch> DustEmitter::launch(const DustSource& source) {
    // G 10110FB2: the two speed curves blend speed toward its square root.
    const auto v = source.velocity;
    const double xx = double(v.x) * v.x, yy = double(v.y) * v.y, zz = double(v.z) * v.z;
    const double norm = xx + zz + yy;
    if (!(norm <= std::numeric_limits<float>::max()) || !std::isfinite(source.cant) || !std::isfinite(source.material))
        return std::nullopt;
    const float squared = float(norm);
    const double magnitude = std::sqrt(double(squared));
    const float speed = float(magnitude), root = float(std::sqrt(magnitude));
    const float cant = std::min(1.f, std::abs(source.cant) * cant_boost_);
    const auto curve = [=](float weight) { return (1.0 - weight) * speed + double(weight) * root; };
    const auto tilt = [=](float weight) { return 1.0 - weight + double(weight) * cant; };
    const double amount = std::min(1.0, curve(material_linearity_) * speed_material_ * tilt(cant_material_) * source.material);
    const double flow = constant_flow_ + flow_percentage_ * amount;
    if (!(flow > 0) || std::abs(amount) * 255 > std::numeric_limits<float>::max() ||
        flow * 255 > std::numeric_limits<float>::max()) return std::nullopt;

    glm::vec3 stream = side_amount_ * source.side + (source.reverse ? direction_amount_ : -direction_amount_) * source.direction
                     + normal_amount_ * source.normal;
    double stream_z = stream.z;
    if (velocity_amount_ != 0 && speed != 0) {
        // G 10111165 tests the component sum, then uses HTL Inv_Sqrt,
        // not division by the already rounded speed.
        const auto direction = double(v.z) + v.y + v.x == 0 ? glm::vec3(1, 0, 0) :
            glm::vec3(glm::dvec3(v) * ride_inverse_root(float(zz + yy + xx)));
        stream.x += velocity_amount_ * direction.x;
        stream.y += velocity_amount_ * direction.y;
        stream_z += double(velocity_amount_) * direction.z;
    }
    const double length = 1.0 - cant_stream_ + double(stream_length_) * cant_stream_ * cant;
    const double strength = length * (double(speed_coefficient_) * root) * source.material;
    if (std::abs(strength) > std::numeric_limits<float>::max()) return std::nullopt;
    // G 10111320 cycles backwards and never reaches the maximum endpoint.
    // The phase stays wide. X and Y spill their endpoints and interpolated
    // offsets; Z keeps both endpoints in registers until the final add.
    const int next = index_ == 0 ? positions_ - 1 : index_ - 1;
    const double phase = double(next) / positions_;
    const auto sample = [&](float component) {
        const float scaled = component * float(strength);
        const float low = minimum_speed_ * scaled;
        return low + float((maximum_speed_ * scaled - low) * phase);
    };
    const float scaled_z = float(stream_z * float(strength));
    const double low_z = double(minimum_speed_) * scaled_z;
    const glm::vec3 velocity{sample(stream.x), sample(stream.y),
                             float(low_z + (double(maximum_speed_) * scaled_z - low_z) * phase)};

    const double scale = 1.0 + material_size_weight_ * (double(material_size_coefficient_) * source.material - 1.0);
    const double initial_size = scale * (double(size_from_speed_) * root + minimum_size_);
    if (std::abs(initial_size) > std::numeric_limits<float>::max()) return std::nullopt;
    const float size = float(initial_size);
    const float growth = float((base_growth_ + speed_growth_ * curve(growth_linearity_)) * tilt(cant_growth_));
    auto position = source.position;
    const double height = position.y - double(.35f) * size;
    if (std::abs(height) > std::numeric_limits<float>::max()) return std::nullopt;
    position.y = float(height);
    const auto finite = [](glm::vec3 vector) {
        return std::isfinite(vector.x) && std::isfinite(vector.y) && std::isfinite(vector.z);
    };
    if (!finite(velocity) || !finite(position)) return std::nullopt;
    index_ = next;
    // G 101113F8 -> 10114B40: offset before packing; only growth is signed.
    const auto fixed = [](float value) {
        // x87 integer overflow produces the indefinite value (low word zero).
        const double scaled = double(value) * 2048;
        return std::abs(scaled) < 0x1p63 ? std::int64_t(scaled) : std::int64_t(0);
    };
    const auto packed_size = std::uint16_t(fixed(size));
    const auto packed_growth = std::int16_t(fixed(growth));
    return DustLaunch{position, velocity, packed_size / 2048.f, packed_growth / 2048.f,
                      float(255 * amount), 255 * float(flow)};
}
} // namespace boarder
