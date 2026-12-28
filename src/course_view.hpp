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
    double sample = 0;
    int benchmark_frames = 0;
    fs::path video;
    int video_fps = 0, video_frames = 0;
    float vertical_fov = original_vertical_fov;
    GraphicsQuality quality;
    OriginalGraphics original_graphics;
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
    double seconds = 0, speed = 1;
    std::optional<int> camera; // Unset follows the live course's authored default; the viewer starts at 1.
    float distance = 1, wind = 0;
    std::optional<BoardTracks> tracks;
    std::optional<bool> powder;
    bool hud = false;
    float hud_scale = 1;
    int snow_density = 0, haze = 0, sunlight = 100; // Zero density follows the installed quality.
    std::optional<bool> course_fog; // Unset follows the installation's detail settings.
    fs::path ride_script, record_ride, record_replay;
    const CourseProject* ai_route_project = nullptr;
    fs::path record_book;
    bool keep_ghost = false;
    bool simulate_only = false;
    bool time_attack = false;
    bool time_qualifier = false;
    enum class CareerEvent { none, practice, qualification, downhill, exhibition };
    CareerEvent career_event = CareerEvent::none;
    bool guide = false;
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

CameraPose follow_recording(std::span<const TrackPoint> points, double sample, const HeightField& grid,
                            const FollowCamera& camera);
glm::mat4 projection(int width, int height, float vertical_fov, float far_clip = original_far_clip);
nlohmann::json view_course(const Installation& game, const ViewOptions& options);
struct Championship;
class NetworkSession;
nlohmann::json play_course(const Installation& game, const ViewOptions& options,
                           Championship* race = nullptr, NetworkSession* network = nullptr);
nlohmann::json run_career(const Installation& game, const fs::path& directory,
                          std::string_view action, ViewOptions& options);
nlohmann::json view_rider(const Installation& game, const ViewOptions& options);
} // namespace boarder
