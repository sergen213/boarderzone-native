#include "replay_animation.hpp"

#include <array>
#include <bit>
#include <iostream>
#include <limits>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace {
using Record = std::array<char, 109>;

void word(Record& bytes, std::size_t offset, std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) bytes[offset + i] = static_cast<char>(value >> (i * 8));
}

void scalar(Record& bytes, std::size_t offset, float value) {
    word(bytes, offset, std::bit_cast<std::uint32_t>(value));
}

void expect_rejected(std::span<const char> bytes) {
    try {
        boarder::decode_replay_animation(bytes);
    } catch (const std::runtime_error&) {
        return;
    }
    throw std::runtime_error("Accepted malformed replay animation");
}

void nested_blend() {
    Record record{};
    word(record, 0, 5);
    word(record, 4, 14);
    scalar(record, 8, 0.125f);
    scalar(record, 12, 0.25f);
    scalar(record, 16, 0.375f);
    word(record, 20, 35);
    word(record, 24, 43);
    scalar(record, 28, 0.5f);
    scalar(record, 32, 1.f);
    scalar(record, 36, 0.625f);
    scalar(record, 40, 0.75f);
    scalar(record, 92, -0.125f);
    scalar(record, 96, 0.0625f);
    word(record, 100, 0x533a7000); // Nonzero padding, no flip.
    record[108] = 1;
    const auto animation = boarder::decode_replay_animation(record);
    const auto& pose = animation.pose;
    if (pose.first.first.handle() != "push" || pose.first.first.phase != 0.125f ||
        pose.first.second.handle() != "on_air" || pose.first.second.seconds(1.4f) != 0.35f ||
        pose.first.second_weight != 0.375f || pose.second.first.handle() != "trick7" ||
        pose.second.first.seconds(0.72f) != 0.36f || pose.second.second.handle() != "trick15" ||
        pose.second.second.phase != 1 || pose.second.second_weight != 0.625f || pose.second_weight != 0.75f)
        throw std::runtime_error("Incorrect nested blend or clip time");
    if (animation.flip_output_z || animation.left_leg_adjustment != -0.125f || animation.right_leg_adjustment != 0.0625f)
        throw std::runtime_error("Incorrect leg adjustments or output flip");
    record[100] = 1;
    record[108] = 0;
    const auto report = boarder::describe_replay_animation(boarder::decode_replay_animation(record));
    if (report["flip_output_z"] != true || report["pose"]["second"]["first"]["handle"] != "trick7" ||
        report["pose"]["second"]["first"]["phase"] != 0.5 || report["pose"]["second_weight"] != 0.75)
        throw std::runtime_error("Incorrect reported clip, phase, blend or flip");
}

void invalid_samples() {
    Record record{};
    expect_rejected({record.data(), record.size() - 1});
    word(record, 24, 44);
    expect_rejected(record);
    word(record, 24, 0);
    scalar(record, 8, -0.01f);
    expect_rejected(record);
    scalar(record, 8, 0);
    scalar(record, 40, 1.01f);
    expect_rejected(record);
    scalar(record, 40, 0);
    scalar(record, 96, std::numeric_limits<float>::quiet_NaN());
    expect_rejected(record);
    scalar(record, 96, 0);
    record[100] = 2;
    expect_rejected(record);
}
} // namespace

int main() try {
    nested_blend();
    invalid_samples();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
