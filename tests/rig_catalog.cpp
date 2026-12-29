#include "board_config.hpp"
#include "pose.hpp"
#include "replay_clock.hpp"
#include "ride_legs.hpp"
#include "rider_config.hpp"
#include "roster_items.hpp"
#include "surrender/hx.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using namespace boarder;
constexpr unsigned skin_count = 4;
constexpr unsigned handle_count = 44;
constexpr unsigned standing = 0, crouching = 2, ollie = 10;

void check(bool condition, std::string_view message) {
    if (!condition) throw std::runtime_error(std::string(message));
}

struct Outfit {
    std::string player, bone_config, mesh_config;
};

std::vector<Outfit> outfits(const Installation& game) {
    const auto roster = read_settings(game.require("data/characters/player_types.txt"));
    std::map<std::string, const Settings*> configs;
    for (const auto& entry : roster) {
        if (entry.name != "player") continue;
        const auto key = resource_key(text(entry.children, "player_config_file"));
        check(configs.emplace(key, &entry.children).second, "Duplicate rider registration: " + key);
    }
    std::vector<Outfit> result;
    const auto add = [&](std::string_view id) {
        auto key = resource_key("data/characters/" + std::string(id) + "/plrcnf.txt");
        const auto row = configs.find(key);
        check(row != configs.end(), "Missing rider registration: " + key);
        const auto& config = *row->second;
        result.push_back({std::move(key), resource_key(text(config, "bone_config_file")),
                          resource_key(text(config, "mesh_config_file"))});
    };
    for (const auto id : playable_riders) add(id);
    // The 30 career outfit registrations are not extra menu characters.
    // Guide and the incomplete Ghost_1 are neither menu riders nor outfits.
    for (unsigned i = 1; i <= 30; ++i) add("bulk_" + std::to_string(i));
    return result;
}

using MeshFiles = std::map<std::string, surrender::Database>;
void check_registration(const Installation& game, const Outfit& outfit, const PoseSampler& rig, MeshFiles& files) {
    const auto config = read_settings(game.require(outfit.mesh_config));
    const auto& settings = block(config, "skin");
    const auto skins = rig.skins();
    check(skins.size() == skin_count, "Expected four registered body levels");
    check(std::isfinite(rig.uniform_scale()) && rig.uniform_scale() > 0, "Invalid rider scale");
    for (unsigned i = 0; i < skins.size(); ++i) {
        const auto& skin = skins[i];
        const auto suffix = "_lod" + std::to_string(i);
        const auto mesh_path = resource_key(text(settings, "mesh_file" + suffix, text(settings, "mesh_file")));
        const auto skin_path = resource_key(text(settings, "skin_file" + suffix, text(settings, "skin_file")));
        check(skin.slot == i && skin.mesh_file == mesh_path && skin.skin_file == skin_path &&
              skin.mesh_name == text(settings, "skin_mesh_name" + suffix) &&
              skin.skin_name == text(settings, "skin_name" + suffix), "Wrong HX/SKN pair at " + suffix);
        check(std::isfinite(skin.pixels) && skin.pixels > 0 &&
              skin.pixels == number(settings, "visible_pixel_radius" + suffix), "Wrong LOD cutoff at " + suffix);
        auto file = files.find(mesh_path);
        if (file == files.end()) file = files.emplace(mesh_path, surrender::load_hx(game.require(mesh_path))).first;
        const auto& mesh = rider_mesh(file->second, skin.mesh_name);
        check(skin.vertices == mesh.positions.size(), "HX/SKN vertex count mismatch for " + skin.mesh_name);
        if (i) {
            check(skin.vertices < skins[i - 1].vertices && skin.pixels < skins[i - 1].pixels,
                  "Distant body level did not reduce detail at " + suffix);
        }
    }
}

auto single_clip(unsigned index, float phase) {
    ReplayAnimation frame{};
    frame.pose.first.first = {index, phase};
    return frame;
}

bool finite(const auto& v) {
    for (glm::length_t i = 0; i < v.length(); ++i)
        if (!std::isfinite(v[i])) return false;
    return true;
}

