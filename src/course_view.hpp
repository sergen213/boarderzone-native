#pragma once

#include "graphics_quality.hpp"
#include "original_graphics.hpp"
#include "installation.hpp"
#include "trajectory.hpp"
#include <glm/glm.hpp>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <span>

namespace boarder {
// G 1013dd62–1013dee9: the six perspective scenes all use a plane
// extending 0.75 above and below the axis at unit distance.
inline constexpr float original_vertical_fov = 73.739795f; // 2 atan(0.75), degrees
inline constexpr float original_near_clip = .1f, original_far_clip = 320.f;

class CourseProject;
struct ViewOptions {
    std::string course;
    std::string weather = "night";
    std::string renderer;
    fs::path capture;
    int width = 1280, height = 720;
    bool size_in_pixels = false;
    static constexpr int min_frame_limit_fps = 30, max_frame_limit_fps = 1000;
    int frame_limit_fps = 0; // Zero leaves pacing to the display.
    double sample = 0;
    int benchmark_frames = 0;
    bool profile_frames = false;
    bool benchmark_window = false;
    fs::path video;
    int video_fps = 0, video_frames = 0;
    float vertical_fov = original_vertical_fov;
    GraphicsQuality quality;
    OriginalGraphics original_graphics;
    bool skip_art_pack = false;
    // An explicitly enlarged visibility cube can reach past the stock
    // far plane on a diagonal. Leave the original preset's clip intact.
    float far_clip() const {
        return quality.visibility_width > original_far_clip ? float(quality.visibility_width) : original_far_clip;
    }
    bool snow = true, lamps = true;
    bool paused = false;
    std::string recording;
    fs::path local_replay;
    std::string player, animation, board;
    std::string player_name;
    std::optional<std::uint32_t> arcade_seed;
    std::vector<std::string> comparisons;
    std::vector<fs::path> local_comparisons;
    std::optional<unsigned> menu_ghosts{};
    double seconds = 0, speed = 1;
    std::optional<int> camera; // Unset follows the live course's authored default; the viewer starts at 1.
    bool course_cameras = false; // Standalone recording: use the course's spectator shots.
    float distance = 1, wind = 0;
    std::optional<BoardTracks> tracks;
    std::optional<bool> powder;
    bool hud = false;
    float hud_scale = 1;
    int snow_density = 0, haze = 0, sunlight = 100; // Zero density follows the installed quality.
    std::optional<bool> course_fog; // Unset follows the installation's detail settings.
    fs::path ride_script, record_ride, record_replay, record_network;
    const CourseProject* ai_route_project = nullptr;
    fs::path record_book;
    bool keep_ghost = false;
    bool simulate_only = false;
    bool time_attack = false;
    bool time_qualifier = false;
    enum class CareerEvent { none, practice, qualification, downhill, exhibition };
    CareerEvent career_event = CareerEvent::none;
    std::optional<std::uint32_t> championship_practice_clock;
    // A new visit to the club rebuilds ties before the first ride saves the profile.
    std::optional<unsigned> reopened_club_revision;
    bool guide = false;
    bool menu_guide = false;
    bool goofy = false;
};

struct CameraPose {
    glm::vec3 eye;
    glm::vec3 forward;
};

struct FollowCamera {
    glm::vec3 offset;
    glm::vec3 target;
    float minimum_height;
    bool smooth = false;
};

// Hold each recorded actor and its observer through a cut. This is a
// display sample only: the replay clock and effects keep the actual time.
double smooth_chase_sample(std::span<const TrackPoint> points, double sample);
CameraPose follow_recording(std::span<const TrackPoint> points, double sample, const HeightField& grid,
                            const FollowCamera& camera);
glm::mat4 projection(int width, int height, float vertical_fov, float far_clip = original_far_clip);
nlohmann::json view_course(const Installation& game, const ViewOptions& options);
struct Championship;
struct JudgedEvent;
struct ClubStage;
class ClubHandoff;
class NetworkSession;
nlohmann::json play_course(const Installation& game, const ViewOptions& options,
                           Championship* race = nullptr, NetworkSession* network = nullptr,
                           JudgedEvent* judged = nullptr, ClubStage* club_stage = nullptr);
using ConfirmClubCeremony = bool (*)(const Installation& game, const nlohmann::json& round,
                                     bool exhibition, int next_club);
nlohmann::json run_career(const Installation& game, const fs::path& directory,
                          std::string_view action, ViewOptions& options,
                          ConfirmClubCeremony confirm_ceremony = nullptr, ClubHandoff* handoff = nullptr);
nlohmann::json view_rider(const Installation& game, const ViewOptions& options);
} // namespace boarder
