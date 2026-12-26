#include "remote_pose.hpp"

#include <iostream>
#include <stdexcept>

namespace {
void nested_pose() {
    const boarder::ReplayAnimation display{
        {{{5, .125f}, {14, .25f}, .375f}, {{35, .5f}, {43, .625f}, .75f}, .875f},
        -.125f, .125f, true};
    const auto sample = boarder::remote_pose_sample(display);
    const auto& a = sample.pose.first;
    const auto& b = sample.pose.second;
    // Decoder outputs for unsigned counts 31, 63, 95, 127, 159, 191, 223.
    if (a.first.index != 5 || a.first.phase != .121568635f ||
        a.second.index != 14 || a.second.phase != .247058839f || a.second_weight != .372549027f ||
        b.first.index != 35 || b.first.phase != .498039246f ||
        b.second.index != 43 || b.second.phase != .623529434f || b.second_weight != .749019623f ||
        sample.pose.second_weight != .874509871f)
        throw std::runtime_error("Remote clip order, phase or blend quantization changed");
    if (!sample.flip_output_z || sample.left_leg_adjustment != -.13f || sample.right_leg_adjustment != .12f)
        throw std::runtime_error("Remote pose lost the flip or truncated leg offsets before biasing");
}

void fraction_limits() {
    const boarder::ReplayAnimation display{
        {{{0, -.1f}, {1, 1.1f}, -1.f}, {{2, 1.f}, {3, .99999994f}, 2.f}, 1.f},
        .01f, -.01f, false};
    const auto sample = boarder::remote_pose_sample(display);
    const auto& pose = sample.pose;
    if (pose.first.first.phase != 0 || pose.first.second.phase != 1 || pose.first.second_weight != 0 ||
        pose.second.first.phase != 1 || pose.second.second.phase != .996078491f ||
        pose.second.second_weight != 1 || pose.second_weight != 1)
        throw std::runtime_error("Remote animation did not clamp before truncation or lost an inactive pair");
    // .01f is just under one hundredth: the biased values truncate to 128 and 127.
    if (sample.flip_output_z || sample.left_leg_adjustment != 0 || sample.right_leg_adjustment != -.01f)
        throw std::runtime_error("Remote adjustment rounded before integer conversion");
}

void leg_wrap() {
    boarder::ReplayAnimation display{};
    display.left_leg_adjustment = -1.375f;
    display.right_leg_adjustment = 1.375f;
    const auto sample = boarder::remote_pose_sample(display);
    if (sample.left_leg_adjustment != 1.18999994f || sample.right_leg_adjustment != -1.18999994f)
        throw std::runtime_error("Remote adjustments did not wrap to unsigned bytes");
}
} // namespace

int main() try {
    nested_pose();
    fraction_limits();
    leg_wrap();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