void check_pose(const RiderPose& pose, std::size_t vertices, bool flipped) {
    check(pose.flip_z == flipped, "Wrong output stance");
    check(pose.positions.size() == vertices && vertices >= 3, "Wrong posed vertex count");
    for (glm::length_t i = 0; i < 4; ++i)
        check(finite(pose.board[i]), "Non-finite board frame");
    const auto basis = glm::dmat3(pose.board);
    check(std::abs(glm::determinant(basis) - 1) < 1e-6, "Board frame lost handedness or became singular");
    for (glm::length_t i = 0; i < 3; ++i) {
        check(std::abs(glm::length(basis[i]) - 1) < 1e-6 && pose.board[i].w == 0,
              "Board frame axis is not a unit direction");
    }
    check(pose.board[3].w == 1 && glm::length(glm::dvec3(pose.board[3])) < 4, "Invalid rider-local board origin");
    glm::dvec3 low = pose.positions.front(), high = low;
    for (const auto& p : pose.positions) {
        check(finite(p), "Non-finite skinned vertex");
        low = glm::min(low, p);
        high = glm::max(high, p);
    }
    const auto span = high - low;
    check(std::min({span.x, span.y, span.z}) > .02 && glm::length(span) < 4,
          "Collapsed or oversized rider geometry");
}

constexpr std::array phases{0.f, .37f, .63f, 1.f};
constexpr std::array<std::string_view, 6> landmarks{
    "point_head", "point_spine3", "point_lhand", "point_rhand", "point_lfoot", "point_rfoot"};
using Points = std::array<glm::vec3, landmarks.size()>;
using Motion = std::array<Points, phases.size()>;

bool moved(const Points& a, const Points& b, float metres) {
    for (std::size_t i = 0; i < a.size(); ++i)
        if (glm::distance(a[i], b[i]) > metres) return true;
    return false;
}

std::size_t check_named_sequences(const Installation& game, const Outfit& outfit, PoseSampler& rig) {
    const auto registered = rider_sequences(read_settings(game.require(outfit.bone_config)));
    check(registered.size() == handle_count, "Incomplete registered animation set");
    std::array<unsigned, landmarks.size()> handles;
    std::ranges::transform(landmarks, handles.begin(), [&](auto name) { return rig.info_point(name); });
    std::set<std::string> files;
    std::array<Motion, handle_count> motions;
    for (unsigned index = 0; index < handle_count; ++index) {
        const auto name = ReplayClip{index, 0}.handle();
        try {
            const auto row = registered.find(name);
            check(row != registered.end(), "Missing animation handle");
            check(files.emplace(resource_key(row->second.filename)).second, "Two named clips share one source file");
            auto& motion = motions[index];
            for (std::size_t i = 0; i < phases.size(); ++i) {
                const auto frame = single_clip(index, phases[i]);
                rig.set_live_pose(frame);
                check_pose(rig.live_pose(), rig.skins().front().vertices, false);
                rig.info_points(handles, motion[i], frame);
                for (const auto& point : motion[i])
                    check(finite(point) && glm::length(point) < 4, "Invalid rider helper position");
            }
            // A held animation is allowed (fall_roll is one). Two authored
            // sequences must still not resolve to the same landmark motion.
            for (unsigned prior = 0; prior < index; ++prior) {
                bool distinct = false;
                for (std::size_t i = 0; i < phases.size() && !distinct; ++i)
                    distinct = moved(motion[i], motions[prior][i], .0001f);
                check(distinct, "Indistinguishable from " + std::string(ReplayClip{prior, 0}.handle()));
            }
            if (index == ollie)
                check(moved(motion.front(), motion[2], .05f), "Ollie did not move between the first and interior pose");
        } catch (const std::exception& error) {
            throw std::runtime_error(std::string(name) + ": " + error.what());
        }
    }
    return files.size();
}

