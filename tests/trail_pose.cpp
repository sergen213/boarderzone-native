#include "pose.hpp"
#include "replay_animation.hpp"
#include "replay_clock.hpp"
#include "ride_objects.hpp"
#include "trail_pose.hpp"
#include "trajectory.hpp"

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using namespace boarder;
namespace fs = std::filesystem;
using namespace std::string_view_literals;

void check(bool condition, const char* reason) {
    if (!condition) throw std::runtime_error(reason);
}

void check_point(glm::vec3 actual, glm::vec3 expected, const char* reason) {
    const auto d = actual - expected;
    check(std::abs(d.x) < .0001f && std::abs(d.y) < .0001f && std::abs(d.z) < .0001f, reason);
}

struct Fixture {
    fs::path root = fs::temp_directory_path() / ("boarderzone-trail-pose-" + std::to_string(std::random_device{}()));
    Fixture() { check(fs::create_directory(root), "Cannot create ghost trail rig fixture"); }
    ~Fixture() {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
};

void save(const fs::path& path, std::string_view bytes) {
    std::ofstream file(path, std::ios::binary);
    file.exceptions(std::ios::badbit | std::ios::failbit);
    file << bytes;
}

struct Asset {
    std::string bytes;
    void word(std::uint32_t value) {
        for (unsigned i = 0; i < 4; ++i) bytes.push_back(static_cast<char>(value >> (8 * i)));
    }
    void number(float value) { word(std::bit_cast<std::uint32_t>(value)); }
    void name(std::string_view text) { bytes += text; bytes.push_back('\0'); }
    void save_to(const fs::path& path) {
        bytes += "SIGN\0SIGN\0"sv;
        save(path, bytes);
    }
};

void make_rig(const fs::path& root) {
    fs::create_directories(root / "data/characters");
    save(root / "data/characters/player_types.txt", R"(
        player { player_config_file="rider.txt"; bone_config_file="bones.txt"; mesh_config_file="skin.txt"; };
    )");
    save(root / "rider.txt", "uniform_scale=1; board_offset={0,0,.5};");
    save(root / "skin.txt", R"(skin { skin_file="helpers.skn"; skin_name="skin"; };)");

    Asset clip;
    clip.name("BONE"); clip.word(2); clip.number(1);
    const auto track = [&](std::string_view bone, std::string_view parent, bool is_root, float x) {
        clip.name("SIGN"); clip.name(bone); clip.name(parent); clip.word(2); clip.word(is_root);
        for (float time : {0.f, 1.f})
            for (float number : {time, 0.f, 0.f, 0.f, time * x, 0.f, 0.f}) clip.number(number);
    };
    track("root", "scene", true, 0);
    track("moving", "root", false, 2);
    clip.save_to(root / "motion.skl");

    // Authored +X becomes recorded +Z. All helpers translate with the
    // child bone, but the foot span and its triangle stay nondegenerate.
    const std::array parts{
        std::pair{"skin", glm::vec2(0, 0)},
        std::pair{"point_lfoot", glm::vec2(1, 0)}, std::pair{"point_rfoot", glm::vec2(-1, 0)},
        std::pair{"point_board_triangle", glm::vec2(0, 1)},
        std::pair{"point_lhand", glm::vec2(2, 1)}, std::pair{"point_lelbow", glm::vec2(1, 1)},
        std::pair{"point_rhand", glm::vec2(3, -2)}, std::pair{"point_relbow", glm::vec2(0, -2)},
    };
    Asset skin;
    skin.name("SKIN"); skin.word(parts.size()); skin.word(1); skin.word(0); skin.name("moving");
    auto rig = std::string(R"(
        bone_config { def_skl="motion.skl"; info_skin="helpers.skn"; };
        sequence_data { seq { handle="canting_down0"; filename="motion.skl"; }; };
        info_skin {
    )");
    for (const auto& [name, xy] : parts) {
        skin.name("SIGN"); skin.name(name); skin.word(1); skin.word(0);
        skin.number(xy.x); skin.number(xy.y); skin.number(0); skin.number(1); skin.word(0);
        if (std::string_view(name) != "skin") rig += std::string("skin_point { handle=\"") + name + "\"; };";
    }
    skin.save_to(root / "helpers.skn");
    save(root / "bones.txt", rig + "};");
}

glm::vec3 forward(const BoardFrame& board) {
    return {board.rotation[2], board.rotation[5], board.rotation[8]};
}

void ghost_dispatch(const Installation& game) {
    std::vector<ReplayAnimation> records(8);
    records[1].pose.first.first.phase = .25f;
    records[2].flip_output_z = true;
    records[7].pose.first.first.phase = .75f;
    records[7].flip_output_z = true;
    const PoseSampler rig(game, "rider.txt", std::move(records));
    TrailPoseSampler effects(rig);
    Trajectory track;
    for (int i = 0; i < 8; ++i) {
        track.points.push_back({10.f + 4.f * i, 3, 8.f + 4.f * i});
        track.orientations.emplace_back(1.f);
    }
    track.orientations[1] = track.orientations[2] = glm::mat3({0,0,-1}, {0,1,0}, {1,0,0});

    ReplayAnimation received{}; // canting_down0 at phase zero, with no blend or reflection
    const glm::vec3 remote{8, 2, 7};
    check_point(effects.placed(received, remote, track.orientations[1]).left_hand, {10, 2, 8},
                "Remote hand did not use the current predicted basis");
    received.pose.first.first.phase = .25f;
    check_point(effects.placed(received, remote, track.orientations[1]).left_hand, {10.5f, 2, 8},
                "Remote hand retained an old clip after an in-place pose update");

    const auto check_constructor_board = [&] {
        const auto board = effects.published_board(track);
        check(board.position == glm::vec3(0) && board.rotation == RideBasis{1,0,0, 0,1,0, 0,0,1},
              "Cold actor fabricated a board attachment before publishing one");
    };
    check_constructor_board();

    // The skin is still neutral, but the current Geometry is a 45-degree
    // blend, not either record's basis or the board's identity basis.
    const glm::vec3 midpoint{12, 3, 10};
    const ReplayPair first_pair{0, 1, .5f};
    const auto first = effects.recorded(track, first_pair, midpoint);
    const float diagonal = std::sqrt(.5f);
    check(first.body == midpoint, "Body mark did not use the current Geometry origin alone");
    check_point(first.left_hand, midpoint + glm::vec3(2, 0, 4) * diagonal, "Wrong neutral left hand at first dispatch");
    check_point(first.left_elbow, midpoint + glm::vec3(1, 0, 3) * diagonal, "Wrong neutral left elbow at first dispatch");
    check_point(first.right_hand, midpoint + glm::vec3(6, 0, 2) * diagonal, "Wrong neutral right hand at first dispatch");
    check_point(first.right_elbow, midpoint + glm::vec3(3, 0, -1) * diagonal, "Wrong neutral right elbow at first dispatch");
    effects.publish(first_pair, true);
    const auto shown = effects.published_board(track);
    check_point(shown.position, {15, 3, 12}, "First publication used interpolated Geometry rather than following placement");
    check_point(forward(shown), {1, 0, 0}, "First board did not use the destination basis");

    effects.publish({1, 2, 0}, false);
    const auto hidden = effects.published_board(track);
    check_point(hidden.position, {18, 3, 16}, "Hidden board didn't move with prior helper skin and following placement");
    check_point(forward(hidden), {-1, 0, 0}, "Hidden publication lost the destination flip");
    effects.publish({2, 3, 1}, false);
    effects.publish({3, 4, 0}, true);
    effects.publish({4, 5, 1}, true);
    effects.publish({5, 6, 0}, true);

    const glm::vec3 current{34, 3, 32};
    check_point(effects.recorded(track, {6, 7, 0}, current).left_hand, current + glm::vec3(-1, 0, 2.5f),
                "Hidden ticks spent the raw helper cadence or refresh happened before emission");
    effects.publish({6, 7, 0}, true);
    check_point(effects.recorded(track, {6, 7, 0}, current).left_hand, current + glm::vec3(-1, 0, -3.5f),
                "Accepted phase zero missed the destination's reflected helper skin");

    effects.reset(true);
    check_point(effects.published_board(track).position, {38, 3, 35}, "In-place reset erased the old board publication");
    check_point(effects.recorded(track, first_pair, midpoint).left_hand, first.left_hand,
                "In-place reset retained the old helper skin for hands");
    effects.publish({0, 1, 0}, false);
    check_point(effects.published_board(track).position, {15.5f, 3, 12},
                "New hidden publication after reset did not use the neutral helper skin");
    effects.reset(false);
    check_constructor_board();
}
} // namespace

int main() try {
    const Fixture fixture;
    make_rig(fixture.root);
    ghost_dispatch(Installation(fixture.root));
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
