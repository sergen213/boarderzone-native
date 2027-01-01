#pragma once

#include "installation.hpp"
#include "replay_animation.hpp"
#include "rider_body.hpp"
#include "world_config.hpp"
#include <cstddef>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace surrender { struct Mesh; }

namespace boarder {
class ModelAxes;
struct BoardConfig;
struct BoardPlacement;
struct RideLegPose;
struct RideBody;
struct BoardFrame;
struct RecordedRig;
struct ReplayPair;
struct Trajectory;
// Sample an SKL or a v5 DAT's corrected clip blends in authored skeleton
// space, before world placement. Both paths are game-relative.
nlohmann::json inspect_pose(const Installation& game, std::string_view character_config,
                            std::string_view animation_file, double seconds);

struct BoardGeometry {
    std::vector<glm::dvec3> vertices; // metres, in HX index order
    glm::vec2 half_extent; // positive X/Z maxima for the four board probes
    void turn_for_goofy();
};

// In registration order. The authored slot may differ from the compact
// sampling index when a character omits intermediate levels.
struct RiderSkin {
    unsigned slot;
    std::string mesh_file, mesh_name;
    float pixels;
    std::size_t vertices;
    std::string skin_file, skin_name;
};

struct RiderPose {
    // Scaled skeleton coordinates in SKN vertex order. Reused on the next sample.
    std::span<const glm::dvec3> positions;
    // Rigid attachment of the scaled deck to the same space.
    glm::dmat4 board;
    // Output-space flag, not applied here. False for raw SKL.
    bool flip_z = false;
};

// Info-skin points in rider-local metres, including the output-Z reflection.
struct HeadMarkers {
    glm::vec3 head, left_shoulder, right_shoulder, spine;
};
class PoseSampler {
public:
    PoseSampler(const Installation& game, std::string_view player_config, std::string_view animation_file);
    // Take ownership of records already decoded alongside the trajectory.
    PoseSampler(const Installation& game, std::string_view player_config, std::vector<ReplayAnimation> animations);
    // Live clips bind on first use. The installation must outlive this sampler.
    PoseSampler(const Installation& game, std::string_view player_config, ReplayAnimation initial);
    ~PoseSampler();
    PoseSampler(const PoseSampler&) = delete;
    PoseSampler& operator=(const PoseSampler&) = delete;

    double duration() const;
    // Menu skeletons stay at the selected item's anchor, unlike a raw clip preview.
    void suppress_root_motion();
    glm::dvec3 board_offset() const;
    std::string_view player_config() const;
    const std::string& shadow_file() const;
    const Settings& mesh_settings() const;
    // File previews bind one skin; live and decoded replays bind all.
    std::span<const RiderSkin> skins() const;
    float uniform_scale() const;
    // DAT previews blend adjacent local poses; inspect_pose stays tick-based.
    // Index into skins(), or nullopt for board attachment without a body.
    RiderPose sample(double seconds, std::optional<unsigned> level = 0);
    // On-course playback can have a distinct destination even at fraction zero.
    bool has_sampled_replay(ReplayPair pair) const;
    RiderPose sample_replay(ReplayPair pair, std::optional<unsigned> level = 0);
    // Temporarily borrow the sealed records on the equipped rider's own rig.
    // Detach before restarting the live rider or destroying its recording.
    void begin_review(std::span<const ReplayAnimation> poses);
    void end_review();

    // Live only. Each tick resolves the corrected skeleton and foot frame.
    void set_live_pose(const ReplayAnimation& animation);
    // Physics uses the uncorrected hierarchy before display IK.
    RideLegPose sample_feet(const ReplayAnimation& animation);
    // Config-order info-skin handles. Output is rider-local metres, before
    // display IK and with the animation's Z reflection already applied.
    unsigned info_point(std::string_view name) const;
    void info_points(std::span<const unsigned> indices, std::span<glm::vec3> points,
                     const ReplayAnimation& animation) const;
    const ReplayAnimation& recorded_animation(std::size_t index) const;
    // A missing held record selects the neutral information skin after reset.
    const ReplayAnimation& helper_animation(std::optional<std::size_t> index) const;
    // Camera refreshes use the raw hierarchy, independently of the display pose.
    HeadMarkers head_markers(const ReplayAnimation& animation);
    HeadMarkers recorded_head_markers(std::size_t index);
    glm::vec2 board_half_extent(const Installation& game, const BoardConfig& board) const;
    BoardGeometry board_geometry(const surrender::Mesh& mesh, const Settings& triangle_config,
                                 const BoardPlacement& placement, const ModelAxes& axes) const;
    // Place held board contacts using the independently published record.
    BoardFrame published_board(const Trajectory& recording, RecordedRig state) const;
    // Absolute deck placement from the currently sampled, leg-corrected display pose.
    BoardFrame display_board(const RideBody& body) const;
    // Board axes and origin of the composed skeleton (live pose or last
    // sample) in the drawn rider's local metres, without mesh scaling.
    glm::mat4 composed_deck() const;
    // Skin only on demand. The returned span borrows the sampler's storage.
    RiderPose live_pose(std::optional<unsigned> level = 0);

    // Snow capsules around the composed skeleton (live pose or last sample),
    // without skinning. placement maps the drawn rider's local metres, stance
    // reflection included, to the world. Radius 0 marks a part a custom rig
    // has no bones for.
    BodyCapsules body_capsules(const glm::mat4& placement);

private:
    struct Data;
    std::unique_ptr<Data> data_;
    friend nlohmann::json inspect_pose(const Installation&, std::string_view, std::string_view, double);
};
} // namespace boarder