void check_switch(PoseSampler& rig) {
    constexpr float fraction = .375f;
    std::array frames{single_clip(standing, .31f), single_clip(crouching, .63f)};
    frames[0].left_leg_adjustment = .03125f;
    frames[0].right_leg_adjustment = .15625f;
    frames[1].left_leg_adjustment = .15625f;
    frames[1].right_leg_adjustment = -.03125f;
    frames[1].flip_output_z = true;
    const auto neutral = single_clip(crouching, .63f);

    // Raw terrain probes follow the stance but must never use the display IK.
    const auto unflipped = rig.sample_feet(neutral);
    const auto flipped = rig.sample_feet(frames[1]);
    const std::array raw{unflipped.left_foot, unflipped.right_foot, unflipped.left_helper,
                         unflipped.right_helper, unflipped.triangle};
    const std::array mirrored{flipped.left_foot, flipped.right_foot, flipped.left_helper,
                              flipped.right_helper, flipped.triangle};
    for (std::size_t i = 0; i < raw.size(); ++i)
        check(glm::distance(raw[i] * glm::vec3(1, 1, -1), mirrored[i]) < 1e-5f,
              "Flipped physics helpers were corrected or reflected incorrectly");
    const auto span = glm::distance(unflipped.left_helper, unflipped.right_helper);
    check(span > .2f && span < .8f, "Nonphysical distance between the boots");
    const auto height = [&](const ReplayAnimation& frame, const RideLegPose& feet) {
        return glm::distance(rig.head_markers(frame).head, (feet.left_helper + feet.right_helper) * .5f);
    };
    const auto upright = single_clip(standing, .63f);
    check(height(upright, rig.sample_feet(upright)) > height(neutral, unflipped) + .1f,
          "The crouched rider is not lower than the standing rider");

    // The destination supplies the clip and flip as soon as stance changes,
    // but each signed leg adjustment still interpolates across the tick.
    auto intermediate = frames[1];
    intermediate.left_leg_adjustment = std::lerp(frames[0].left_leg_adjustment, frames[1].left_leg_adjustment, fraction);
    intermediate.right_leg_adjustment = std::lerp(frames[0].right_leg_adjustment, frames[1].right_leg_adjustment, fraction);
    rig.set_live_pose(intermediate);
    std::array<std::vector<glm::dvec3>, skin_count> expected;
    const auto board = rig.live_pose(std::nullopt).board;
    for (unsigned i = 0; i < expected.size(); ++i) {
        const auto pose = rig.live_pose(i);
        check_pose(pose, rig.skins()[i].vertices, true);
        check(pose.board == board, "Body LOD changed the board attachment");
        // Positions are scratch owned by the sampler and get overwritten below.
        expected[i].assign(pose.positions.begin(), pose.positions.end());
    }
    rig.set_live_pose(neutral);
    const auto lift = glm::distance(glm::dvec3(board[3]), glm::dvec3(rig.live_pose(std::nullopt).board[3]));
    check(lift > .002 && lift < .3, "Leg correction did not move the board by a plausible amount");
    for (unsigned i = 0; i < expected.size(); ++i) {
        const auto pose = rig.live_pose(i);
        check_pose(pose, expected[i].size(), false);
        double displacement = 0;
        for (std::size_t v = 0; v < pose.positions.size(); ++v)
            displacement = std::max(displacement, glm::distance(pose.positions[v], expected[i][v]));
        check(displacement > .002 && displacement < .4, "Leg correction did not plausibly deform this body level");
    }

    rig.begin_review(frames);
    const ReplayPair stance_switch{0, 1, fraction};
    for (unsigned i = 0; i < expected.size(); ++i) {
        const auto pose = rig.sample_replay(stance_switch, i);
        check_pose(pose, expected[i].size(), true);
        for (glm::length_t c = 0; c < 4; ++c)
            check(glm::distance(pose.board[c], board[c]) < 1e-6, "Stance switch changed the interpolated board frame");
        check(std::ranges::equal(pose.positions, expected[i], [](const auto& a, const auto& b) {
            return glm::distance(a, b) < 1e-6;
        }), "Stance switch changed the interpolated skin geometry");
    }
    rig.end_review();
}
} // namespace

int main(int argc, char** argv) try {
    if (argc != 2) {
        std::cerr << "Usage: test_rig_catalog GAME_DIR\n";
        return 2;
    }
    const Installation game(argv[1]);
    const auto roster = outfits(game);
    MeshFiles mesh_files;
    std::set<std::string> skeletons, skin_files;
    std::size_t levels = 0, clips = 0;
    for (const auto& outfit : roster) {
        try {
            PoseSampler rig(game, outfit.player, single_clip(standing, .5f));
            check_registration(game, outfit, rig, mesh_files);
            check_switch(rig);
            // Outfits sharing a rig reuse its named-clip coverage, not its
            // independently registered skins or board attachment.
            if (skeletons.insert(outfit.bone_config).second) clips += check_named_sequences(game, outfit, rig);
            levels += rig.skins().size();
            for (const auto& skin : rig.skins()) skin_files.insert(skin.skin_file);
        } catch (const std::exception& error) {
            throw std::runtime_error(outfit.player + ": " + error.what());
        }
    }
    check(skeletons.size() == 2, "Expected both stock animation families");
    std::cout << nlohmann::json({{"menu_riders", playable_riders.size()},
                                {"alternate_outfits", roster.size() - playable_riders.size()},
                                {"skin_registrations", levels}, {"flipped_skin_samples", levels},
                                {"hx_files", mesh_files.size()}, {"skn_files", skin_files.size()},
                                {"animation_rigs", skeletons.size()}, {"named_sequences", clips},
                                {"named_sequence_samples", clips * phases.size()}}).dump(2) << '\n';
} catch (const std::exception& error) {
    std::cerr << "Rig catalog: " << error.what() << '\n';
    return 1;
}
