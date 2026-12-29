#include "ride_replay.hpp"
#include "live_ride.hpp"
#include "trajectory.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <glm/matrix.hpp>
#include <stdexcept>

namespace boarder {
namespace {
static_assert(std::endian::native == std::endian::little && sizeof(float) == 4);
using Header = std::array<std::uint32_t, 6>;
constexpr std::size_t max_bytes = 16 * 1024 * 1024; // trajectory.cpp reader limit
constexpr std::size_t initial_samples = 6000; // G 1009e351, 1009edfa: one minute at 100 Hz

void check_rotation(const glm::mat3& rotation) {
    const auto products = glm::transpose(rotation) * rotation;
    for (int row = 0; row < 3; ++row)
        for (int column = 0; column < 3; ++column)
            if (!(std::abs(products[column][row] - (column == row ? 1.f : 0.f)) < .01f))
                throw std::runtime_error("Invalid ride replay orientation");
    if (!(glm::determinant(rotation) > 0)) throw std::runtime_error("Reflected ride replay orientation");
}
} // namespace

void RideReplay::append(unsigned tick, const LiveFrame& frame, const ReplayAnimation& display, float cant_angle) {
    static_assert(sizeof(Sample) == 109 && sizeof(Header) == 24);
    if (tick != size() + 1) throw std::runtime_error("Ride replay requires consecutive ticks from 1");
    // Leave space for the name terminator, one marker and the unused final slot.
    constexpr auto max_samples = (max_bytes - sizeof(Header) - 1 - 4) / sizeof(Sample) - 1;
    if (size() >= max_samples)
        throw std::runtime_error("Ride replay exceeds the trajectory size limit");
    check_rotation(frame.rotation);
    const auto position = frame.display_position();
    if (!playable_replay_position({position.x, position.y, position.z}) || !std::isfinite(cant_angle))
        throw std::runtime_error("Invalid ride replay position or cant angle");

    // G 10084b97..10084bd9 and 1009f410: copy the 104-byte display frame,
    // then the control's +28 float and the physics no-contact byte. The
    // three bytes following the flip flag are alignment, not pose fields.
    Sample sample{};
    const auto put = [&](std::size_t offset, auto value) {
        static_assert(sizeof(value) == 4);
        std::memcpy(sample.data() + offset, &value, 4);
    };
    const auto pair = [&](std::size_t offset, const ReplayBlend<ReplayClip>& blend) {
        put(offset, blend.first.index);
        put(offset + 4, blend.second.index);
        put(offset + 8, blend.first.phase);
        put(offset + 12, blend.second.phase);
        put(offset + 16, blend.second_weight);
    };
    pair(0, display.pose.first);
    pair(20, display.pose.second);
    put(40, display.pose.second_weight);
    // G 1008d98a..1008d9b6, 1008e9b9 and 1008dad7: body basis, displayed Y.
    put(44, position.x);
    put(48, position.y);
    put(52, position.z);
    for (int row = 0; row < 3; ++row)
        for (int column = 0; column < 3; ++column)
            put(56 + 4 * (3 * row + column), frame.rotation[column][row]);
    put(92, display.left_leg_adjustment);
    put(96, display.right_leg_adjustment);
    sample[100] = display.flip_output_z;
    put(104, cant_angle); // G 10096ae7..10096af7, getter 10096cf0
    sample[108] = frame.airborne;
    decode_replay_animation(sample); // Validate inactive clips too, before committing the tick.
    // G 1009ed90 and 1009e995: retain the buffer across restarts and double
    // it only when full. Reserve packed slots, not 112-byte working copies.
    if (size() == samples_.capacity())
        samples_.reserve(size() ? std::min(2 * size(), max_samples) : initial_samples);
    samples_.push_back(sample);
}

void RideReplay::save(const std::filesystem::path& file, std::string_view rider,
                      std::span<const std::uint32_t> markers, std::size_t count, Kind kind) const {
    if (count > size() || markers.empty() || markers.size() > 3 || markers.size() > count ||
        std::ranges::max(markers) >= count || (kind == Kind::standalone && !std::ranges::is_sorted(markers)))
        throw std::runtime_error("Invalid ride replay markers or extent");
    const auto fixed = sizeof(Header) + markers.size_bytes() + (count + 1) * sizeof(Sample);
    if (rider.size() >= max_bytes || fixed + rider.size() + 1 > max_bytes || rider.contains('\0'))
        throw std::runtime_error("Invalid or oversized ride replay name");
    if (!file.has_filename() || file.native().contains('\0')) throw std::runtime_error("Invalid ride replay filename");

    // G 1009ff62..100a0019 writes element counts and widths, including the
    // name terminator. The inclusive loop at 100a0038..100a0096 emits one
    // extra slot that the N-iteration loader (1009fcb1) never reads.
    const Header header{5, std::uint32_t(count), std::uint32_t(rider.size() + 1), 1,
                        std::uint32_t(markers.size()), 4};
    // G 1009e324..1009e36a fills the first 6000 slots with the invalid
    // sample from 1009f4b0 (identity basis). Never expose old samples,
    // uninitialized padding or spare storage after the buffer grows.
    Sample tail{};
    if (count < initial_samples) {
        constexpr float one = 1;
        for (const auto offset : {56, 72, 88}) std::memcpy(tail.data() + offset, &one, sizeof(one));
    }
    std::ofstream output(file, std::ios::binary | std::ios::noreplace);
    if (!output) throw std::runtime_error("Cannot create new ride replay: " + file.string());
    output.write(reinterpret_cast<const char*>(header.data()), sizeof(header));
    // G 1009ffa4..1009ffbd uses the empty string for an absent name.
    if (!rider.empty()) output.write(rider.data(), rider.size());
    output.put('\0');
    output.write(reinterpret_cast<const char*>(markers.data()), markers.size_bytes());
    output.write(reinterpret_cast<const char*>(samples_.data()), count * sizeof(Sample));
    output.write(tail.data(), tail.size());
    output.close();
    if (!output) throw std::runtime_error("Failed writing ride replay: " + file.string());
}
} // namespace boarder
