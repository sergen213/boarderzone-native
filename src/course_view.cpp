#include "course_view.hpp"
#include "detail_arguments.hpp"
#include "rider_coating.hpp"
#include "enhanced_art.hpp"
#include "follow_camera.hpp"
#include "frame_pacer.hpp"
#include "ride_surface.hpp"
#include "keyboard_bindings.hpp"
#include "ride_device.hpp"
#include "gamepad.hpp"
#include "gamepad_navigation.hpp"
#include "menu_surface.hpp"
#include "live_ride.hpp"
#include "club_stage.hpp"
#include "board_config.hpp"
#include "race_field.hpp"
#include "judged_event.hpp"
#include "judged_ride.hpp"
#include "rival_pilot.hpp"
#include "network_field.hpp"
#include "network_trace.hpp"
#include "network_session.hpp"
#include "arcade.hpp"
#include "record_book.hpp"
#include "unlocks.hpp"
#include "roster_items.hpp"
#include "save_data.hpp"
#include "ride_script.hpp"
#include "route_edit.hpp"
#include "route_recorder.hpp"
#include "ride_menu.hpp"
#include "music_session.hpp"
#include "live_audio.hpp"
#include "ride_announcer.hpp"
#include "simulation_clock.hpp"
#include "snow.hpp"
#include "trail_pose.hpp"
#include "snow_drift.hpp"
#include "snow_glints.hpp"
#include "snow_interaction.hpp"
#include "powder_cloud.hpp"
#include "board_coating.hpp"
#include "tree_snow.hpp"
#include "cloud_layer.hpp"
#include "lamp_halos.hpp"
#include "sun_flare.hpp"
#include "ground_visibility.hpp"
#include "ground_draw.hpp"
#include "ghost_fade.hpp"
#include "replay_marks.hpp"
#include "replay_clock.hpp"
#include "review_actor.hpp"
#include "review_clock.hpp"
#include "review_controls.hpp"
#include "review_recording.hpp"
#include "replay_transform.hpp"
#include "replay_hud.hpp"
#include "replay_director.hpp"
#include "replay_video.hpp"
#include "replay_snapshot.hpp"
#include "replay_readout.hpp"
#include "rider_model.hpp"
#include "rider_shadow.hpp"
#include "rider_view.hpp"
#include <limits>
#include "world_config.hpp"

#include <QFile>
#include <QSettings>
#include <SDL3/SDL.h>
#include <glm/ext/matrix_transform.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <iostream>
#include <fstream>
#include <type_traits>
#include <memory>
#include <optional>
#include <variant>
#include <stdexcept>

namespace boarder {
namespace {
using Clock = std::chrono::steady_clock;
using Backend = render::Backend;
constexpr glm::vec3 up{0, -1, 0};

class Display {
    struct VideoSession {
        MenuSurface* host = MenuSurface::active();
        VideoSession() {
            if (host) host->prepare_video();
            if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) throw std::runtime_error(SDL_GetError());
            // On Wayland libdecor can dispatch the Qt navigation timer inside
            // SDL_PollEvent, even for a standalone scored ride with no host.
            set_race_input_active(true);
        }
        ~VideoSession() {
            if (host) {
                host->release_window();
                host->release_video();
            }
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            set_race_input_active(false);
        }
    } session_;
    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window_{nullptr, SDL_DestroyWindow};
public:
    std::unique_ptr<render::IRenderer> renderer;
    SDL_Window* window() const { return window_.get(); }
    SDL_Window* input_window() const {
        return session_.host ? session_.host->input_window() : window();
    }
    void pump_menu() const {
        if (session_.host) session_.host->pump();
    }
    Display(const ViewOptions& options, bool batch, const char* title) {
        render::InitOptions settings;
        if (options.benchmark_window) {
            const std::string_view driver = SDL_GetCurrentVideoDriver();
            if (driver == "offscreen" || driver == "dummy")
                throw std::runtime_error("--benchmark-window requires a display");
        }
        settings.vsync = !batch || options.benchmark_window;
        settings.profilePasses = options.benchmark_frames > 0;
        settings.bloom = options.quality.bloom;
        settings.autoExposure = options.quality.auto_exposure;
        settings.anisotropy = float(options.quality.anisotropy);
        settings.msaaSamples = options.quality.samples;
        settings.rayShadows = options.quality.ray_occlusion || options.quality.ray_bounce ||
                              options.quality.ray_reflections || (options.quality.ray_shadows && options.sunlight > 0);
        std::string failures;
        for (const auto backend : {Backend::Vulkan, Backend::OpenGL}) {
            if (!options.renderer.empty() && options.renderer != render::backendName(backend)) continue;
            render::prepareWindowHints(backend, settings);
            auto flags = render::requiredWindowFlags(backend) | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
            if (options.benchmark_window) flags |= SDL_WINDOW_NOT_FOCUSABLE;
            else if (batch) flags |= SDL_WINDOW_HIDDEN;
            if (session_.host) {
                window_.reset(session_.host->create_window(title, options.width, options.height, flags));
            } else {
                window_.reset(SDL_CreateWindow(title, options.width, options.height, flags));
                if (window_ && options.size_in_pixels) {
                    const float density = SDL_GetWindowPixelDensity(window());
                    if (density > 0.f && density != 1.f &&
                        !SDL_SetWindowSize(window(), int(std::lround(options.width / density)),
                                           int(std::lround(options.height / density))))
                        throw std::runtime_error(SDL_GetError());
                }
            }
            std::string error;
            if (window_) renderer = render::createRenderer(backend, window(), settings, error);
            else error = SDL_GetError();
            if (renderer) {
                if (!failures.empty()) std::cerr << failures << "Using OpenGL instead.\n";
                return;
            }
            failures += std::string(render::backendName(backend)) + ": " + error + "\n";
            window_.reset();
            if (session_.host) session_.host->release_window();
        }
        throw std::runtime_error("Cannot start a course renderer: " + failures);
    }
};

class Frustum {
    std::array<glm::vec4, 6> planes_;
public:
    explicit Frustum(const glm::mat4& transform) {
        const auto rows = glm::transpose(transform);
        for (int axis = 0; axis < 3; ++axis) {
            planes_[axis * 2] = rows[3] + rows[axis];
            planes_[axis * 2 + 1] = rows[3] - rows[axis];
        }
        for (auto& plane : planes_) plane /= glm::length(glm::vec3(plane));
    }
    bool visible(glm::vec3 center, float radius) const {
        if (radius <= 0) return true;
        for (const auto& plane : planes_)
            if (glm::dot(plane, glm::vec4(center, 1)) < -radius) return false;
        return true;
    }
};

void load_lighting(const CourseSource& source, CourseScene& scene, bool enable_fog) {
    const auto& light = source.light;
    scene.background = light.background;
    auto& params = scene.lighting;
    params.ambient = light.ambient;
    // G 10047d51: intensity weights a combined direction elsewhere, not this RGB.
    params.sun.color = light.sun_color;
    params.sun.direction = glm::normalize(-light.sun_direction);
    if (enable_fog) {
        const auto& fog = light.fog;
        // srGERD 10025f30 clamps the submitted color before rendering.
        params.fogColor = glm::clamp(fog.color, 0.f, 1.f);
        params.fogStart = fog.start;
        params.fogEnd = fog.end;
    }
    params.shadows = false;
    params.points.reserve(8);
}

// Board spray, drifting snow and the renderer's unassigned material still
// use the small camera light list. Mesh and terrain bakes never consult it.
void nearby_lights(std::span<const CourseLamp> lamps, render::SceneParams& params) {
    params.points.clear();
    std::array<float, 8> distances;
    distances.fill(std::numeric_limits<float>::infinity());
    for (const auto& lamp : lamps) {
        // The auxiliary shader divides by radius and has no signed gain.
        if (lamp.light.range == 0 || lamp.intensity <= 0) continue;
        const auto delta = lamp.light.position - params.cameraPosition;
        const auto distance = glm::dot(delta, delta);
        if (!(distance < distances.back())) continue;
        auto slot = distances.size() - 1;
        while (slot && distance < distances[slot - 1]) {
            distances[slot] = distances[slot - 1];
            --slot;
        }
        distances[slot] = distance;
        if (params.points.size() == distances.size()) params.points.pop_back();
        params.points.insert(params.points.begin() + slot, lamp.light);
    }
}

using CourseCamera = std::variant<FollowCamera, RecordedChaseCamera>;

struct CourseCameras {
    std::vector<CourseCamera> cameras;
    std::vector<CameraView> views;
    std::size_t initial_view;
};

CourseCameras read_cameras(const Installation& game, bool halfpipe, const ViewOptions& options,
                           const HeightField& grid, const Trajectory& recording, RiderModel* rider) {
    const auto& route = recording.points;
    const bool chase = !options.quality.smooth_camera && route.size() > 1;
    const auto observer = chase || rider ? read_observer_settings(game) : Settings{};
    auto settings = camera_settings(game, halfpipe, options.camera.value_or(1), rider != nullptr);
    std::vector<CourseCamera> cameras;
    cameras.reserve(settings.entries.size());
    for (const auto& entry : settings.entries) {
        const auto& fields = entry.children;
        if (find_setting(fields, "parent_bone")) {
            cameras.emplace_back(std::in_place_type<RecordedChaseCamera>, recording, rider->recorded_sampler(),
                                 grid, fields, observer);
        } else if (chase) {
            cameras.emplace_back(std::in_place_type<RecordedChaseCamera>, route, grid, fields, observer, options.distance);
        } else {
            auto offset = vector3(fields, "offset");
            offset.z *= options.distance;
            cameras.emplace_back(FollowCamera{offset, vector3(fields, "target_offset", glm::vec3(0)),
                                              number(fields, "min_height", 1), options.quality.smooth_camera});
        }
    }
    return {std::move(cameras), std::move(settings.views), settings.initial_view};
}

struct Explorer : ReplayPlayback {
    std::size_t camera;
    bool spectator;
    bool free = false;
    bool show_riders = true;
    bool show_hud = true;
    bool snapshot = false;
    float yaw = 0, pitch = 0;
    CameraPose pose{};
    bool quit = false;

    bool events(SDL_Window* window, int last, std::span<const CameraView> views, bool has_shots, Gamepad& gamepad) {
        bool sought = false;
        const auto seek_to = [&](double target) {
            seek(target);
            sought = true;
        };
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (auto* host = MenuSurface::active(); host && !host->translate_input(event)) continue;
            if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) quit = true;
            const auto screen = free ? Gamepad::Screen::flight : Gamepad::Screen::viewer;
            const auto command = gamepad.navigation(event, screen);
            if (!MenuSurface::has_keyboard_focus(window)) continue;
            if (event.type == SDL_EVENT_MOUSE_MOTION && free) {
                yaw += event.motion.xrel * 0.003f;
                pitch = std::clamp(pitch + event.motion.yrel * 0.003f, -1.52f, 1.52f);
            }
            const bool keyboard = event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat;
            if (!keyboard && command == SDLK_UNKNOWN) continue;
            const auto key = keyboard ? event.key.key : command;
            switch (key) {
            case SDLK_F12: snapshot = true; break;
            case SDLK_ESCAPE: quit = true; break;
            case SDLK_J:
                if (has_shots) spectator = !spectator;
                else std::cerr << "Course cameras require a recording and spectator shots on this course.\n";
                break;
            case SDLK_C:
                if (!spectator) camera = (camera + 1) % views.size();
                spectator = false;
                break;
            case SDLK_F1: camera = views[camera].nearer; spectator = false; break;
            case SDLK_F2: camera = views[camera].farther; spectator = false; break;
            case SDLK_R: show_riders = !show_riders; break;
            case SDLK_H: show_hud = !show_hud; break;
            case SDLK_MINUS: case SDLK_KP_MINUS: change_speed(false); break;
            case SDLK_EQUALS: case SDLK_PLUS: case SDLK_KP_PLUS: change_speed(true); break;
            case SDLK_SPACE: {
                const auto before = sample;
                toggle_pause(last);
                sought |= sample < before;
                break;
            }
            case SDLK_HOME: seek_to(0); break;
            case SDLK_END: seek_to(last); paused = true; break;
            case SDLK_PAGEUP: case SDLK_PAGEDOWN:
            case SDLK_LEFT: case SDLK_RIGHT: {
                const bool step = key == SDLK_PAGEUP || key == SDLK_PAGEDOWN;
                const int jump = !step && (!keyboard || (event.key.mod & SDL_KMOD_SHIFT)) ? 100 : 1;
                const bool left = key == SDLK_LEFT || key == SDLK_PAGEUP;
                seek_to(std::clamp(std::floor(sample) + (left ? -jump : jump), 0.0, double(last)));
                paused = true;
                break;
            }
            case SDLK_F:
                free = !free;
                if (!SDL_SetWindowRelativeMouseMode(window, free)) throw std::runtime_error(SDL_GetError());
                yaw = std::atan2(pose.forward.x, pose.forward.z);
                pitch = std::asin(std::clamp(pose.forward.y, -1.f, 1.f));
                break;
            default: break;
            }
        }
        return sought;
    }
    void fly(float elapsed, const Gamepad::Flight& pad) {
        const auto* keys = SDL_GetKeyboardState(nullptr);
        const float seconds = std::min(elapsed, 0.1f);
        yaw += pad.look_right * 2.5f * seconds;
        pitch = std::clamp(pitch + pad.look_down * 2.f * seconds, -1.52f, 1.52f);
        const float distance = seconds * (keys[SDL_SCANCODE_LSHIFT] ? 110.f : 18.f);
        pose.forward = {std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch)};
        const auto right = glm::normalize(glm::cross(pose.forward, up));
        const auto motion = [&](SDL_Scancode positive, SDL_Scancode negative, float analog) {
            return std::clamp(float(keys[positive] - keys[negative]) + analog, -1.f, 1.f);
        };
        pose.eye += distance * (pose.forward * motion(SDL_SCANCODE_W, SDL_SCANCODE_S, pad.advance)
                   + right * motion(SDL_SCANCODE_D, SDL_SCANCODE_A, pad.strafe)
                   + up * motion(SDL_SCANCODE_E, SDL_SCANCODE_Q, pad.rise));
    }
};

std::pair<int, int> read_frame(render::IRenderer& renderer, std::vector<std::uint8_t>& pixels) {
    int width = 0, height = 0;
    if (!renderer.readback(pixels, width, height) || width <= 0 || height <= 0 ||
        pixels.size() != std::size_t(width) * height * 4) throw std::runtime_error("3D readback failed");
    return {width, height};
}

void save_capture(render::IRenderer& renderer, const fs::path& path) {
    std::vector<std::uint8_t> pixels;
    const auto [width, height] = read_frame(renderer, pixels);
    const QImage image(pixels.data(), width, height, width * 4, QImage::Format_RGBA8888);
    QFile target(QFile::decodeName(path.c_str()));
    if (!target.open(QIODevice::WriteOnly | QIODevice::NewOnly)) throw std::runtime_error("Select a new PNG filename: " + path.string());
    if (!image.save(&target, "PNG") || !target.flush()) {
        target.remove();
        throw std::runtime_error("Cannot save course image: " + path.string());
    }
}

void capture_viewer_frame(Display& display, std::vector<std::uint8_t>& pixels) {
    std::string title = "Boarder Zone — Course viewer — ";
    try {
        const auto [width, height] = read_frame(*display.renderer, pixels);
        const QImage frame(pixels.data(), width, height, width * 4, QImage::Format_RGBA8888);
        title += "Saved " + save_replay_snapshot(frame).string();
    } catch (const std::runtime_error& error) {
        title += "Screenshot failed: ";
        title += error.what();
    }
    std::cerr << title << '\n';
    SDL_SetWindowTitle(display.window(), title.c_str());
}

std::string course_config(const ViewOptions& options) {
    auto config = resource_key(options.course);
    if (!config.starts_with("data/levels/") || !config.ends_with("/resource_config.txt"))
        throw std::runtime_error("Select a course config from --list-tracks");
    return config;
}

// CPU intervals are disjoint. Backends defer work, so the final interval
// includes queue flushes and presentation, not just the swap itself.
struct CourseBenchmark {
    enum Stage { prepare, acquire_sky, terrain, objects, riders, tracks, weather, hud, present, count };
    using StageTimes = std::array<double, count>;
    StageTimes total{}, current{};
    Clock::time_point previous;
    std::vector<double> frame_ms;
    std::vector<Clock::time_point> present_returns;
    struct GpuSample {
        double total_ms;
        std::array<double, 4> pass_ms;
        std::uint64_t age;
    };
    struct Frame {
        StageTimes cpu;
        double sample;
        unsigned draws, triangles;
        std::size_t objects;
        unsigned terrain;
        render::RendererProfile profile;
        std::uint64_t rss_kib;
    };
    std::vector<GpuSample> gpu_samples;
    std::vector<Frame> details;
    std::ifstream status;
    std::string line;

    explicit CourseBenchmark(const ViewOptions& options) {
        if (const int frames = options.benchmark_frames; frames > 0) {
            frame_ms.reserve(frames);
            gpu_samples.reserve(frames);
            if (options.benchmark_window) present_returns.reserve(frames);
            if (options.profile_frames) {
                details.reserve(frames);
                status.open("/proc/self/status");
            }
        }
    }

    std::uint64_t resident_memory() {
        if (!status.is_open()) return 0;
        status.clear();
        status.seekg(0);
        while (std::getline(status, line))
            if (line.starts_with("VmRSS:")) return std::stoull(line.substr(6));
        return 0;
    }

    void mark(Stage stage, Clock::time_point now = Clock::now()) {
        current[stage] = std::chrono::duration<double, std::milli>(now - previous).count();
        total[stage] += current[stage];
        previous = now;
    }

    static void counters(nlohmann::json& result, const render::RendererProfile& profile) {
        result["uploads"] = {{"textures", profile.textureCreates}, {"texture_bytes", profile.textureUploadBytes},
                             {"meshes", profile.meshCreates}, {"mesh_bytes", profile.meshUploadBytes},
                             {"buffers", profile.bufferCreates}, {"buffer_bytes", profile.bufferUploadBytes}};
        result["builds"] = {{"shader_stages", profile.shaderBuilds}, {"shader_ms", profile.shaderBuildMs},
                            {"pipelines", profile.pipelineBuilds}, {"pipeline_ms", profile.pipelineBuildMs}};
        if (profile.pipelineCacheHits >= 0) result["builds"]["pipeline_cache_hits"] = profile.pipelineCacheHits;
        if (profile.deviceHeapUsageBytes >= 0) result["device_heap_usage_bytes"] = profile.deviceHeapUsageBytes;
        if (profile.deviceHeapBudgetBytes >= 0) result["device_heap_budget_bytes"] = profile.deviceHeapBudgetBytes;
    }

    void report(nlohmann::json& result, const render::IRenderer& renderer) {
        if (frame_ms.empty()) return;
        constexpr std::array names{"prepare", "acquire_and_sky", "terrain", "objects", "riders",
                                   "tracks_and_powder", "weather", "hud", "flush_and_present"};
        static_assert(names.size() == count);
        auto& cpu = result["mean_cpu_ms"];
        for (unsigned i = 0; i < count; ++i) cpu[names[i]] = total[i] / frame_ms.size();
        // Preserve order for graphs before sorting for nearest-rank percentiles.
        result["frame_ms"] = frame_ms;
        if (!present_returns.empty()) {
            // This includes CPU preparation and event dispatch between swaps.
            // The compositor can still discard a frame after present returns.
            auto& intervals = result["presentation_interval_ms"] = nlohmann::json::array({nullptr});
            for (std::size_t i = 1; i < present_returns.size(); ++i)
                intervals.push_back(std::chrono::duration<double, std::milli>(
                    present_returns[i] - present_returns[i - 1]).count());
        }
        auto& gpu = result["gpu_ms"] = nlohmann::json::array();
        auto& passes = result["gpu_pass_ms"] = nlohmann::json::array();
        auto& origins = result["gpu_source_frame"] = nlohmann::json::array();
        for (const auto& [ms, pass_ms, age] : gpu_samples) {
            if (ms >= 0) {
                gpu.push_back(ms);
                origins.push_back(gpu.size() - age); // 1-based, like the chart.
            } else {
                gpu.push_back(nullptr);
                origins.push_back(nullptr);
            }
            const auto& [shadow, scene, sprites, compute] = pass_ms;
            if (ms >= 0 && shadow >= 0 && scene >= 0 && sprites >= 0 && compute >= 0)
                passes.push_back({{"shadow", shadow}, {"scene", scene}, {"sprites", sprites}, {"compute", compute}});
            else passes.push_back(nullptr);
        }
        std::ranges::sort(frame_ms);
        const auto percentile = [&](unsigned percent) {
            return frame_ms[(frame_ms.size() * percent + 99) / 100 - 1];
        };
        result["submit_and_present_ms"] = {{"p50", percentile(50)}, {"p95", percentile(95)},
                                           {"p99", percentile(99)}, {"max", frame_ms.back()}};
        const auto stats = renderer.stats();
        result["last_frame_draws"] = {{"shadow", stats.shadowDrawCalls}, {"sprites", stats.spriteDrawCalls},
            {"scene", stats.drawCalls - stats.shadowDrawCalls - stats.spriteDrawCalls}};
        counters(result, renderer.profile());
        if (!status.is_open()) status.open("/proc/self/status");
        status.clear();
        status.seekg(0);
        while (std::getline(status, line)) {
            if (line.starts_with("VmHWM:")) result["process_peak_rss_kib"] = std::stoull(line.substr(6));
            if (line.starts_with("VmRSS:")) result["process_rss_kib"] = std::stoull(line.substr(6));
        }
        // Format only after the last sample. Allocations for the JSON must
        // not enter the trace as rendering time or growing memory usage.
        if (!details.empty()) {
            auto& rows = result["frame_profile"] = nlohmann::json::array();
            for (const auto& frame : details) {
                auto& row = rows.emplace_back();
                row["sample"] = frame.sample;
                auto& times = row["cpu_ms"];
                for (unsigned i = 0; i < count; ++i) times[names[i]] = frame.cpu[i];
                row["draw_calls"] = frame.draws;
                row["triangles"] = frame.triangles;
                row["visible_objects"] = frame.objects;
                row["visible_terrain"] = frame.terrain;
                if (frame.rss_kib) row["process_rss_kib"] = frame.rss_kib;
                counters(row, frame.profile);
            }
        }
    }
};

// Both the replay viewer and the race draw in original course coordinates.
// Only the caller knows how to advance time, place riders and draw the HUD.
// A bare route preview has no actor. Explicit effects can still use the
// recorded board probes without submitting a visible model.
struct CourseAppearance {
    CourseQuality detail;
    BoardTracks tracks;
    bool powder;

    CourseAppearance(const Installation& game, const ViewOptions& options, bool rider)
        : detail(original_course_quality(game, options.original_graphics)),
          tracks(options.tracks.value_or(!rider ? BoardTracks::off :
                 options.quality.wobble_snow ? BoardTracks::persistent :
                 detail.player_trail ? BoardTracks::original : BoardTracks::off)),
          powder(options.powder.value_or(rider && (options.quality.wobble_snow || detail.player_snow_particles))) {}
};

ArtPack course_art(const ViewOptions& options) {
    if (!use_enhanced_art(options.quality, options.skip_art_pack)) return {};
    if (const auto* host = MenuSurface::active(); host && host->skip_art_pack) return {};
    return ArtPack::load();
}

struct CoursePresentation {
    const ViewOptions& options;
    const CourseAppearance& appearance;
    const int frame_limit;
    Display display; // Keep the renderer alive until all scene meshes are gone.
    CourseScene scene;
    Snowfall snowfall;
    CloudLayer clouds;
    SnowDrift drift;
    std::optional<SnowGlints> glints;
    std::unique_ptr<SnowInteraction> interaction;
    PowderCloud* cloud = nullptr; // Session owns it; detach before the rider's spray emitter dies.
    float snow_rate = 0, settle = 0;
    SnowCover snow_cover;
    std::optional<MaterialMap> snow_materials;
    unsigned visible_drifts = 0, submitted_glints = 0;
    LampHalos halos;
    SunFlare flare;
    DazzleProbes probes;
    bool separate_sky = false;
    unsigned visible_halos = 0, flare_sprites = 0;
    std::size_t ray_triangles = 0;
    std::optional<TextureLibrary> textures;
    bool generated_ground_shadows = false;
    int width = 0, height = 0, frames = 0;
    glm::vec3 submitted_camera_eye{};
    GroundDraw terrain;
    GroundVisibilityCache ground_visibility;
    std::size_t visible_objects = 0;
    float ground_width = CourseQuality{}.visibility_width;
    float visibility_width = 0;
    float cone_depth = 200;
    std::array<unsigned, 8> visible_lods{};
    std::array<unsigned, 5> rider_lods{};
    unsigned riders_submitted = 0;
    unsigned visible_billboards = 0, outside_cells = 0, below_minimum = 0;
    double load_ms = 0;
    Clock::time_point frame_start;

    CoursePresentation(const ViewOptions& options, const CourseAppearance& appearance, const char* title, int movie_frames = 0)
        : options(options), appearance(appearance), frame_limit(movie_frames ? movie_frames :
                                       options.benchmark_frames ? options.benchmark_frames : !options.capture.empty()),
          display(options, frame_limit != 0, title) {}

    template<class LoadShots = std::nullptr_t>
    void load(const Installation& game, const HeightField& grid, const std::string& directory,
              const std::string& config, auto load_riders, const MaterialMap* ride_materials = nullptr,
              LoadShots load_shots = nullptr, std::uint32_t placement_seed = 1) {
        const auto start = Clock::now();
        const auto light_file = directory + options.weather + "/level_data.txt";
        {
            const auto& quality = appearance.detail;
            auto level = read_settings(game.require(light_file));
            textures.emplace(game, *display.renderer, quality.textures, quality.enable_mipmaps(level),
                             options.quality.anisotropy > 1, course_art(options));
            CourseSource source{game, grid, directory, config, options.weather, std::move(level), *textures,
                                *display.renderer};
            source.cover.map = ride_materials;
            source.placement_seed = placement_seed;
            source.foliage_mips = options.quality.foliage_mips;
            source.transparent_mips = options.quality.transparent_mips;
            load_lighting(source, scene, options.course_fog.value_or(quality.enable_fog));
            auto& lighting = scene.lighting;
            lighting.sun.color *= options.sunlight * .01f;
            if (options.quality.mountain_fog) {
                lighting.mountainFog = true;
                lighting.fogLevel = float(surface_height(grid, grid.columns * grid.spacing * .5, grid.rows * grid.spacing * .5));
            }
            lighting.haze = glm::vec4(scene.background, options.haze * .01f);
            auto* rays = display.renderer->rayShadows();
            const bool directional = glm::dot(lighting.sun.color, lighting.sun.color) > 0;
            const bool ray_sun = options.quality.ray_shadows && directional;
            const bool secondary = options.quality.ray_bounce || options.quality.ray_reflections;
            if (ray_sun || options.quality.ray_occlusion || secondary) {
                if (rays) {
                    scene.shadow_triangles.emplace();
                    if (secondary) scene.shadow_radiance.emplace();
                    if (options.quality.ray_bounce) lighting.bounceRays = options.quality.ray_samples;
                    if (options.quality.ray_occlusion) lighting.skyRays = options.quality.ray_samples;
                } else {
                    if (ray_sun) scene.warnings.insert("Vulkan ray queries unavailable; using shadow maps instead");
                    if (options.quality.ray_occlusion)
                        scene.warnings.insert("Vulkan ray queries unavailable; using terrain occlusion instead");
                    if (options.quality.ray_bounce)
                        scene.warnings.insert("Vulkan ray queries unavailable; using snow bounce instead");
                    if (options.quality.ray_reflections)
                        scene.warnings.insert("Vulkan ray queries unavailable; keeping original reflections");
                }
            }
            scene.snow_bounce = !lighting.bounceRays && (options.quality.snow_bounce || options.quality.ray_bounce);
            scene.wobble_snow = options.quality.wobble_snow;
            scene.smooth_normals = options.quality.smooth_normals;
            if (options.quality.deck_clearance) scene.display_ground = &terrain;
            visibility_width = options.quality.visibility_width ? float(options.quality.visibility_width)
                                                               : quality.visibility_width;
            // Objects drawn beyond the installed range need the ground they stand on.
            ground_width = std::max(quality.visibility_width, visibility_width);
            terrain.retain_far = options.quality.visibility_width || options.quality.smooth_camera;
            scene.ground_detail = GroundDetail::read(block(source.level, "Ground_Mesh_Resource"), quality.ground_detail);
            scene.lamps_enabled = options.lamps;
            scene.player_lit = quality.player_lit;
            scene.volumetric_shadows = quality.volumetric_shadows;
            scene.shadow_grid = &grid;
            scene.enable_texturing = quality.enable_texturing;
            const auto& light = block(source.level, "Light_Class");
            source.ground_shadows = read_ground_shadows(game, grid, text(light, "shadow_map_file", "Shadow_Map.qua"),
                                                        scene.warnings);
            // Finish the terrain and object contributions before baking vertex lighting.
            auto bake = source.ground_shadows.begin_bake(grid, source.light.sun_direction);
            if (bake) {
                bake->terrain();
                source.shadow_bake = &*bake;
            }
            flare.load(source, scene);
            const bool want_halos = options.lamps && options.quality.lamp_halos;
            scene.occlusion.enabled = flare.active() || want_halos;
            {
                const auto objects = build_scenery(source, scene);
                if constexpr (!std::is_null_pointer_v<LoadShots>) load_shots(objects);
            }
            if (want_halos) halos.load(source, scene);
            // Carriers become known during placement. Release their occluders
            // before loading terrain if no marker will ever be drawn.
            if (!halos.active() && !flare.active()) scene.occlusion = {};
            source.shadow_bake = nullptr;
            generated_ground_shadows = source.ground_shadows.generated();
            build_ground(source, scene, options.quality.terrain_occlusion || options.quality.ray_occlusion);
            if (scene.crystals && appearance.tracks == BoardTracks::persistent) {
                interaction = std::make_unique<SnowInteraction>();
                scene.snow_contacts = interaction.get();
                scene.snow_ground = &terrain;
            }
            if (scene.shadow_triangles) {
                auto& vertices = *scene.shadow_triangles;
                if (!vertices.empty()) {
                    std::span<const std::uint32_t> colors;
                    if (scene.shadow_radiance) colors = *scene.shadow_radiance;
                    rays->buildShadowScene(vertices, colors);
                    if (options.quality.ray_reflections) lighting.reflectionRays = options.quality.ray_samples;
                    lighting.denoiseRays = secondary && options.quality.ray_denoise;
                    ray_triangles = vertices.size() / 3;
                    if (ray_sun) lighting.shadowRays = options.quality.ray_samples;
                } else {
                    lighting.skyRays = lighting.bounceRays = 0;
                    scene.warnings.insert("No opaque triangles for ray queries");
                }
                scene.shadow_triangles.reset();
                scene.shadow_radiance.reset();
            }
            lighting.shadows = directional && (options.quality.shadows || (ray_sun && !lighting.shadowRays));
            lighting.shadowStrength = (lighting.shadows || lighting.shadowRays) ? 0.5f : 0.f;
            build_sky(source, scene);
            separate_sky = std::ranges::any_of(scene.sky, [](const auto& panel) {
                return panel.material.blend != render::BlendMode::Opaque || panel.material.depthWrite;
            });
            if (options.snow) snowfall.load(source, scene, quality, options.snow_density, options.quality.light_snow);
            if (snowfall.count()) snow_rate = options.snow_density ? options.snow_density * .01f : 1.f;
            if (scene.wobble_snow && appearance.powder)
                scene.snow_refill = .055f * powder_refill_rate(options.wind, snow_rate);
            if (options.quality.clouds) clouds.load(source, scene);
            // Night has a directional fill too, but no direct sunlight.
            const bool direct_sun = directional && (options.weather == "day" || options.weather == "sunset");
            scene.sunlit_crystals = options.quality.snow_glints && direct_sun;
            scene.powder_shadows = options.quality.powder_shadows && direct_sun;
            const bool original_tracks = appearance.tracks == BoardTracks::original;
            // Riders upload the map as they load, so hand it over first.
            if (original_tracks || scene.volumetric_shadows || scene.sunlit_crystals)
                scene.trail_shadows = std::move(source.ground_shadows);
            load_riders(source, quality);
            textures->load_coverage(scene.occlusion);
            const bool drifting = options.quality.drifting_snow && options.wind != 0;
            if (drifting) drift.load(source);
            if (scene.sunlit_crystals) glints.emplace().load(source);
            if (glints || drifting || (scene.crystals && appearance.powder) ||
                ((appearance.powder || original_tracks) && !ride_materials)) {
                snow_cover = source.cover;
                // The viewer needs the map for board probes on later seeks.
                if (source.replay_materials)
                    snow_cover.map = &snow_materials.emplace(std::move(*source.replay_materials));
            }
            // Only menu-selected pace riders can appear for the first time on
            // restart. Reuse the same verified art and uploaded handles for them.
            textures->release_sources(options.menu_guide || options.menu_ghosts.has_value());
        }
        load_ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        for (const auto& warning : scene.warnings) std::cerr << "Scene: " << warning << '\n';
    }

    // Decide rider geometry from this frame's viewport and observer, not
    // the previous frame's matrices. Mesh uploads must precede scene draws.
    bool prepare_camera(ChasePose& pose, const HeightField* terrain = nullptr, glm::vec3 target = {}) {
        auto& renderer = *display.renderer;
        int current_width, current_height;
        if (!SDL_GetWindowSizeInPixels(display.window(), &current_width, &current_height))
            throw std::runtime_error(SDL_GetError());
        if (width != current_width || height != current_height) {
            ground_visibility.reset();
            width = current_width;
            height = current_height;
            if (width && height) renderer.resize(width, height);
        }
        if (!width || !height) return false;
        auto& lighting = scene.lighting;
        lighting.projection = projection(width, height, options.vertical_fov, options.far_clip());
        const float pixels = height * lighting.projection[1][1];
        const bool changed = pixels != scene.projection_pixels;
        if (changed) {
            for (auto& detail : scene.details) detail.resize(pixels);
            scene.projection_pixels = pixels;
        }
        if (terrain && options.quality.smooth_camera)
            pose = frame_rider(pose.eye, target, *terrain, lighting.projection);
        lighting.cameraPosition = pose.eye;
        return changed;
    }

    void settle_rider(RiderModel& model, glm::vec2 position, bool airborne) {
        // Only the prepared near mesh knows which snow actually moved.
        // A snow/concrete blend can carry a mark but its vertices stay fixed.
        const float depth = airborne ? 0.f : interaction->settle(position);
        settle = depth > 0.f ? depth * terrain.powder_weight(position) : 0.f;
        model.set_powder_settle(settle);
    }

    void draw_rider(const RiderModel& model, float opacity_scale = 1.f) {
        const auto level = opacity_scale == 1.f
            ? model.draw(scene.occlusion.enabled ? &scene.occlusion : nullptr)
            : model.draw_ghost(opacity_scale);
        if (level) ++rider_lods[*level];
        ++riders_submitted;
    }

    struct SurfaceRiders {
        RiderModel* primary = nullptr;
        glm::vec2 position{};
        bool airborne = false;
        std::array<const RiderModel*, max_race_players> visible;
        unsigned count = 0;
        // Bodies of the drawn riders, for the light under them on the snow.
        std::array<const RiderBodyTick*, max_race_players> bodies;
        unsigned body_count = 0;
        const HeightField* ground = nullptr;

        void add_body(const std::optional<RiderBodyTick>& body) {
            if (body) bodies[body_count++] = &*body;
        }
        void recorded_contact(const Trajectory& path, std::size_t sample) {
            const auto& point = path.points[sample];
            position = {point.x, point.z};
            airborne = path.no_contact[sample];
        }
    };

    bool begin(ChasePose pose, SceneryTime time, const SurfaceRiders& riders, PowderPlay play,
               CourseBenchmark* benchmark = nullptr) {
        auto& renderer = *display.renderer;
        auto& lighting = scene.lighting;
        lighting.view = camera_view_matrix(pose);
        if (cloud && width && height) cloud->prepare(scene, renderer, play);
        frame_start = Clock::now();
        if (benchmark) benchmark->mark(CourseBenchmark::prepare, frame_start);
        if (!width || !height || !renderer.beginFrame(glm::vec4(scene.background, 1))) {
            if (renderer.deviceLost()) throw std::runtime_error("Renderer lost the graphics device");
            if (frame_limit) throw std::runtime_error("Cannot begin hidden course frame");
            SDL_Delay(16);
            return false;
        }
        rider_lods.fill(0);
        riders_submitted = 0;
        if (options.lamps) nearby_lights(scene.active_lamps(), lighting);
        lighting.shadowCenter = pose.eye + pose.forward * 25.f;
        lighting.shadowRadius = 60;
        const auto clip_from_world = lighting.projection * lighting.view;
        const Frustum frustum(clip_from_world);
        scene.occlusion.begin(pose.eye, pose.forward, original_near_clip);
        // Only a live course has the preceding Paints. A DAT seek or
        // standalone capture must not depend on the frames rendered before
        // it. Expanded visibility and reframed cameras need fresh coverage.
        if (time.replay || frame_limit || options.quality.visibility_width || options.quality.smooth_camera)
            ground_visibility.reset();
        const auto& ground = ground_visibility.update(ground_width, scene.ground_detail, pose.eye,
                                                      lighting.view, lighting.projection);
        terrain.prepare(renderer, scene, ground, pose.eye, clip_from_world);
        // Clearance and sinking depend on this frame's triangles. Resolve
        // them before setScene so the light follows the mesh, not the probes.
        if (interaction && riders.primary) {
            // First person can omit preparing the local model altogether.
            const bool drawn = riders.count && riders.visible[0] == riders.primary;
            const auto at = drawn ? riders.primary->snow_footprint() : riders.position;
            settle_rider(*riders.primary, at, riders.airborne);
        }
        lighting.deckCount = 0;
        if (options.quality.contact_shadows) {
            static_assert(2 * max_race_players <= std::tuple_size_v<decltype(lighting.decks)>);
            for (unsigned i = 0; i < riders.count; ++i) {
                const auto deck = riders.visible[i]->deck_occluder();
                if (deck && frustum.visible(glm::vec3(deck->center), std::sqrt(deck->center.w)))
                    lighting.decks[lighting.deckCount++] = *deck;
            }
            for (unsigned i = 0; i < riders.body_count; ++i) {
                const auto shade = body_occluder(*riders.bodies[i], *riders.ground);
                if (shade && frustum.visible(glm::vec3(shade->center), std::sqrt(shade->center.w)))
                    lighting.decks[lighting.deckCount++] = *shade;
            }
        }
        if (glints) submitted_glints = glints->prepare(renderer, scene, snow_cover, width, height);
        const auto cells = SceneryCells::visible(pose.eye, visibility_width);
        auto& motion = scene.motion;
        const auto elapsed = motion.advance(time, scene.objects);
        // G 10009e15..31: the observer cone drives the live clock, not
        // the presentation frustum. A wide window can see a frozen banner.
        const RecoveryView observer{pose.eye, pose.forward, cone_depth};
        for (auto& banner : motion.banners) {
            const auto& part = scene.objects[banner.object];
            if (!cells.intersects(SceneryCells({part.center - part.radius, part.center + part.radius}))) continue;
            const bool advance = !time.replay && observer.in_cone(part.center, part.radius);
            if (!advance && ((!time.replay && banner.phase.has_value()) || !frustum.visible(part.center, part.radius)))
                continue;
            motion.banner_clips[banner.clip].update(renderer, part, scene, banner.phase, time, advance ? elapsed : 0);
        }
        // Updating a dynamic GL mesh flushes queued draws. Finish all
        // uploads before submitting the sky and shadow casters.
        // Both renderers sort blended draws after solids within each scene.
        // A custom blended sky must finish before the terrain, and any
        // depth-writing sky panels must not enter the course shadow map.
        const bool shadows = lighting.shadows;
        if (separate_sky) lighting.shadows = false;
        renderer.setScene(lighting);
        submitted_camera_eye = lighting.cameraPosition;
        const auto sky_origin = glm::translate(glm::mat4(1), scene.sky_perspective.center(pose.eye));
        for (auto draw : scene.sky) {
            draw.model = sky_origin * draw.model;
            renderer.draw(draw);
            if (draw.material.depthWrite)
                scene.occlusion.submit(draw, glm::vec3(sky_origin[3]), scene.sky_radius);
        }
        if (separate_sky) {
            lighting.shadows = shadows;
            renderer.setScene(lighting);
        }
        if (benchmark) benchmark->mark(CourseBenchmark::acquire_sky);
        terrain.submit(renderer, scene, time.ticks);
        if (benchmark) benchmark->mark(CourseBenchmark::terrain);
        visible_objects = visible_billboards = outside_cells = below_minimum = 0;
        visible_lods.fill(0);
        const SceneryFacingAxes facing_axes(lighting.view);
        const SceneryView scenery_view(pose.eye, lighting.view, lighting.projection, height);
        for (const auto& instance : scene.instances) {
            if (!cells.intersects(instance.cells)) {
                ++outside_cells;
                continue;
            }
            std::optional<SceneryFacing> facing;
            auto parts = std::span(scene.objects).subspan(instance.first, instance.count);
            std::span<const BakedPatch> patches;
            std::size_t level = 0;
            if (instance.detail) {
                const auto& detail = scene.details[*instance.detail];
                level = detail.select(scenery_view, instance.center, instance.radius);
                if (level == detail.levels.size()) {
                    ++below_minimum;
                    continue;
                }
                const auto start = level ? detail.levels[level - 1].end : 0;
                parts = parts.subspan(start, detail.levels[level].end - start);
                patches = detail.levels[level].patches;
                facing = detail.facing(facing_axes, parts.front().draw.model, instance.scale);
            }
            const auto before = visible_objects;
            // Keep disjoint runs of one baked object together in the backend's
            // stable blended sort. The material sphere bounds all of its runs.
            const float patch_depth = patches.empty() ? 0 : glm::dot(instance.center - pose.eye, pose.forward);
            const auto submit = [&](const ScenePart& part, const BakedPatch* patch) {
                const auto center = facing ? glm::vec3(part.draw.model[3]) + facing->basis * part.center : part.center;
                const float radius = facing ? part.radius * facing->radius_factor : part.radius;
                if (!frustum.visible(center, radius)) return;
                auto draw = part.draw;
                if (facing) {
                    for (int i = 0; i < 3; ++i) draw.model[i] = glm::vec4(facing->basis[i] * instance.scale, 0);
                }
                if (patch) {
                    draw.firstIndex += patch->first_index;
                    draw.indexCount = patch->index_count;
                    draw.sortDepth = patch_depth;
                } else {
                    draw.sortDepth = glm::dot(center - pose.eye, pose.forward);
                }
                renderer.draw(draw);
                scene.occlusion.submit(draw, center, radius);
                if (part.reflection.texture) part.reflection.submit(renderer, draw);
                if (!patch || !patch->first_index) ++visible_objects;
            };
            if (patches.empty()) {
                for (const auto& part : parts) submit(part, nullptr);
            } else {
                for (const auto& patch : patches) submit(parts[patch.part], &patch);
            }
            if (visible_objects != before && instance.detail) {
                ++visible_lods[level];
                if (facing) ++visible_billboards;
            }
        }
        if (benchmark) benchmark->mark(CourseBenchmark::objects);
        return true;
    }

    void weather(const HeightField& grid, SceneryTime time) {
        const double seconds = time.ticks / 100;
        auto& renderer = *display.renderer;
        if (options.quality.clouds) clouds.draw(renderer, scene.lighting, seconds, options.wind);
        if (scene.occlusion.enabled) {
            probes.begin(scene.lighting, {0, 0, width, height}, scene.occlusion);
            if (halos.active()) visible_halos = halos.draw_glows(renderer, scene, probes, visibility_width);
            const auto sun = flare.project(scene, width, height, visibility_width, probes);
            if (halos.active()) visible_halos += halos.draw_centres(renderer, scene, probes);
            flare_sprites = flare.draw(renderer, scene, sun, probes);
        }
        if (submitted_glints) glints->draw(renderer);
        if (options.quality.drifting_snow && options.wind != 0)
            visible_drifts = drift.draw(renderer, scene.lighting, grid, snow_cover, seconds, options.wind);
        snowfall.draw(renderer, scene, time, options.wind);
        if (auto* composite = renderer.worldComposite()) composite->compositeWorld();
    }

    void present(render::FrameSync sync = render::FrameSync::deferred) {
        display.renderer->endFrame(sync);
        if (display.renderer->deviceLost()) throw std::runtime_error("Renderer lost the graphics device");
        ++frames;
    }

    void finish(nlohmann::json& report, const BoardSnowMap& coat) {
        auto& renderer = *display.renderer;
        if (!options.capture.empty()) {
            if (frames != frame_limit) throw std::runtime_error("Course capture interrupted");
            save_capture(renderer, options.capture);
            report["capture"] = options.capture.string();
        }
        const auto stats = renderer.stats();
        report["course"] = options.course;
        report["weather"] = options.weather;
        report["width"] = width;
        report["height"] = height;
        report["frames"] = frames;
        if (frames) {
            const auto& view = scene.lighting.view;
            const auto eye = submitted_camera_eye;
            report["camera_eye"] = {eye.x, eye.y, eye.z};
            report["camera_forward"] = {-view[0][2], -view[1][2], -view[2][2]};
            report["camera_right"] = {view[0][0], view[1][0], view[2][0]};
            report["camera_up"] = {view[0][1], view[1][1], view[2][1]};
        }
        report["renderer"] = render::backendName(renderer.backend());
        report["device"] = renderer.capabilities().deviceName;
        report["load_ms"] = load_ms;
        report["draw_calls"] = stats.drawCalls;
        report["triangles"] = stats.triangles;
        report["vertical_fov"] = options.vertical_fov;
        report["near_clip"] = original_near_clip;
        report["far_clip"] = options.far_clip();
        report["terrain_parts"] = terrain.part_count();
        report["visible_terrain"] = terrain.draws;
        report["visible_ground_lods"] = terrain.visible_rows;
        report["scrolling_ground_mask"] = scene.scrolling_materials;
        report["object_parts"] = scene.objects.size();
        report["visible_objects"] = visible_objects;
        report["visibility_width"] = visibility_width;
        report["visible_mesh_lods"] = visible_lods;
        report["rider_skin_lods"] = rider_lods;
        report["riders_submitted"] = riders_submitted;
        report["visible_billboards"] = visible_billboards;
        report["outside_visibility_cells"] = outside_cells;
        report["below_minimum_size"] = below_minimum;
        report["animated_banners"] = scene.motion.banners.size();
        auto art_pack_resources = std::move(*textures).take_art_pack_resources();
        report["art_pack_textures"] = art_pack_resources.size();
        report["art_pack_resources"] = std::move(art_pack_resources);
        report["animated_textures"] = scene.motion.textures.size();
        report["lamps"] = scene.lamps.size();
        report["active_lamps"] = scene.active_lamps().size();
        report["player_lit"] = scene.player_lit;
        OriginalGraphics selected;
        selected.preset = appearance.detail.preset;
        report["game_detail"] = detail_argument(selected);
        report["ground_detail"] = appearance.detail.ground_detail;
        report["volumetric_shadows"] = scene.volumetric_shadows;
        report["generated_ground_shadows"] = generated_ground_shadows;
        report["player_shadow"] = appearance.detail.player_shadow;
        report["track_marks"] = appearance.tracks != BoardTracks::off;
        report["board_spray"] = appearance.powder;
        report["snow_contact_cells"] = interaction ? interaction->active() : 0u;
        report["board_snow_coat"] = coat.amount();
        glm::vec2 mean(0.f);
        if (coat.amount() > 0.f) {
            for (const auto& cell : coat.cells) mean += cell;
            mean /= float(coat.cells.size());
        }
        report["board_snow_mean"] = {{"top", mean.x}, {"sole", mean.y}};
        report["board_settle_mm"] = settle * 1000.f;
        report["powder_volume"] = cloud && cloud->active();
        report["fine_powder"] = cloud && options.quality.fine_powder;
        report["powder_shadows"] = scene.powder_light != 0;
        if (interaction) {
            const auto samples = interaction->pixels();
            int low = 128, high = 128;
            for (std::size_t i = 0; i < samples.size(); i += 4) {
                low = std::min(low, int(samples[i]));
                high = std::max(high, int(samples[i]));
            }
            report["snow_trench_mm"] = (128 - low) * (200.f / 128.f);
            report["snow_rim_mm"] = (high - 128) * (200.f / 127.f);
        }
        report["snowflakes"] = snowfall.count();
        report["visible_snowflakes"] = snowfall.visible();
        report["sky_draws"] = scene.sky.size();
        report["warnings"] = scene.warnings;
        report["enhanced_filtering"] = options.quality.anisotropy > 1;
        report["requested_anisotropy"] = options.quality.anisotropy;
        report["requested_msaa"] = options.quality.samples;
        report["light_snow"] = snowfall.illuminated();
        report["replay_clearance"] = options.quality.clear_replay_camera;
        report["smooth_rider"] = options.quality.smooth_rider;
        const auto& light = scene.lighting;
        report["dynamic_shadows"] = light.shadows;
        report["bloom"] = options.quality.bloom;
        report["auto_exposure"] = options.quality.auto_exposure;
        report["requested_ray_shadows"] = options.quality.ray_shadows;
        report["ray_shadows"] = light.shadowRays != 0;
        report["requested_ray_occlusion"] = options.quality.ray_occlusion;
        report["ray_occlusion"] = light.skyRays != 0;
        report["requested_ray_samples"] = options.quality.ray_samples;
        report["requested_ray_bounce"] = options.quality.ray_bounce;
        report["requested_ray_reflections"] = options.quality.ray_reflections;
        report["requested_ray_denoise"] = options.quality.ray_denoise;
        report["ray_bounce"] = light.bounceRays != 0;
        report["ray_reflections"] = light.reflectionRays != 0;
        report["ray_denoise"] = light.denoiseRays;
        report["ray_samples"] = std::max({light.shadowRays, light.skyRays, light.bounceRays, light.reflectionRays});
        report["ray_triangles"] = ray_triangles;
        report["snow_bounce"] = scene.snow_bounce;
        report["wobble_snow"] = scene.crystals != 0;
        report["smooth_normals"] = scene.smooth_normals;
        report["ground_map_bytes"] = scene.ground_surface.map_bytes;
        report["mountain_fog"] = light.mountainFog;
        report["course_fog"] = light.fogEnd > light.fogStart;
        if (light.fogEnd > light.fogStart) {
            report["fog_start"] = light.fogStart;
            report["fog_end"] = light.fogEnd;
            report["fog_color"] = {light.fogColor.r, light.fogColor.g, light.fogColor.b};
        }
        report["clouds"] = options.quality.clouds;
        report["drifting_snow"] = options.quality.drifting_snow;
        report["visible_drifts"] = visible_drifts;
        report["snow_glints"] = options.quality.snow_glints;
        report["submitted_glints"] = submitted_glints;
        report["foliage_mips"] = options.quality.foliage_mips;
        report["transparent_mips"] = options.quality.transparent_mips;
        report["terrain_occlusion"] = !light.skyRays && (options.quality.terrain_occlusion || options.quality.ray_occlusion);
        report["contact_shadows"] = options.quality.contact_shadows;
        report["contact_boards"] = light.deckCount;
        report["lamp_halos"] = visible_halos;
        report["sun_flare_sprites"] = flare_sprites;
        report["wind"] = options.wind;
        report["haze_percent"] = options.haze;
        report["sunlight_percent"] = options.sunlight;
    }
};

std::string_view menu_prefix(ViewOptions::CareerEvent event, CourseMode course, bool network) {
    if (network) return "NETWORK";
    using Event = ViewOptions::CareerEvent;
    switch (event) {
    case Event::practice: return "PRACTISE";
    case Event::qualification: return "CHAMPIONSHIP_QUALIFICATION";
    case Event::downhill: return "CHAMPIONSHIP";
    case Event::exhibition: return "OEE";
    case Event::none: return course == CourseMode::Practice ? "PRACTISE" : "ARCADE";
    }
    throw std::logic_error("Unknown competition");
}

struct RecordedRider {
    Trajectory recording;
    std::unique_ptr<RiderModel> model;
};

void report_rider_trails(nlohmann::json& output, const RiderTrailStats& stats) {
    output["hand_track_segments"] = stats.hand_segments;
    output["body_track_segments"] = stats.body_segments;
}

class RecordedRiderTrails {
public:
    RecordedRiderTrails(const CourseSource& source, const CourseScene& scene, PoseSampler& rig,
                        std::optional<glm::vec2> board_half_extent = {})
        : poses_(std::in_place, rig) {
        trails_.load(source, scene, board_half_extent);
    }

    // The viewer replays integral recording samples, independent of camera,
    // playback FPS and render interpolation. An arbitrary seek rebuilds them.
    void seek(const HeightField& grid, const SnowCover& cover, const Trajectory& path, std::size_t index) {
        if (next_sample_ > index + 1) restart(false);
        while (next_sample_ <= index) {
            const auto sample = next_sample_++;
            if (trails_.sample_due()) trails_.sample(grid, cover, poses_->recorded(path, sample));
        }
    }

    void step(const HeightField& grid, const SnowCover& cover, const Trajectory& path, ReplayPair pair,
              const TrackPoint& origin, bool visible) {
        // G 10080157/79: emit before the cone edge. Board corners come from
        // the preceding publication but the slip probe uses current Geometry.
        if (trails_.board_due())
            trails_.sample_board(grid, cover, poses_->published_board(path), origin,
                                 replay_velocity(path.points, pair.current));
        if (trails_.sample_due())
            trails_.sample(grid, cover, poses_->recorded(path, pair, {origin.x, origin.y, origin.z}));
        if (in_view_ != visible) trails_.set_visible(visible);
        in_view_ = visible;
        poses_->publish(pair, visible);
    }

    void restart(bool same_actor) {
        if (same_actor) trails_.reposition();
        else {
            trails_.reset();
            in_view_ = true;
        }
        poses_->reset(same_actor);
        next_sample_ = 0;
        stats_ = {};
    }

    void replace(PoseSampler& rig) {
        trails_.reset();
        poses_.emplace(rig);
        next_sample_ = 0;
        in_view_ = true;
        stats_ = {};
    }

    void draw(render::IRenderer& renderer) { stats_ = trails_.draw(renderer); }
    RiderTrailStats stats() const { return stats_; }
    const RecordedRig& published_rig() const { return poses_->published_rig(); }

private:
    RiderTrails trails_;
    std::optional<TrailPoseSampler> poses_;
    std::size_t next_sample_ = 0;
    bool in_view_ = true;
    RiderTrailStats stats_;
};

void report_ghost_trails(nlohmann::json& output, const std::optional<RecordedRiderTrails>& trails) {
    const auto stats = trails ? trails->stats() : RiderTrailStats{};
    report_rider_trails(output, stats);
    output["original_track_segments"] = stats.board_segments;
}

nlohmann::json render_course(CoursePresentation& view, BoardEffects& effects, RiderShadow& shadow,
                   RecordedRiderTrails* rider_trails,
                   std::span<const RecordedRider> riders,
                   const std::optional<ReplayHud>& hud, const HeightField& grid, CourseCameras& course_cameras,
                   std::span<const ReplayMarks> marks, std::string_view route_path, RecordedDirector* shots,
                   RecordedBody* body) {
    auto& cameras = course_cameras.cameras;
    const auto& options = view.options;
    auto& renderer = *view.display.renderer;
    const auto& route = riders.front().recording.points;
    BoardEffectStats board_stats;
    BoardCoatingReplay coating;
    RiderCoatingReplay rider_coat;
    // Recorded ticks up to the presented one, as the board coating counts them.
    const auto applied_ticks = [&](double sample) {
        return std::min(std::size_t(replay_display_tick(sample)), route.size() - 1) + 1;
    };
    const auto posed = [&](std::size_t tick) {
        const auto pose = body->tick(tick);
        return std::pair(pose, body_imprints(pose, grid, view.snow_cover));
    };
    std::optional<PowderCloud> cloud;
    if (auto* plume = effects.powder_plume()) {
        cloud.emplace().load(*plume, options.wind, options.quality.fine_powder, renderer);
        view.cloud = &*cloud;
    }
    Explorer viewer{{options.sample, options.paused, options.speed}, course_cameras.initial_view, options.course_cameras};
    unsigned drawn_segments = 0;
    const int last = static_cast<int>(route.size()) - 1;
    float roll = 0;
    const auto* last_camera = std::get_if<RecordedChaseCamera>(&cameras.back());
    const bool has_head = last_camera && last_camera->first_person();
    const int frame_limit = view.frame_limit;
    const bool has_timed_shots = !frame_limit && shots && shots->has_rate_cues();
    const auto timed_shot = [&] { return has_timed_shots && viewer.spectator && !viewer.free; };
    const auto rider_view = [&] { return !viewer.free && !viewer.spectator; };
    const auto first_person = [&] { return rider_view() && has_head && viewer.camera + 1 == cameras.size(); };
    const auto smooth_follow = [&] { return rider_view() && !first_person() && options.quality.smooth_camera; };
    // The recording and HUD clocks keep ticking across a return to track.
    // Hold the observed body and its camera together until the destination.
    const auto pose_sample = [&](std::span<const TrackPoint> points) {
        return options.quality.smooth_camera ? smooth_chase_sample(points, viewer.sample) : viewer.sample;
    };
    const auto follow = [&](double sample) {
        if (viewer.spectator) {
            const auto pose = timed_shot() ? shots->playback_pose(sample) : shots->sample(sample);
            viewer.pose = {pose.eye, pose.forward};
            roll = pose.roll;
            return;
        }
        auto& selected = cameras[viewer.camera];
        if (auto* chase = std::get_if<RecordedChaseCamera>(&selected)) {
            const auto pose = chase->sample(sample);
            viewer.pose = {pose.eye, pose.forward};
            roll = pose.roll;
        } else {
            viewer.pose = follow_recording(route, sample, grid, std::get<FollowCamera>(selected));
            roll = 0;
        }
    };
    if (!frame_limit) follow(pose_sample(route)); // Free flight can take over before the first paint.
    std::optional<ReplayVideo> video;
    std::vector<std::uint8_t> pixels;
    std::optional<Gamepad> gamepad;
    if (!frame_limit) gamepad.emplace();
    double submit_ms = 0, gpu_ms = 0;
    CourseBenchmark benchmark(options);
    const bool measuring = options.benchmark_frames > 0;
    int timed_frames = 0;
    FramePacer pacer(!frame_limit || options.benchmark_window ? options.frame_limit_fps : 0);
    auto previous = Clock::now();
    while (!viewer.quit) {
        pacer.wait();
        if (measuring) benchmark.previous = Clock::now();
        double elapsed = 0;
        if (!frame_limit) {
            // Settle time in the previous playback state before applying commands.
            const auto now = Clock::now();
            const bool was_timed = timed_shot();
            if (was_timed) shots->advance_playback(viewer, now - previous, last);
            else viewer.advance(now - previous, last);
            elapsed = std::chrono::duration<double>(now - previous).count();
            previous = now;
            view.display.pump_menu();
            const bool sought = viewer.events(view.display.input_window(), last, course_cameras.views, shots != nullptr, *gamepad);
            if (viewer.quit) break;
            if (has_timed_shots) {
                if (sought) shots->reset_playback();
                else if (was_timed && !timed_shot()) shots->suspend_playback(viewer);
            }
        } else if (!options.video.empty()) {
            SDL_Event event;
            while (SDL_PollEvent(&event))
                if (event.type == SDL_EVENT_QUIT) throw std::runtime_error("Replay export interrupted");
            // Index the 100 Hz recording directly. Encoding and presentation time never advance playback.
            viewer.sample = std::min(double(last), options.sample + view.frames * 100.0 * options.speed / options.video_fps);
        } else if (options.benchmark_frames) {
            if (options.benchmark_window) {
                SDL_Event event;
                while (SDL_PollEvent(&event)) {
                    if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED)
                        throw std::runtime_error("Windowed benchmark interrupted");
                }
            }
            viewer.sample = std::min(double(last), options.sample + view.frames);
        }
        const double primary_sample = pose_sample(route);
        if (viewer.free) {
            if (MenuSurface::has_keyboard_focus(view.display.input_window())) viewer.fly(float(elapsed), gamepad->flight());
            roll = 0;
        } else follow(primary_sample);
        ChasePose camera{viewer.pose.eye, viewer.pose.forward, roll};
        view.prepare_camera(camera);
        const auto visible_riders = riders.subspan(first_person() ? 1 : 0);
        shadow.hide();
        if (viewer.show_riders) {
            for (const auto& rider : riders) {
                if (!rider.model || viewer.sample >= rider.recording.points.size()) continue;
                const bool primary = &rider == &riders.front();
                const auto count = rider.recording.points.size();
                const bool smooth_rider = options.quality.smooth_rider;
                const double draw_sample = primary ? primary_sample : pose_sample(rider.recording.points);
                const auto pair = smooth_rider ? named_pair(count, draw_sample) : replay_pair(count, draw_sample);
                const auto world = replay_transform(rider.recording, pair, smooth_rider);
                // First person hides the mesh, not the shadow. Translucent
                // comparison riders do not own a shadow (G 100927ae).
                if (primary)
                    shadow.prepare(view.scene, viewer.pose.eye, rider.model->recorded_sampler(), rider.recording,
                                   draw_sample, first_person());
                if (primary && body)
                    rider.model->set_snow_coat(view.scene, &rider_coat.sample(applied_ticks(viewer.sample), grid,
                                                                             view.snow_cover, view.snow_rate, posed));
                if (!primary || !first_person()) rider.model->prepare(rider.recording, pair, view.scene, world, smooth_rider);
            }
        }
        if (view.interaction) {
            const auto sample = std::size_t(viewer.sample);
            const auto& contact = route[sample];
            const auto center = viewer.free ? glm::vec2(camera.eye.x, camera.eye.z) : glm::vec2(contact.x, contact.z);
            view.interaction->prepare(view.scene, renderer, center, viewer.sample, options.wind, view.snow_rate,
                [&](PowderField& field) { marks.front().press(field, viewer.sample); });
        }
        if (view.scene.crystals && view.appearance.powder && riders.front().model) {
            auto& model = *riders.front().model;
            coating.sample(grid, view.snow_cover, riders.front().recording, viewer.sample, view.snow_rate,
                           &model.recorded_sampler(), model.board_half_extent());
            model.set_board_snow_coat(view.scene, coating.map());
        }
        effects.seek(grid, view.snow_cover, riders.front().recording, std::size_t(viewer.sample));
        CoursePresentation::SurfaceRiders surface;
        surface.primary = riders.front().model.get();
        surface.ground = &grid;
        if (view.interaction && surface.primary)
            surface.recorded_contact(riders.front().recording, std::size_t(viewer.sample));
        // Comparison recordings are translucent. Only the viewed rider
        // interrupts the skylight, and only while its mesh is drawn.
        std::optional<RiderBodyTick> viewed_body;
        if (viewer.show_riders && !first_person() && surface.primary && viewer.sample < route.size()) {
            surface.visible[surface.count++] = surface.primary;
            if (body) viewed_body = body->tick(applied_ticks(viewer.sample) - 1);
            surface.add_body(viewed_body);
        }
        if (!view.begin(camera, {viewer.sample, true}, surface, PowderPlay::recorded,
                        measuring ? &benchmark : nullptr))
            continue;
        const unsigned board_marks = effects.draw_board_trail(renderer);
        if (rider_trails) {
            rider_trails->seek(grid, view.snow_cover, riders.front().recording, std::size_t(viewer.sample));
            rider_trails->draw(renderer);
        }
        if (viewer.show_riders) {
            for (const auto& rider : visible_riders) {
                if (!rider.model || viewer.sample >= rider.recording.points.size()) continue;
                view.draw_rider(*rider.model);
            }
        }
        shadow.draw();
        if (measuring) benchmark.mark(CourseBenchmark::riders);
        drawn_segments = 0;
        for (const auto& trail : marks) drawn_segments += trail.draw(renderer, viewer.sample);
        board_stats = effects.draw(renderer, board_marks);
        if (view.cloud) view.cloud->draw(renderer);
        drawn_segments += board_stats.trail_segments;
        if (measuring) benchmark.mark(CourseBenchmark::tracks);
        view.weather(grid, {viewer.sample, true});
        if (measuring) benchmark.mark(CourseBenchmark::weather);
        if (hud && viewer.show_hud)
            hud->draw(renderer, view.width, view.height, options.hud_scale, viewer.sample);
        if (measuring) benchmark.mark(CourseBenchmark::hud);
        view.present();
        if (viewer.snapshot) {
            viewer.snapshot = false;
            const auto start = Clock::now();
            capture_viewer_frame(view.display, pixels);
            // Encoding a PNG shouldn't skip the part the player is watching.
            previous += Clock::now() - start;
        }
        const auto end = Clock::now();
        const auto elapsed_ms = std::chrono::duration<double, std::milli>(end - view.frame_start).count();
        submit_ms += elapsed_ms;
        const auto stats = renderer.stats();
        if (measuring) {
            benchmark.mark(CourseBenchmark::present, end);
            benchmark.frame_ms.push_back(elapsed_ms);
            if (options.benchmark_window) benchmark.present_returns.push_back(end);
            benchmark.gpu_samples.emplace_back(stats.gpuMs, stats.gpuPassMs, stats.gpuFrameAge);
            if (options.profile_frames)
                benchmark.details.emplace_back(benchmark.current, viewer.sample, stats.drawCalls, stats.triangles,
                                               view.visible_objects, view.terrain.draws, renderer.profile(),
                                               benchmark.resident_memory());
        }
        if (stats.gpuMs >= 0) { gpu_ms += stats.gpuMs; ++timed_frames; }
        if (!options.video.empty()) {
            const auto [width, height] = read_frame(renderer, pixels);
            if (width != view.width || height != view.height)
                throw std::runtime_error("Video frame dimensions differ from the course display");
            if (!video) video.emplace(options.video, width, height, options.video_fps);
            video->write(pixels);
        }
        if (frame_limit && view.frames == frame_limit) break;
        if ((viewer.paused || (viewer.speed == 0 && !timed_shot())) && !viewer.free)
            SDL_WaitEventTimeout(nullptr, 50);
    }
    nlohmann::json report{{"route", route_path}, {"sample", viewer.sample}};
    view.finish(report, coating.map());
    if (video) {
        video->finish();
        report["video"] = {{"path", options.video.string()}, {"fps", options.video_fps},
                           {"first_sample", options.sample}, {"speed", options.speed}};
    }
    if (view.frames) report["mean_submit_and_present_ms"] = submit_ms / view.frames;
    report["gpu_timing_samples"] = timed_frames;
    if (timed_frames) report["mean_gpu_ms"] = gpu_ms / timed_frames;
    benchmark.report(report, renderer);
    if (options.benchmark_window) {
        report["benchmark_window"] = true;
        report["frame_limit_fps"] = options.frame_limit_fps;
        report["video_driver"] = SDL_GetCurrentVideoDriver();
        const auto output = SDL_GetDisplayForWindow(view.display.window());
        const auto* mode = SDL_GetCurrentDisplayMode(output);
        if (mode && mode->refresh_rate > 0) report["display_refresh_hz"] = mode->refresh_rate;
        else report["display_refresh_hz"] = nullptr;
    }
    report["camera"] = viewer.camera + 1;
    report["speed"] = viewer.speed;
    report["effective_speed"] = viewer.paused ? 0.0 : timed_shot() ? shots->playback_speed(viewer.speed) : viewer.speed;
    effects.count_drawn(board_stats);
    report["powder_particles"] = board_stats.particles;
    report["powder_clumps"] = board_stats.powder_clumps;
    report["powder_mist"] = board_stats.powder_mist;
    report["powder_triangles"] = board_stats.powder_triangles; // not in "triangles"
    report["stream_triangles"] = board_stats.stream_triangles;
    report["stream_shadow_triangles"] = board_stats.stream_shadow_triangles;
    report["course_cameras"] = viewer.spectator && !viewer.free;
    report["free_camera"] = viewer.free;
    report["smooth_camera"] = smooth_follow();
    report["chase_camera"] = rider_view() && !first_person() && std::holds_alternative<RecordedChaseCamera>(cameras[viewer.camera]);
    report["first_person"] = first_person();
    report["roll_radians"] = roll;
    report["comparisons"] = options.comparisons;
    for (const auto& file : options.local_comparisons) report["comparisons"].push_back(file.string());
    report["original_track_segments"] = board_stats.trail_segments;
    report_rider_trails(report, rider_trails ? rider_trails->stats() : RiderTrailStats{});
    report["rider_shadow_quads"] = shadow.quads();
    if (hud && viewer.show_hud) {
        const auto reading = replay_readout(riders.front().recording, viewer.sample);
        report["hud"] = {{"clock", reading.marked_clock ? "marker" : "file"},
                         {"centiseconds", reading.displayed_centiseconds()}, {"elapsed_ticks", reading.elapsed_ticks},
                         {"scale", options.hud_scale}};
        if (reading.speed_kmh) report["hud"]["speed_kmh"] = *reading.speed_kmh;
    }
    if (!options.player.empty()) {
        report["rider_config"] = options.player;
        report["board_config"] = options.board;
        const auto& name = riders.front().recording.rider;
        report["recorded_name"] = name.empty() ? "" : decode_player_text(name);
    }
    report["visible_trace_segments"] = drawn_segments;
    return report;
}
} // namespace

nlohmann::json view_rider(const Installation& game, const ViewOptions& options) {
    Display display(options, !options.capture.empty(), "Boarder Zone — Rider animation");
    auto result = animate_rider(display.window(), *display.renderer, game, options);
    if (!options.capture.empty()) save_capture(*display.renderer, options.capture);
    return result;
}

nlohmann::json view_course(const Installation& game, const ViewOptions& options) {
    const auto config = course_config(options);
    const auto directory = course_content_directory(config);
    // DAT carries a name and markers, not a course ID. Only explicit local
    // selections can come from outside the installation's course directory.
    const auto installed_key = [&](std::string_view name) {
        auto key = resource_key(name);
        if (!key.starts_with(directory + "replays/")) throw std::runtime_error("Select a replay from this course");
        return key;
    };
    std::string recording = options.local_replay.string();
    const fs::path* primary_file = &options.local_replay;
    if (!options.recording.empty()) {
        recording = installed_key(options.recording);
        primary_file = &game.require(recording);
    } else if (recording.empty()) {
        for (const char* leaf : {"replay_0.dat", "guide.dat"}) {
            const auto match = game.files().find(directory + "replays/" + leaf);
            if (match == game.files().end()) continue;
            recording = match->first;
            primary_file = &match->second;
            break;
        }
    }
    const auto comparison_count = options.comparisons.size() + options.local_comparisons.size();
    RecordedRider primary;
    auto& recording_data = primary.recording;
    auto& route = recording_data.points;
    std::vector<ReplayAnimation> animations;
    const bool show_riders = !options.player.empty();
    const CourseAppearance appearance(game, options, show_riders);
    const bool original_tracks = appearance.tracks == BoardTracks::original;
    const bool board_effects = original_tracks || appearance.powder;
    const bool deck_tracks = appearance.tracks == BoardTracks::persistent && options.quality.wobble_snow;
    if (recording.empty()) {
        if (options.course_cameras) throw std::runtime_error("Course cameras require a recorded route");
        const auto objects = read_settings(game.require(directory + "object_data.txt"));
        const auto position = vector3(block(objects, "Player_Start_Location"), "loc");
        route.push_back({position.x, position.y, position.z});
        std::cerr << "No recording for this course. Static view from Player_Start_Location; press F to fly.\n";
    } else {
        recording_data = read_replay_motion(*primary_file, appearance.tracks != BoardTracks::off || appearance.powder || show_riders,
                                            show_riders || board_effects || deck_tracks ? &animations : nullptr);
    }
    if (!(options.sample >= 0 && options.sample <= double(route.size()) - 1))
        throw std::runtime_error("Sample outside this recording (count: " + std::to_string(route.size()) + ")");
    const auto grid = read_terrain(game, config);
    CourseCameras cameras;
    if (recording.empty() && (show_riders || options.hud || appearance.tracks != BoardTracks::off || appearance.powder || comparison_count))
        throw std::runtime_error("A recorded route is required for riders, HUD, trails, powder and comparisons");
    int movie_frames = 0;
    if (!options.video.empty()) {
        if (recording.empty()) throw std::runtime_error("Video export requires a recorded route");
        const double intervals = (double(route.size() - 1) - options.sample) * options.video_fps / (100 * options.speed);
        movie_frames = 1 + int(std::floor(intervals));
        if (options.video_frames) movie_frames = std::min(movie_frames, options.video_frames);
    }
    CoursePresentation view(options, appearance, "Boarder Zone — Course viewer", movie_frames);
    // Mesh destructors need a live renderer, also on a partial course load.
    std::vector<RecordedRider> riders;
    riders.reserve(1 + comparison_count);
    riders.push_back(std::move(primary));
    std::optional<RecordedDirector> shots;
    const auto load_shots = [&](const Settings& objects) {
        if (recording.empty() || (view.frame_limit && !options.course_cameras)) return;
        try {
            shots.emplace(grid, objects, riders.front().recording, options.quality.clear_replay_camera);
            if (!shots->available()) {
                shots.reset();
                if (options.course_cameras) throw std::runtime_error("This course has no spectator cameras");
            }
        } catch (const std::runtime_error& error) {
            if (options.course_cameras) throw;
            view.scene.warnings.insert(std::string("Spectator cameras unavailable: ") + error.what());
        }
    };
    std::optional<ReplayHud> hud;
    std::vector<ReplayMarks> marks;
    std::optional<PoseSampler> hidden_sampler;
    // The viewed rider's snow capsules; comparison recordings have none.
    std::optional<RecordedBody> viewed_body;
    BoardEffects effects;
    RiderShadow shadow;
    std::optional<RecordedRiderTrails> rider_trails;
    view.load(game, grid, directory, config, [&](const CourseSource& source, const CourseQuality& quality) {
        RecordedDeck deck;
        if (show_riders) {
            riders.front().model = std::make_unique<RiderModel>(source, view.scene, options.player, options.board,
                                                                std::move(animations), glm::vec4(1));
            auto& model = *riders.front().model;
            if (quality.player_shadow)
                shadow.load(source, view.scene, model.recorded_sampler(), model.board_half_extent());
            if (original_tracks) rider_trails.emplace(source, view.scene, model.recorded_sampler());
            deck = {&model.recorded_sampler(), model.board_half_extent()};
        } else if (board_effects || view.interaction) {
            // A DAT has no equipment selection. Match the solo defaults
            // without submitting a rider or loading its textures.
            auto& rig = hidden_sampler.emplace(game, "data/characters/akiko/plrcnf.txt", std::move(animations));
            deck = {&rig, rig.board_half_extent(game, {game, "data/boards/board_1/boardcnf.txt"})};
        }
        deck.smooth = options.quality.smooth_rider;
        if (view.scene.wobble_snow && show_riders)
            deck.body = &viewed_body.emplace(riders.front().model->recorded_sampler(), riders.front().recording,
                                             deck.smooth, grid, deck.half_extent);
        if (appearance.tracks == BoardTracks::persistent)
            marks.emplace_back().load(source, riders.front().recording, &view.scene.ground_surface, 0,
                                      bool(view.interaction), deck);
        if (board_effects)
            effects.load(source, view.scene, original_tracks, appearance.powder, options.wind,
                         deck.half_extent, deck.rig, PowderPlume::Detail::rider, deck.body);
        cameras = read_cameras(game, halfpipe_level(source.level), options, grid, riders.front().recording,
                               riders.front().model.get());
        unsigned palette = 0;
        const auto compare = [&](const fs::path& file) {
            if (fs::equivalent(*primary_file, file))
                throw std::runtime_error("Comparison must be a different recording from this course");
            std::vector<ReplayAnimation> comparison_poses;
            auto comparison = read_replay_motion(file, true, show_riders ? &comparison_poses : nullptr);
            marks.emplace_back().load(source, comparison, nullptr, palette++);
            if (show_riders) {
                auto tint = marks.back().color();
                tint.a = 0.45f;
                riders.push_back({std::move(comparison), std::make_unique<RiderModel>(
                    source, view.scene, options.player, options.board, std::move(comparison_poses), tint)});
            } else if (options.hud && riders.size() == 1) {
                riders.push_back({std::move(comparison), nullptr});
            }
        };
        for (const auto& other : options.comparisons) compare(game.require(installed_key(other)));
        for (const auto& file : options.local_comparisons) compare(file);
        if (options.hud)
            hud.emplace(source, riders.front().recording, riders.size() > 1 ? &riders[1].recording : nullptr);
    }, nullptr, load_shots);
    return render_course(view, effects, shadow, rider_trails ? &*rider_trails : nullptr,
                         riders, hud, grid, cameras, marks, recording, shots ? &*shots : nullptr,
                         viewed_body ? &*viewed_body : nullptr);
}

namespace {
// G 100797a1 and 1007b2f8 look up the Guide by name. The recording header
// names the person who rode the line, not the character to draw.
std::string guide_character(const Installation& game, const Settings& roster) {
    for (const auto& entry : roster) {
        if (entry.name != "player") continue;
        auto config = text(entry.children, "player_config_file");
        if (text(read_settings(game.require(config)), "player_name") == "Guide") return config;
    }
    throw std::runtime_error("No Guide character in player_types.txt");
}

struct PaceRider {
    std::vector<ReplayAnimation> poses;
    Trajectory path;

    PaceRider(const fs::path& file, bool simulate_only)
        : path(read_replay_motion(file, !simulate_only, simulate_only ? nullptr : &poses)),
          clock(path.points), pair(clock.pair_at(0)), body(path.points.front()) {}

    std::optional<std::size_t> sample(std::size_t tick) const { return clock.sample_at(tick); }

    void observe(std::size_t completed, const RecoveryView& observer, RecordedRiderTrails* trails,
                 const HeightField& grid, const SnowCover& cover) {
        pair = clock.pair_at(completed);
        const auto origin = interpolate_position(path.points, pair.current, pair.fraction);
        body = {origin.x, origin.y, origin.z};
        // G 10080140/10080420: use the post-advance recorder position.
        // The ghost geometry bound is 2 m, with no AI distance cut.
        const bool visible = observer.in_cone(origin, 2.f);
        if (trails) trails->step(grid, cover, path, pair, body, visible);
        else if (audio_board) audio_board->publish(pair, visible);
        in_view = visible;
    }

    void observe_review(const ReviewFrame& frame, RecordedRiderTrails* trails,
                        const HeightField& grid, const SnowCover& cover) {
        pair = frame.pair;
        body = {frame.origin.x, frame.origin.y, frame.origin.z};
        in_view = frame.visible;
        if (trails) trails->step(grid, cover, path, pair, body, in_view);
        else if (audio_board) audio_board->publish(pair, in_view);
    }

    void restart(bool same_actor) {
        pair = clock.pair_at(0);
        body = path.points.front();
        if (audio_board) audio_board->reset(same_actor);
        if (!same_actor) in_view = true;
    }

    TimedSoundSource sound_source(const PoseSampler& sampler, const std::optional<RecordedRiderTrails>& trails) {
        // Reuse the exact board sampled by trails. With marks off, only
        // the publication clock is needed, not snow geometry or textures.
        return {path, sampler, pair, trails ? trails->published_rig() : audio_board.emplace().rig};
    }

    bool visible() const { return in_view; }
    RideMap::Rider marker(unsigned slot) const {
        return RideMap::Rider::ghost(slot, body, path.points, pair.current);
    }
    void prepare(RiderModel& model, const CourseScene& scene) const {
        if (!visible()) return;
        model.prepare(path, pair, scene, replay_transform(path, pair, false));
    }

private:
    LiveGhostClock clock;
    ReplayPair pair;
    TrackPoint body;
    std::optional<RecordedPublication> audio_board;
    bool in_view = true;
};

// A lane owns its emitter clocks and meshes. All lanes borrow the same
// terrain and texture library; none writes into the field's simulation.
struct RiderEffects {
    std::optional<LiveSnow> snow;
    RiderShadow shadow;
    std::span<const PersistentTrackChunk> tracks;
    BoardEffectStats stats;
    RiderTrailStats rider_trail_stats;
    unsigned segments = 0;
    bool visible = true;
    RiderCoating coat; // snow stuck to the live rider's clothes

    // After each tick's snow step.
    void step_coat(const HeightField& grid, const SnowCover& cover, float snowfall) {
        if (!snow) return;
        if (const auto& body = snow->body()) coat.step(*body, snow->imprints(), grid, cover, snowfall);
    }

    void load(const CourseSource& source, const CourseScene& scene, const RiderModel& model,
              const LiveRide& ride, bool project_shadow, BoardTracks style, bool powder, float wind,
              bool human, PowderPlume::Detail detail = PowderPlume::Detail::background) {
        if (project_shadow) shadow.load(source, scene, ride.sampler(), model.board_half_extent());
        if (style != BoardTracks::off || powder) {
            const auto* rig = human && style == BoardTracks::original ? &ride.sampler() : nullptr;
            snow.emplace(source, scene, style, powder, wind, model.board_half_extent(), rig, detail);
        }
    }

    void prepare() {
        if (!snow) return;
        snow->present();
        tracks = snow->prepare_tracks();
    }

    void draw_marks() {
        if (!snow) return;
        stats.trail_segments = snow->draw_board_trail();
        rider_trail_stats = snow->draw_rider_trails();
    }

    void draw(CoursePresentation& view) {
        shadow.draw();
        segments = 0;
        if (!tracks.empty()) {
            const auto& light = view.scene.lighting;
            const Frustum frustum(light.projection * light.view);
            for (const auto& strip : tracks) {
                if (!frustum.visible(strip.center, strip.radius)) continue;
                view.display.renderer->draw(strip.draw);
                segments += strip.segments;
            }
        }
        if (snow) stats = snow->draw_effects(stats.trail_segments);
        segments += stats.trail_segments;
    }

    void report(nlohmann::json& output) const {
        output["rider_shadow_quads"] = shadow.quads();
        output["original_track_segments"] = stats.trail_segments;
        output["visible_trace_segments"] = segments;
        report_rider_trails(output, rider_trail_stats);
        auto shown = stats;
        if (snow) snow->count_drawn(shown);
        output["powder_particles"] = shown.particles;
        output["powder_clumps"] = shown.powder_clumps;
        output["powder_mist"] = shown.powder_mist;
        output["powder_triangles"] = shown.powder_triangles;
        output["stream_triangles"] = stats.stream_triangles;
        output["stream_shadow_triangles"] = stats.stream_shadow_triangles;
    }
};

// A result owns cursors, not another simulation. All borrowed recordings
// stay immutable until this group is detached before a real retry.
struct ResultReview {
    struct Rider {
        LiveRide& source;
        RiderModel& model;
        RiderEffects& effects;
        unsigned lane;
        ReviewActor actor;
        RiderCoatingReplay coat;

        Rider(LiveRide& ride, RiderModel& model, RiderEffects& effects, unsigned lane)
            : source(ride), model(model), effects(effects), lane(lane), actor(ride.review().path) {
            source.sampler().begin_review(ride.review().poses);
            if (effects.snow) effects.snow->reset(&actor.frame(), &source.sampler());
        }
        ~Rider() { source.sampler().end_review(); }
    };
    struct Retained {
        PaceRider& pace;
        RecordedRiderTrails* trails;
        ReviewActor actor;

        Retained(PaceRider& pace, std::optional<RecordedRiderTrails>& marks)
            : pace(pace), trails(marks ? &*marks : nullptr),
              actor(pace.path, ReviewTrack::legacy, pace.visible()) {
            restart();
        }
        void restart() {
            pace.restart(true);
            if (trails) trails->restart(true);
        }
    };

    std::array<std::optional<Rider>, max_race_players> riders;
    std::array<const ReviewFrame*, max_race_players> frames{};
    std::array<std::optional<Retained>, ghost_colors.size() + 1> retained;
    unsigned count = 0, retained_count = 0;
    ReviewClock clock;
    ReviewControls controls;
    std::uint64_t dispatches = 0, rewinds = 0;

    void add(LiveRide& ride, RiderModel& model, RiderEffects& effects, unsigned lane) {
        const auto& rider = riders[count].emplace(ride, model, effects, lane);
        frames[count++] = &rider.actor.frame();
    }
    const ReviewFrame& target() const { return *frames[0]; }
    auto sources() const { return std::span(frames).first(count); }
    ReplayClock readout() const { return ReplayClock(marker_ticks(target().path.markers, target().cursor)); }

    void rewind() {
        ++rewinds;
        clock.reset();
        for (unsigned i = 0; i < count; ++i) {
            auto& rider = *riders[i];
            rider.actor.reset();
            if (rider.effects.snow) rider.effects.snow->reposition();
        }
        for (unsigned i = 0; i < retained_count; ++i) {
            retained[i]->actor.reset();
            retained[i]->restart();
        }
    }

    void step(LiveCamera& camera, LiveAudio* audio, const SnowCover& cover, Uint64 deadline,
              JudgedRide* retained_ride, RaceField* review_field) {
        if (audio) audio->observe_review(camera, sources());
        const RecoveryView observer{camera.pose.eye, camera.pose.forward, camera.cone_depth};
        // G 1013fe5e sets scene time before any actor can stop or rewind.
        const float dispatch_time = clock.rate() * .01f;
        bool wrapped = false;
        // G 10094f70 prepends the clones. A target wrap occurs *inside*
        // traversal: earlier CPUs do not step again; later ghosts see rate 1.
        const auto advance = [&](ReviewActor& actor, bool primary) {
            const bool head = primary && camera.first_person();
            const auto result = actor.step(clock.rate(), observer, head, primary);
            if (result == ReviewStep::stop) clock.stop();
            if (result == ReviewStep::rewind) {
                rewind();
                wrapped = true;
                actor.step(0, observer, head, true);
            }
        };
        for (unsigned i = 1; i <= count; ++i) {
            const auto slot = i == count ? 0 : i;
            auto& rider = *riders[slot];
            const bool reversing = clock.rate() < 0;
            advance(rider.actor, slot == 0);
            if (rider.effects.snow)
                rider.effects.snow->step_review(rider.source.sampler(), rider.actor.frame(), reversing, dispatch_time);
        }
        auto& ride = riders[0]->source;
        for (unsigned i = 0; i < retained_count; ++i) {
            auto& other = *retained[i];
            advance(other.actor, false);
            other.pace.observe_review(other.actor.frame(), other.trails, ride.terrain(), cover);
        }
        // G US 10140650 / EU 101405b0 samples speed and then camera
        // after the actors have advanced at the previous rate.
        const auto input = controls.poll(deadline);
        clock.adjust_speed(input.faster, input.slower);
        if (input.camera) camera.toggle_review_view(target(), ride.sampler());
        // G 10011efd polls F1 then F2 only in rider view. All observers
        // see the same presses, even when their camera geometry differs.
        const auto views = controls.views(deadline, !camera.shot);
        const ReviewViewStep view_step{wrapped, views.nearer, views.farther};
        camera.follow_review(target(), ride.sampler(), view_step);
        clock.finish_cycle(camera.shot == CourseShot::Spectator ? &camera.director : nullptr);
        if (retained_ride) {
            if (input.camera) retained_ride->toggle_club_view(target(), ride.sampler());
            retained_ride->follow_club_review(target(), ride.sampler(), view_step);
            // One virtual Paint per dispatch, independent of renderer cadence.
            retained_ride->paint_club_review(1, clock.rate());
        } else if (review_field) {
            // Use the course observer, not the viewer's distance or terrain clearance.
            auto& observer = review_field->review_camera();
            if (input.camera) observer.toggle_review_view(target(), ride.sampler());
            observer.follow_review(target(), ride.sampler(), view_step);
            review_field->paint_review_snow(observer.pose.eye, observer.pose.forward, 1, clock.rate());
        }
        if (audio) audio->step_review(camera, sources());
        ++dispatches;
    }

    void prepare(const CourseScene& scene, glm::vec3 eye, bool first_person, const SnowCover& cover,
                 float snowfall) {
        for (unsigned i = 0; i < count; ++i) {
            auto& rider = *riders[i];
            const auto& frame = rider.actor.frame();
            auto& rig = rider.source.sampler();
            const bool head = i == 0 && first_person;
            auto* recorded = rider.effects.snow ? rider.effects.snow->review_body() : nullptr;
            if (recorded) {
                const auto& grid = rider.source.terrain();
                const auto ticks =
                    std::min(std::size_t(replay_display_tick(frame.cursor)), frame.path.points.size() - 1) + 1;
                rider.model.set_snow_coat(scene, &rider.coat.sample(ticks, grid, cover, snowfall,
                    [&](std::size_t tick) {
                        const auto pose = recorded->tick(tick);
                        return std::pair(pose, body_imprints(pose, grid, cover));
                    }));
            } else rider.model.set_snow_coat(scene, nullptr);
            if (!head && frame.visible) rider.model.prepare_review(rig, frame, scene);
            rider.effects.shadow.prepare_review(scene, eye, rig, frame, head);
        }
    }
};

struct TimeTrial : PaceRider {
    unsigned slot;

    std::string key;
    bool numbered;

    TimeTrial(const fs::path& file, bool simulate_only, unsigned number, std::string_view recording, bool is_numbered)
        : PaceRider(file, simulate_only), slot(number), key(recording), numbered(is_numbered) {}

    std::optional<GhostTiming> timing(const LiveRide& ride) const {
        if (numbered) return ride.measure_numbered_ghost(path);
        // Validate the entire DAT, but never time a finish beyond the
        // live actor's last playable pair (a zero segment or unpaired tail).
        const auto measured = ride.measure_ghost(path);
        if (!sample(measured.finish_tick)) return std::nullopt;
        return measured;
    }

    glm::vec4 tint(std::size_t count) const {
        auto color = count == 1 ? glm::vec4(.35f,.85f,1,1) : ghost_colors.at(slot);
        color.a = .5f;
        return color;
    }

    nlohmann::json comparison(const LiveFrame& player, const std::optional<GhostTiming>& timing) const {
        using nlohmann::json;
        auto deltas = json::array(), targets = json::array();
        for (unsigned i = 0; i <= player.checkpoints; ++i) {
            targets.push_back(timing ? json(timing->results[i]) : json(nullptr));
            deltas.push_back(timing && player.results[i] > 0 ?
                             json(timing->delta_centiseconds(i, player.results[i])) : json(nullptr));
        }
        const auto index = sample(player.tick);
        return {{"sample", index ? json(*index) : json(nullptr)},
                {"rider", path.rider.empty() ? "" : decode_player_text(path.rider)},
                {"start_tick", timing ? json(timing->start_tick) : json(nullptr)},
                {"finish_tick", timing ? json(timing->finish_tick) : json(nullptr)},
                {"results", std::move(targets)}, {"player_minus_ghost_centiseconds", std::move(deltas)}};
    }
};
} // namespace

nlohmann::json play_course(const Installation& game, const ViewOptions& options,
                           Championship* race, NetworkSession* network, JudgedEvent* judged, ClubStage* club_stage) {
    if (!(options.sample >= 0 && options.sample <= std::numeric_limits<unsigned>::max() &&
          std::floor(options.sample) == options.sample))
        throw std::runtime_error("Live sample must be a non-negative whole tick count");
    const auto config = course_config(options);
    const auto directory = course_content_directory(config);
    const auto mode = course_mode(config);
    if (options.arcade_seed && mode != CourseMode::Downhill)
        throw std::runtime_error("Arcade Race requires a downhill course");
    if (mode != CourseMode::Downhill && options.time_attack)
        throw std::runtime_error("Time Attack and numbered ghosts require a downhill course");
    if ((options.guide || options.menu_guide) && mode == CourseMode::Downhill && !options.time_attack)
        throw std::runtime_error("Select Practice, a trick event or --time-attack to ride with --guide");
    if (!options.record_book.empty() && mode == CourseMode::Downhill && !race && !options.arcade_seed && !options.time_attack)
        throw std::runtime_error("Use Arcade race or Time trial to enter downhill records");
    std::optional<RouteRecorder> route_recorder;
    std::string route_key;
    std::size_t saved_route_points = 0;
    if (const auto* project = options.ai_route_project) {
        if (mode != CourseMode::Downhill || race || network || options.arcade_seed || options.time_qualifier)
            throw std::runtime_error("--record-ai-path requires a full solo downhill ride");
        route_key = next_ai_route(*project, game);
        const auto target = fs::weakly_canonical(project->project() / route_key);
        for (const auto* output : {&options.record_ride, &options.record_replay, &options.capture})
            if (!output->empty() && fs::weakly_canonical(fs::absolute(*output)) == target)
                throw std::runtime_error("Choose separate output files for the AI route, input log, replay and capture");
        route_recorder.emplace();
    }
    std::optional<RecordBook> book;
    if (options.time_attack || !options.record_book.empty()) book.emplace(game, config, options.record_book);
    const bool accelerated = options.simulate_only || !options.capture.empty();
    const bool ask_for_ghost = !accelerated && options.time_attack && !options.record_book.empty() && !options.keep_ghost;
    const bool record_ghost = options.time_attack && (options.keep_ghost || ask_for_ghost);
    std::vector<RideCommand> commands;
    std::optional<RideRecorder> recorder;
    std::optional<RaceDraw> recorded_draw;
    std::optional<QualifierDraw> judged_draw;
    bool recorded_inputs = false;
    PipePlayback pipe_playback = PipePlayback::current;
    std::optional<RideIdentity> identity;
    const bool qualifying_time = judged && options.time_qualifier;
    if (!options.ride_script.empty() || !options.record_ride.empty()) {
        identity.emplace(game_edition(game), config, resource_key(options.player),
                         resource_key(options.board), options.weather, options.arcade_seed, options.goofy);
        if (network) identity->network = {network->lobby().local_lane, unsigned(network->lobby().seats.size())};
        identity->championship_race = race != nullptr;
        identity->time_qualifier = qualifying_time;
        identity->trick_qualifier = judged && judged->qualifying && !qualifying_time;
        identity->exhibition = judged && !judged->qualifying;
        identity->championship_practice = options.championship_practice_clock.has_value();
        if (!options.ride_script.empty())
            commands = read_ride_script(options.ride_script, *identity, &recorded_draw, &recorded_inputs,
                                        &judged_draw, &pipe_playback);
    }
    // A v29 Arcade tape without a draw still owns its legacy launch. An
    // unversioned input script, by contrast, drives a new race.
    const bool legacy_drawless_arcade = options.arcade_seed && recorded_inputs && !recorded_draw;
    // Older practice recordings started on the solo marker and had no cold load.
    const bool practice = options.championship_practice_clock && (!recorded_inputs || judged_draw);
    if (identity) identity->championship_practice = practice;
    // G 10109d30 keeps one six-call sound clock across rides. A recorded
    // start owns its clock, including cold Arcade logs without a launch draw.
    unsigned sound_phase = network || (recorded_inputs && (options.arcade_seed || race)) ? 0 : ride_sound_phase();
    std::optional<SnowField> origin;
    RideLoad load;
    const bool retained = race && club_stage;
    const bool warm_solo = (practice || qualifying_time) && club_stage && club_stage->track;
    std::optional<std::uint32_t> race_clock;
    if (retained || warm_solo) {
        load.retained = club_stage->track;
        load.championship_practice = practice;
        sound_phase = club_stage->phase;
    } else if (judged || practice) {
        // G 10125d57 / 10125cb7: cold Enter reseeds after the host drew
        // the weather. An explicit career clock replaces time(), not rand().
        if (!judged_draw) {
            const auto seed = practice ? *options.championship_practice_clock : judged->session.load_clock();
            judged_draw.emplace(seed, sound_phase, 0);
        }
        sound_phase = judged_draw->sound_phase;
        load = {judged_draw->load_seed, &origin, practice};
    } else if (race) {
        race_clock = championship_load_seed(*race, recorded_draw);
        if (race_clock) load = {*race_clock, &origin};
        else load.seed = race->qualifying_placement.value_or(1);
    }
    LiveRide ride(game, config, options.player, options.board, options.weather,
                  options.keep_ghost || ask_for_ghost || !options.record_replay.empty(),
                  options.time_qualifier ? RaceDistance::FirstCheckpoint : RaceDistance::Full, options.goofy, load);
    if (recorded_inputs) ride.configure_pipe_playback(pipe_playback);
    if (route_recorder) ride.record_route(*route_recorder);
    std::optional<NetworkField> players;
    if (network) players.emplace(game, network->lobby(), ride);
    bool confirmed = false, started = false;
    std::optional<NetworkTraceWriter> network_trace;
    const auto load_network = [&] {
        const auto checksum = players->checksum();
        if (!options.record_network.empty())
            network_trace.emplace(options.record_network, network->lobby(), checksum);
        network->loaded(checksum);
    };
    // A judged ride can own a playing speaker. Destroy it and all effect
    // meshes before the presentation tears down SDL and the renderer.
    std::optional<CourseAppearance> course_appearance;
    std::optional<CoursePresentation> presentation;
    std::optional<JudgedRide> competition;
    std::optional<ArcadeRace> arcade;
    std::optional<RaceField> field;
    std::optional<ChampionshipMusic> championship_music;
    if (judged || practice) {
        if (qualifying_time) judged->time_placement = ride.placement_seed();
        if (warm_solo) competition.emplace(game, ride, config, options.player, *club_stage);
        else competition.emplace(game, ride, config, options.player, std::move(origin), sound_phase,
                                 judged_draw->runout_ticks, judged && !judged->qualifying, judged_draw->legacy_trick);
        if (club_stage) competition->retain_club_course();
        if (practice && club_stage) competition->set_practice_runout(0);
        if (!accelerated) championship_music = competition->take_music();
    } else if (race) {
        if (recorded_draw) field.emplace(game, *race, ride, recorded_draw, load.origin);
        else {
            const auto shuffle = retained ? club_stage->shuffle_seed :
                                 race_clock ? ride.seed_after_placement() : race->seed;
            championship_music.emplace(music_playlist(game, PlaylistUse::race), shuffle);
            const auto seed = championship_music->route_seed();
            auto draw = retained ? club_stage->draw(seed) :
                RaceDraw{seed, 0, race->cold_race ? CameraVelocityHistory{} : race->qualifying_observer,
                         sound_phase, race_clock};
            field.emplace(game, *race, ride, std::move(draw), retained ? &club_stage->snow : load.origin);
            if (retained) field->paint_launch_snow(club_stage->forward);
        }
    } else if (options.arcade_seed) {
        arcade.emplace(arcade_race(game, config, options.player, options.board, *options.arcade_seed,
                                  options.player_name));
        auto draw = recorded_draw.value_or(RaceDraw{arcade->seed, 0, {}, sound_phase});
        if (legacy_drawless_arcade) {
            draw.sound_indices = {};
            draw.speech_clock = SpeechClock::steady;
        }
        field.emplace(game, *arcade, ride, std::move(draw));
    }
    const bool record_race_draw = field && !legacy_drawless_arcade;
    if (!options.record_ride.empty()) {
        // Old assisted rides used the same tags as unassisted rides. Do not
        // upgrade their movement rules when playing and recording together.
        if (!network && !field && !practice && !qualifying_time)
            identity->pipe_assist = ride.uses_halfpipe() && pipe_playback != PipePlayback::legacy;
        if (record_race_draw) identity->race_draw = field->draw();
        if (judged_draw) {
            identity->qualifier_draw = judged_draw;
            identity->qualifier_draw->runout_ticks = 0;
        }
        recorder.emplace(options.record_ride, *identity);
    }
    const auto& player_name = arcade ? arcade->human.name : options.player_name;
    std::string solo_name;
    const bool tricks = mode == CourseMode::BigAir || mode == CourseMode::Halfpipe;
    const bool automatic_replay = !accelerated && !network &&
        (field || tricks || mode == CourseMode::Practice || options.time_attack || options.time_qualifier ||
         options.career_event == ViewOptions::CareerEvent::practice);
    if (player_name.empty() && (book || tricks || mode == CourseMode::Practice))
        solo_name = solo_rider_name(game, mode, roster_item_id(resource_key(options.player)));
    const auto& display_name = player_name.empty() ? solo_name : player_name;
    // B/E 4266b2 -> 426e19: publish Arcade records and judge competition
    // runs on entering results. Quit or Restart can precede that transition.
    const bool arcade_tricks = tricks && options.career_event == ViewOptions::CareerEvent::none;
    const bool rank_after_runout = automatic_replay && (options.time_attack || arcade_tricks || judged);
    std::optional<PaceRider> guide;
    const auto load_menu_guide = [&] {
        const auto file = game.files().find(directory + "replays/guide.dat");
        std::error_code error;
        if (file != game.files().end() && fs::is_regular_file(fs::symlink_status(file->second, error)) &&
            std::ifstream(file->second, std::ios::binary).good())
            guide.emplace(file->second, options.simulate_only);
        else {
            guide.reset();
            std::cerr << "Skipping unavailable Guide: " << directory << "replays/guide.dat\n";
        }
    };
    if (options.guide) guide.emplace(game.require(directory + "replays/guide.dat"), options.simulate_only);
    else if (options.menu_guide) load_menu_guide();
    std::optional<LiveCamera> chase;
    if (!options.simulate_only) {
        chase.emplace(game, ride, directory, options.camera, options.distance,
                      options.quality.clear_replay_camera, !options.time_qualifier);
        if (field && (recorded_draw || !field->draw().observer.samples.empty()))
            chase->reset(ride, field->draw().observer);
        else if (warm_solo) chase->reset(ride, competition->observer_history());
    }
    auto menu_ghosts = options.menu_ghosts;
    const auto ghost_count = menu_ghosts ? std::size_t(std::popcount(*menu_ghosts)) :
                                         options.comparisons.size() + options.local_comparisons.size();
    if (ghost_count > ghost_colors.size()) throw std::runtime_error("At most five ghosts per race");
    std::vector<TimeTrial> trials;
    trials.reserve(ghost_count);
    std::array<TrialClock, ghost_colors.size()> clocks;
    const auto add_ghost = [&](const fs::path& path, unsigned slot, std::string_view key, bool numbered) {
        const auto index = trials.size();
        auto& trial = trials.emplace_back(path, options.simulate_only, slot, key, numbered);
        clocks[index] = {trial.slot, trial.timing(ride)};
    };
    const auto numbered_replay_key = [&](unsigned slot) {
        return directory + "replays/replay_" + std::to_string(slot) + ".dat";
    };
    const auto load_menu_ghosts = [&] {
        // Both DLLs at 1007ab20: a failed course file open does not clear
        // the numbered option. The next reset still probes the same slot.
        for (unsigned slot = 0; slot < ghost_colors.size(); ++slot) {
            if (!(*menu_ghosts & (1u << slot))) continue;
            if (book->has_ghost(game, slot)) add_ghost(book->ghost(game, slot), slot, numbered_replay_key(slot), true);
            else std::cerr << "Skipping unavailable ghost: " << numbered_replay_key(slot) << '\n';
        }
    };
    if (menu_ghosts) load_menu_ghosts();
    // Local ghosts have display slots only. They never shift when a record is saved.
    for (const auto& path : options.local_comparisons)
        add_ghost(path, unsigned(trials.size()), path.native(), false);
    for (const auto& key : options.comparisons) {
        constexpr std::string_view folder = "replays/";
        const auto start = directory.size() + folder.size();
        if (!key.starts_with(directory) || !std::string_view(key).substr(directory.size()).starts_with(folder) ||
            key.find('/', start) != key.npos || !key.ends_with(".dat"))
            throw std::runtime_error("Select a timed ghost from this course's Replays directory");
        const auto leaf = std::string_view(key).substr(start);
        if (leaf == "guide.dat") throw std::runtime_error("Use --guide for the course guide, not --compare");
        const bool numbered = leaf.size() == 12 && leaf.starts_with("replay_") && leaf[7] >= '0' && leaf[7] <= '4';
        if (!numbered && options.comparisons.size() > 1)
            throw std::runtime_error("Top Five requires numbered course recordings Replay_0.dat to Replay_4.dat");
        const unsigned slot = numbered ? leaf[7] - '0' : 0;
        if (numbered && book) add_ghost(book->ghost(game, slot), slot, key, true);
        else add_ghost(game.require(key), slot, key, numbered);
    }
    std::vector<TimeAttackRecord> scores;
    std::array<float, 3> record;
    if (options.time_attack) {
        scores = book->clocks();
        record = time_attack_target(scores);
        ride.set_time_attack_target(record.back());
    }
    std::optional<TimeAttackPlacement> placement;
    RideScriptCursor script(commands);
    std::optional<nlohmann::json> completed, entry, field_crossing;
    bool offer_ghost = false;
    const auto append_results = [&](nlohmann::json& report) {
        if (practice) report["practice_seed"] = competition->random_state();
        if (retained) report[race->cold_race ? "retained_practice" : "retained_time"] = {
            {"seed", field->random_state()}, {"sound_phase", field->sound_phase()}};
        if (placement) {
            report["high_times"] = {{"seconds", time_attack_seconds(ride.frame().elapsed)},
                                    {"position", placement->position}, {"replay_slot", placement->replay_slot},
                                    {"replay_eligible", placement->replay_eligible()}};
        }
        if (entry) report["entry"] = std::move(*entry);
        // B/E 41f202 returns from the results viewer before 41f243 awards
        // the heat. The rows froze at scoring; the snow's draw stream did not.
        if (race && !field->results().empty())
            report["round"] = round_summary(field->commit(*race));
    };
    const auto finish = [&] {
        if (recorder && !competition) recorder->finish();
        auto report = field_crossing ? std::move(*field_crossing) : ride.report();
        if (saved_route_points) report["ai_route"] = {{"key", route_key}, {"points", saved_route_points}};
        if (options.time_qualifier) report["mode"] = "experimental_time_qualification";
        if (guide) {
            const auto index = guide->sample(ride.frame().tick);
            report["guide"] = {{"recording", directory + "replays/guide.dat"}, {"samples", guide->path.points.size()},
                               {"sample", guide->visible() && index ? nlohmann::json(*index) : nlohmann::json(nullptr)}};
        }
        if (options.time_attack) {
            report["mode"] = "experimental_time_attack";
            const auto& frame = ride.frame();
            report["record"] = record;
            auto& gaps = report["player_minus_record_centiseconds"] = nlohmann::json::array();
            for (unsigned i = 0; i <= frame.checkpoints; ++i)
                gaps.push_back(frame.results[i] > 0 ? nlohmann::json(time_attack_gap(frame.results[i], record[i])) :
                                                       nlohmann::json(nullptr));
            auto& comparisons = report["ghosts"] = nlohmann::json::array();
            for (std::size_t i = 0; i < trials.size(); ++i) {
                auto ghost = trials[i].comparison(ride.frame(), clocks[i].timing);
                ghost["recording"] = trials[i].key;
                comparisons.push_back(std::move(ghost));
            }
        }
        if (!options.record_replay.empty()) {
            const auto rider = text(read_settings(game.require(options.player)), "player_name");
            ride.save_replay(options.record_replay, rider);
            report["replay_samples"] = ride.frame().tick;
        }
        if (players) {
            report["mode"] = "network_race";
            report["field"] = players->report();
            report["checksum"] = players->checksum();
            report["confirmed"] = confirmed;
            if (network_trace) report["network_trace"] = options.record_network.string();
        }
        if (field) {
            report["mode"] = arcade ? "experimental_arcade_race" : "experimental_championship_race";
            report["field"] = field->report();
            if (arcade) report["arcade_seed"] = arcade->seed;
        }
        return report;
    };
    std::optional<RiderModel> rider;
    RiderEffects local_effects;
    auto& board_snow = local_effects.snow;
    std::optional<TreeSnow> trees;
    std::optional<PowderCloud> cloud;
    unsigned tree_particles = 0;
    BoardCoating board_coat;
    BoardCoatingReplay review_coat;
    const auto step_snow = [&] {
        if (board_snow) {
            board_snow->step(ride);
            local_effects.step_coat(ride.terrain(), presentation->snow_cover, presentation->snow_rate);
        }
        if (trees) trees->step(ride);
        if (cloud)
            board_coat.step(ride, presentation->snow_cover, presentation->snow_rate, rider->board_half_extent());
    };
    std::array<RiderEffects, max_race_players> rival_effects;
    // Each network rival's display rig, by lane: it also poses their body.
    std::array<PoseSampler*, max_race_players> remote_rigs{};
    std::optional<RecordedRiderTrails> guide_trails;
    std::array<std::optional<RecordedRiderTrails>, ghost_colors.size()> ghost_trails;
    SnowCover ghost_cover;
    RaceField::RivalUpdate observe_rival;
    bool recover = false;
    bool pose_dirty = true;
    const auto observe_ghosts = [&] {
        if (!chase || (!guide && trials.empty())) return;
        const RecoveryView observer{chase->pose.eye, chase->pose.forward, chase->cone_depth};
        const auto tick = ride.scene_tick();
        const auto& grid = ride.terrain();
        if (guide) guide->observe(tick, observer, guide_trails ? &*guide_trails : nullptr, grid, ghost_cover);
        for (std::size_t i = 0; i < trials.size(); ++i) {
            auto& marks = ghost_trails[i];
            trials[i].observe(tick, observer, marks ? &*marks : nullptr, grid, ghost_cover);
        }
    };
    std::optional<ReplayHud> hud;
    const auto capture_results = [&] {
        if (!hud || network || judged) return;
        const bool published = entry && entry->contains("place");
        const unsigned place = placement ? placement->position :
                               tricks && published ? entry->at("place").get<unsigned>() : 0;
        hud->capture_results(ride.frame(), place, published);
    };
    const auto result_ready = [&] {
        if (field) return !field->results().empty();
        const auto& frame = ride.frame();
        // US 43e000 / EU 43dff0 stage the judged row without testing the split.
        if (tricks) return frame.score.has_value();
        // B/E 426645, 424a10: the host sees the posted row after the
        // wait, independently of the raw timer's validation at the line.
        if (options.time_qualifier) return frame.crossed_finish();
        if (options.time_attack && frame.phase == RacePhase::missed_checkpoint)
            return eligible_race_time(ride.posted_times());
        return frame.phase == RacePhase::finished;
    };
    const auto ride_controls = [&](RideActions& keys, bool& return_to_track) {
        // The crossing freezes frame.tick, but raw axes and Return to Track
        // still affect the rider and shared draws until the judge runs.
        if (judged_draw && judged_draw->legacy_time && ride.frame().crossed_finish()) {
            // v31 stopped polling at the split and projected neutral input.
            keys = {};
            return_to_track = false;
            return;
        }
        const auto tick = ride.scene_tick();
        if (recorded_inputs) return_to_track = false;
        script.apply(tick, keys, return_to_track);
        if (recorder) recorder->record(tick, keys, return_to_track);
    };
    const auto publish_result = [&] {
        // B/E 426ef8: the replay shows this event's judge, not the record book.
        if (judged) {
            // Both host tables dispatch the rival judge after the same finish wait.
            if (accelerated) competition->project_runout(ride_controls);
            judged->session.seed = competition->random_state();
            const auto& frame = ride.frame();
            if (qualifying_time) {
                const float post = time_attack_seconds(frame.elapsed);
                judged->judge(game, {.seconds = competition->posted_split(), .finished = true, .finish_seconds = post});
                // The saved retry point ends at judgment. The open Club
                // continues the same random stream through replay snowfall.
                judged->time_observer = competition->observer_history();
                if (club_stage) competition->finish_judging(judged->session.seed);
            } else {
                const auto& score = frame.score.value();
                judged->judge(game, {.score = score.total, .finished = true, .components = score.components});
            }
            if (hud) hud->capture_judged(*judged);
            if (options.time_qualifier) return;
        }
        // B 426e19: rank against the book actually merged at the finish,
        // not a possibly older copy used for the launch target.
        if (!options.record_book.empty()) {
            entry = book->finish(ride, display_name, options.weather, options.keep_ghost, field ? &*field : nullptr);
            if (options.time_attack && entry->contains("place"))
                placement = TimeAttackPlacement{entry->at("place").get<unsigned>(), entry->at("replay_slot").get<unsigned>()};
            offer_ghost = ask_for_ghost && placement && placement->replay_eligible();
        } else if (options.time_attack && eligible_race_time(ride.posted_times())) {
            placement = time_attack_placement(scores, ride.frame().elapsed);
        }
    };
    const auto runout_pending = [&] {
        // B/E 426645 latches the completed rider's name even on a missed
        // gate. A namesake may start the delay before the player finishes.
        if (!automatic_replay) return false;
        if (field) return field->finish_pending();
        const auto& frame = ride.frame();
        return frame.crossed_finish() && (options.record_replay.empty() || frame.phase == RacePhase::finished);
    };
    FinishRunout runout;
    // A ride tape ends with the riders: it contains no spectator controls.
    // Keep its original last live Paint, including when recording a new tape.
    auto* review_field = field && automatic_replay && !recorded_inputs && !recorder ? &*field : nullptr;
    const auto step_field = [&](RideActions keys) {
        // B/E 4266b2 switches modes before this cycle's Paint.
        const bool transition = review_field && runout.replay_due();
        field->step_live(keys, recover, observe_rival, transition ? std::nullopt : std::optional{1u});
    };
    const auto step = [&](RideActions keys, LiveAudio* sound = nullptr, RideAnnouncer* speaker = nullptr) {
        if (ride.frame().terminal()) return;
        ride_controls(keys, recover);
        if (sound) sound->observe(*chase);
        // The original scene cycle visits the speaker before the rider groups.
        if (speaker) speaker->update();
        if (competition) competition->step(keys, recover);
        else if (!field) ride.step(keys, recover);
        else if (accelerated) field->step(keys, recover, observe_rival);
        else step_field(keys);
        // G 10085689/96 runs for a missed split too, before the finish tick is sampled.
        if (route_recorder && ride.frame().crossed_finish() && route_recorder->finish()) {
            const auto points = route_recorder->points();
            append_ai_route(*options.ai_route_project, route_key, points);
            saved_route_points = points.size();
        }
        step_snow();
        observe_ghosts();
        if (practice && accelerated && ride.frame().crossed_finish()) competition->project_runout(ride_controls);
        if (!rank_after_runout && result_ready()) publish_result();
        recover = false;
        // The crossing is still a live movement tick. Keep the board loops
        // and impact tails until the automatic replay replaces the rider.
        if (sound) sound->step(runout_pending());
        if (chase) chase->follow(ride);
        pose_dirty = true;
    };
    const auto local_vibration = [&](Gamepad* output) {
        if (!output) return;
        if (ride.frame().terminal() ||
            (players && (players->finished() || players->disconnected(network->lobby().local_lane)))) {
            output->clear_vibration();
            return;
        }
        if (ride.frame().released) {
            const auto signal = ride.vibration();
            output->submit_vibration(signal.amplitude, signal.frequency);
        }
    };
    // A requested sample reconstructs the same sequence as a one-paint-per-
    // tick preview. Real play instead flushes once after the admitted batch.
    const auto present_sample = [&] {
        if (board_snow) board_snow->present();
        if (field) {
            for (auto& effects : rival_effects)
                if (effects.snow) effects.snow->present();
        }
    };
    // Poll control traffic through racing() independently of this tick budget.
    // Preserve already submitted inputs and record only complete host frames.
    const auto pump_network = [&](int budget, const auto& controls, LiveAudio* sound, Gamepad* output) {
        int advanced = 0;
        std::optional<RideActions> keys;
        const unsigned local_lane = network->lobby().local_lane;
        while (started && advanced < budget && !players->finished() && !network->paused()) {
            while (network->can_submit()) {
                RiderInput input{};
                if (!players->disconnected(local_lane)) {
                    // A full queue must not consume relative motion or a jump edge.
                    if (!keys) keys = controls();
                    input = {*keys, recover};
                    script.apply(network->next_input(), input.keys, input.recover);
                    // G 10084a11 still polls raw axes during the automatic
                    // turn. Apply the turn on the committed tick, not here.
                    if (ride.frame().terminal()) input.recover = false;
                }
                network->submit(input);
                recover = false;
            }
            const auto tick = network->advance();
            if (!tick) break;
            const auto& local = tick->inputs[local_lane];
            if (recorder) recorder->record(tick->tick, local.keys, local.recover);
            const bool moving = !(tick->disconnected & (1u << local_lane));
            if (sound) sound->observe(*chase, false, tick->disconnected);
            players->step(*tick);
            local_vibration(output);
            if (moving) step_snow();
            if (chase) {
                const RecoveryView observer{chase->pose.eye, chase->pose.forward, chase->cone_depth};
                for (unsigned lane = players->size(); lane-- > 0;) {
                    if (lane == local_lane || players->disconnected(lane)) continue;
                    auto& effects = rival_effects[lane];
                    // G 10082d0c..10082eb5: missing timestamps preserve
                    // the latch. Snow sees the old cone; the model sees the new one.
                    const auto& remote = players->observe_presentation(lane, observer);
                    const bool visible = remote.visible_for_presentation();
                    if (effects.snow) {
                        effects.snow->step_remote(remote, effects.visible, *remote_rigs[lane]);
                        effects.step_coat(ride.terrain(), presentation->snow_cover, presentation->snow_rate);
                        if (accelerated && remote.has_sample()) effects.snow->present();
                    }
                    // An edge may be followed by a reset before the next paint.
                    if (visible != effects.visible) effects.shadow.observe_remote_visibility(visible);
                    effects.visible = visible;
                }
            }
            if (sound) sound->step();
            if (moving && chase) chase->follow(ride);
            if (accelerated && chase) present_sample();
            pose_dirty = true;
            ++advanced;
            // Only committed frames belong in the trace. The submission
            // queue can contain future inputs when a pause or quit arrives.
            const bool checkpoint = players->tick() % NetworkSession::check_interval == 0;
            if (network_trace || players->finished() || checkpoint) {
                const auto checksum = players->checksum();
                if (network_trace) network_trace->record(*tick, checksum);
                if (players->finished()) network->finish(checksum);
                else if (checkpoint) network->check(checksum);
            }
        }
        if (players->finished() && !confirmed && network->confirmed()) {
            confirmed = true;
            if (network_trace) network_trace->finish();
        }
        return advanced;
    };
    const auto advance_to_sample = [&] {
        if (network && accelerated) {
            load_network();
            while (!confirmed) {
                if (!players->finished()) started = network->racing();
                if (!pump_network(SimulationClock::dispatch_limit, [] { return RideActions{}; }, nullptr, nullptr))
                    SDL_Delay(1);
            }
        }
        while (!network && ride.frame().tick < unsigned(options.sample) && !ride.frame().terminal()) {
            step({});
            if (chase) present_sample();
        }
    };
    const auto close_competition = [&] {
        if (!competition) return;
        if (qualifying_time && judged->event.order.empty())
            judged->time_observer = competition->observer_history();
        // Retire, Quit and Skip can leave before the normal judging dispatch.
        if (judged && judged->event.order.empty()) judged->session.seed = competition->random_state();
        if (recorder) recorder->finish(competition->runout_ticks());
    };
    if (!chase) {
        advance_to_sample();
        close_competition();
        if (club_stage && competition) club_stage->capture(ride, *competition);
        auto report = finish();
        append_results(report);
        return report;
    }
    auto& camera = *chase;

    const char* title = options.time_attack ? "Boarder Zone — Time trial" : "Boarder Zone — Solo race";
    if (field) title = arcade ? "Boarder Zone — Arcade" : "Boarder Zone — Championship";
    if (network) title = "Boarder Zone — Network Race";
    if (options.time_qualifier) title = "Boarder Zone — Time qualification";
    if (mode == CourseMode::Practice) title = "Boarder Zone — Practice";
    if (mode == CourseMode::BigAir) title = "Boarder Zone — Big Air";
    if (mode == CourseMode::Halfpipe) title = "Boarder Zone — Halfpipe";
    const auto& appearance = course_appearance.emplace(game, options, true);
    auto& view = presentation.emplace(options, appearance, title);
    view.cone_depth = camera.cone_depth;
    // Display shuts down SDL, so all streams must die before the view.
    std::optional<RideAnnouncer> local_announcer;
    RideAnnouncer* announcer = competition ? competition->announcer() : nullptr;
    std::optional<RideMusic> music;
    std::optional<RideMenu> menu;
    const auto prefix = menu_prefix(options.career_event, mode, network != nullptr);
    const bool restartable = prefix == "ARCADE" || prefix == "PRACTISE";
    std::optional<RiderModel> guide_model;
    struct RivalModel {
        LiveRide& ride;
        RiderModel model;
        // Drawing a received clip must never replace the live rig's skeleton.
        std::optional<PoseSampler> remote_rig;
        bool prepared = false;

        unsigned lane;
        RivalModel(LiveRide& other, const CourseSource& source, const CourseScene& scene, unsigned slot,
                   RiderLightOverride light_override)
            : ride(other), model(source, scene, other.sampler(), other.board_config(), false, light_override), lane(slot) {}
    };
    std::array<std::optional<RivalModel>, max_race_players - 1> rivals;
    int rival_count = 0;
    std::array<std::optional<RiderModel>, ghost_colors.size()> ghosts;
    // Timed opponents use their recorded boards, not the player rig. The
    // Guide isn't a timed opponent. Bind before preseek to track cone history.
    const bool spatial_audio = !view.frame_limit &&
        QSettings("boarderzone-native", "viewer").value(spatial_audio_key, true).toBool();
    std::vector<TimedSoundSource> timed_sources;
    std::optional<LiveAudio> audio;
    const auto bind_timed_sources = [&] {
        if (!spatial_audio || !options.time_attack) return;
        timed_sources.reserve(trials.size());
        for (std::size_t i = 0; i < trials.size(); ++i)
            timed_sources.push_back(trials[i].sound_source(ghosts[i]->recorded_sampler(), ghost_trails[i]));
    };
    std::array<std::optional<RiderEffects>, max_race_players> review_effects;
    std::optional<ResultReview> playback;
    // The scene count includes live runout, not the replay's variable-rate
    // cursor. A rewind changes that cursor without undoing observer calls.
    const auto current_sound_phase = [&] {
        const auto live = field ? field->sound_phase() : sound_phase + std::uint64_t(ride.scene_tick());
        return unsigned((live + (playback ? playback->dispatches : 0)) % RideAudioClock::calls_per_dispatch);
    };
    const bool record_review = !network && !accelerated;
    if (record_review) ride.enable_review();
    const bool original_pace_tracks = appearance.tracks == BoardTracks::original;
    const auto needs_pace_models = [&] {
        return (guide && !guide_model) || (!trials.empty() && !ghosts[trials.size() - 1]);
    };
    const glm::vec4 guide_tint(1, 1, 1, .6f);
    const auto add_pace_models = [&](const CourseSource& source) {
        // G 1007ae41..56 gives numbered ghosts roster entry and board zero.
        const auto roster = read_settings(game.require("data/characters/player_types.txt"));
        const auto board = first_board_config(game);
        if (guide && !guide_model) {
            auto& model = guide_model.emplace(source, view.scene, guide_character(game, roster), board,
                                              std::move(guide->poses), guide_tint);
            if (original_pace_tracks)
                guide_trails.emplace(source, view.scene, model.recorded_sampler(), model.board_half_extent());
        }
        if (!trials.empty() && !ghosts[trials.size() - 1]) {
            const auto player = text(block(roster, "player"), "player_config_file");
            for (std::size_t i = 0; i < trials.size(); ++i) {
                if (ghosts[i]) continue;
                auto& model = ghosts[i].emplace(source, view.scene, player, board,
                                                std::move(trials[i].poses), trials[i].tint(trials.size()));
                if (original_pace_tracks)
                    ghost_trails[i].emplace(source, view.scene, model.recorded_sampler(), model.board_half_extent());
            }
        }
    };
    view.load(game, ride.terrain(), directory, config, [&](const CourseSource& source, const CourseQuality& quality) {
        // G 1007a697 and 10083977: local Goofy rotates the loaded deck.
        // Network local (10094376) and remote (10085b53) both start unturned.
        rider.emplace(source, view.scene, ride.sampler(), ride.board_config(), options.goofy && !network);
        local_effects.load(source, view.scene, *rider, ride, quality.player_shadow,
                           appearance.tracks, appearance.powder, options.wind, true, PowderPlume::Detail::rider);
        if (view.scene.crystals && appearance.powder) {
            trees.emplace().load(source, view.scene, options.wind);
            if (auto* plume = board_snow->powder_plume()) {
                cloud.emplace().load(*plume, options.wind, options.quality.fine_powder, *view.display.renderer);
                view.cloud = &*cloud;
            }
        }
        if (field) {
            // G 10092d81: only computer riders latch the AI lighting switch.
            const auto light_override = quality.ai_lit ? RiderLightOverride::none : RiderLightOverride::one_time;
            for (std::size_t i = 0; i < field->size(); ++i) {
                if (!field->active(i)) continue;
                auto& cpu = field->rider(i);
                if (&cpu != &ride) rivals.at(rival_count++).emplace(cpu, source, view.scene, i, light_override);
            }
        } else if (players) {
            const auto& lobby = network->lobby();
            // G 10086998 prepends each actor to the paint list. Lanes remain
            // stable across disconnects and are not finishing positions.
            for (unsigned lane = players->size(); lane-- > 0;) {
                if (lane == lobby.local_lane) continue;
                auto& rival = rivals.at(rival_count++).emplace(players->rider(lane), source, view.scene,
                                                               lane, RiderLightOverride::none);
                remote_rigs[lane] =
                    &rival.remote_rig.emplace(game, rival.ride.sampler().player_config(), ReplayAnimation{});
            }
        }
        // G 10092d91..10092dc1: remote humans also keep the player's effects.
        const auto rival_tracks = field && !quality.ai_trail && appearance.tracks == BoardTracks::original
                                ? BoardTracks::off : appearance.tracks;
        const bool rival_powder = appearance.powder && (!field || quality.ai_particles);
        const bool rival_shadow = quality.player_shadow && (!field || quality.ai_shadow);
        for (int i = 0; i < rival_count; ++i) {
            const auto& other = *rivals[i];
            auto& effects = rival_effects[other.lane];
            // Both original CPU constructors remove hand/body emitters (100887e0).
            effects.load(source, view.scene, other.model, other.ride, rival_shadow,
                         rival_tracks, rival_powder, options.wind, !field);
            if (record_review) {
                other.ride.enable_review();
                // Clones use the player's shadow and spray, but retain the
                // source CPU's board-only marks. Reuse identical emitters.
                if (quality.player_shadow != rival_shadow || appearance.powder != rival_powder)
                    review_effects[other.lane].emplace().load(source, view.scene, other.model, other.ride,
                        quality.player_shadow, rival_tracks, appearance.powder, options.wind, false);
            }
        }
        if (field) {
            // US 10129ed0 / EU 10129e30 decide visibility before movement.
            // The callback sees that decision and the completed movement,
            // which may have reopened only the shadow gate during recovery.
            observe_rival = [&](std::size_t lane, const LiveRide& other, bool visible) {
                auto& effects = rival_effects[lane];
                effects.visible = visible;
                effects.shadow.observe_rival_visibility(visible, other.recovery_count());
                if (!effects.snow) return;
                effects.snow->step(field->rider(lane), visible);
                effects.step_coat(other.terrain(), view.snow_cover, view.snow_rate);
            };
        }
        if (original_pace_tracks && (guide || options.menu_guide || !trials.empty() || menu_ghosts.value_or(0)))
            ghost_cover = source.cover;
        if (needs_pace_models()) add_pace_models(source);
        if (options.hud) {
            const auto clock_mode = [&] {
                if (network) return HudTimeMode::network;
                if (options.time_qualifier) return HudTimeMode::first_checkpoint;
                // B 41dc94 / 437141: both career practice modes use timed labels.
                if (options.career_event == ViewOptions::CareerEvent::practice) return HudTimeMode::training;
                if (tricks) return options.career_event == ViewOptions::CareerEvent::qualification
                                   ? HudTimeMode::timed_tricks : HudTimeMode::tricks;
                if (mode == CourseMode::Practice) return HudTimeMode::practice;
                if (field) return HudTimeMode::field;
                return options.time_attack ? HudTimeMode::time_attack : HudTimeMode::solo;
            }();
            const bool show_records = !judged && clock_mode != HudTimeMode::solo && clock_mode != HudTimeMode::network &&
                                      clock_mode != HudTimeMode::practice;
            if (show_records && !book) book.emplace(game, config, options.record_book);
            hud.emplace(source, display_name.empty() ? std::string_view("Player") : display_name,
                        field ? &*field : nullptr, show_records ? &*book : nullptr, clock_mode, judged);
        }
        if (!view.frame_limit) {
            // G 100dae78: even Practice picks its list from the weather's level flags.
            const auto* vars = find_setting(source.level, "Variable");
            const bool pipe = ride.uses_halfpipe() || (vars && number(vars->children, "stadion", 0));
            music.emplace(game, pipe, music_gain(), music_counters(directory + options.weather),
                          std::move(championship_music));
            if (const auto* speaker = find_setting(source.level, "Speaker"); speaker && tricks && !competition) {
                const float gain = voices_gain();
                if (gain > 0) try {
                    announcer = &local_announcer.emplace(game, text(speaker->children, "phrase_file"),
                        text(speaker->children, "speaker_sample_dir"), resource_key(options.player),
                        trick_discipline(mode == CourseMode::BigAir, directory), gain, ride.speech_seed());
                } catch (const std::runtime_error& error) {
                    std::cerr << "Announcer unavailable: " << error.what() << '\n';
                }
            }
            menu.emplace(source, prefix, restartable, music->can_change(), ask_for_ghost);
        }
    }, &ride.material_map(), nullptr, ride.placement_seed());
    bind_timed_sources();
    advance_to_sample();
    if (competition && announcer && !view.frame_limit) announcer->enable_playback(voices_gain());
    if (local_announcer && !ride.frame().tick) {
        using enum RideAnnouncer::Introduction;
        const bool rider_only_intro = options.career_event == ViewOptions::CareerEvent::practice ||
                                      options.career_event == ViewOptions::CareerEvent::qualification;
        announcer->introduce(rider_only_intro ? rider_only : event_and_rider);
    }

    SimulationClock clock;
    // G 1013feb5/10140569: outer course cycles since the last paint, not
    // committed rider ticks. A preseek positions scenery before the first
    // picture, without making the freshly opened flake box fall for an entire run.
    unsigned preseek = players ? players->tick() : ride.scene_tick();
    unsigned pending_cycles = 0;
    bool paused = !network && options.paused, quit = false, replay_results = false, replay_captions = false;
    bool shared_pause = false, pause_vote = false;
    bool review_unavailable = false;
    const auto running_out = [&] {
        return !playback && !offer_ghost && !review_unavailable && runout_pending();
    };
    if (!view.frame_limit) {
        try {
            audio.emplace(game, config, ride, options.player, field ? &*field : nullptr, players ? &*players : nullptr,
                          effects_gain(), voices_gain(), spatial_audio, nullptr, timed_sources);
            if (!network) audio->set_sound_phase(current_sound_phase());
            if (paused) audio->sound.pause(true);
        } catch (const std::runtime_error& error) {
            audio.reset();
            std::cerr << "Rider audio unavailable: " << error.what() << '\n';
        }
    }
    // Re-probe menu choices on every restart, even if no ghost could be
    // loaded before. Promotion shifts the in-race choice, not the menu.
    const auto refresh_ghosts = [&](std::optional<unsigned> inserted) {
        if (menu_ghosts) {
            if (inserted)
                *menu_ghosts = shifted_ghost_selection(*menu_ghosts, *inserted, read_course_defaults(game).lock_ghosts);
            trials.clear();
            load_menu_ghosts();
        } else {
            if (!inserted || trials.empty() || !trials.front().numbered) return;
            const bool locked = read_course_defaults(game).lock_ghosts;
            std::size_t count = 0;
            for (const auto& trial : trials) {
                const auto slot = shifted_ghost_slot(trial.slot, *inserted, locked);
                if (!slot) continue;
                auto& next = trials[count];
                next = TimeTrial(book->ghost(game, *slot), false, *slot, numbered_replay_key(*slot), true);
                clocks[count] = {*slot, next.timing(ride)};
                ++count;
            }
            trials.erase(trials.begin() + count, trials.end());
        }
        for (std::size_t i = 0; i < trials.size() && ghosts[i]; ++i) {
            auto& model = *ghosts[i];
            model.replace_ghost(game, std::move(trials[i].poses), trials[i].tint(trials.size()));
            if (ghost_trails[i]) ghost_trails[i]->replace(model.recorded_sampler());
        }
        for (std::size_t i = trials.size(); i < ghosts.size(); ++i) {
            ghost_trails[i].reset();
            ghosts[i].reset();
        }
    };
    const auto refresh_pace_riders = [&](std::optional<unsigned> inserted) {
        refresh_ghosts(inserted);
        if (options.menu_guide) {
            load_menu_guide();
            if (!guide) {
                guide_trails.reset();
                guide_model.reset();
            } else if (guide_model) {
                guide_model->replace_ghost(game, std::move(guide->poses), guide_tint);
                if (guide_trails) guide_trails->replace(guide_model->recorded_sampler());
            }
        }
        if (!needs_pace_models()) return;
        auto level = read_settings(game.require(directory + options.weather + "/level_data.txt"));
        const CourseSource source{game, ride.terrain(), directory, config, options.weather, std::move(level),
                                  *view.textures, *view.display.renderer};
        add_pace_models(source);
    };

    auto* input_window = view.display.input_window();
    RideMouse mouse(input_window);
    RideKeyboard keyboard;
    ReviewArrows result_arrows;
    ReviewHandoff handoff;
    ReviewControls::PhysicalKeys live_observer_keys;
    AutomaticRideInput automatic_input;
    std::optional<Gamepad> gamepad;
    if (!view.frame_limit) gamepad.emplace();
    // Both hosts reset the input device at launch/restart (425041) and
    // on the transition into replay (4265e3), not on each replay loop.
    bool reset_feedback = true;
    const auto clear_controls = [&] {
        gamepad->set_ride_sampling(false);
        gamepad->clear_vibration();
        mouse.capture(false);
        keyboard.reset();
        automatic_input = {};
        paused = false;
        recover = false;
        pose_dirty = true;
    };
    auto* retained_ride = club_stage && competition ? &*competition : nullptr;
    const auto start_review = [&] {
        clear_controls();
        if (playback) {
            playback->rewind();
            playback->controls.clear();
            result_arrows.clear();
            // B/E 408b63 starts replay mode again, unlike an actor wrapping
            // during movement. No rider velocity or clock tick is admitted.
            camera.start_review(playback->target(), ride.sampler());
            if (retained_ride) retained_ride->begin_club_review();
            if (review_field) review_field->review_camera().start_review(playback->target(), ride.sampler());
            return;
        }
        if (!completed) completed = finish();
        const auto length = ride.review().path.points.size();
        if (!length || std::any_of(rivals.begin(), rivals.begin() + rival_count, [&](const auto& rival) {
                return rival->ride.review().path.points.size() != length;
            })) {
            review_unavailable = true;
            return;
        }
        if (view.interaction) view.interaction->invalidate();
        if (view.cloud) view.cloud->reset();
        auto& review = playback.emplace();
        if (keyboard.original_timing()) review.controls.use_physical_keyboard(live_observer_keys);
        reset_feedback = true;
        review.add(ride, *rider, local_effects, field ? field->human_lane() : 0);
        for (int i = 0; i < rival_count; ++i) {
            auto& other = *rivals[i];
            auto& extra = review_effects[other.lane];
            review.add(other.ride, other.model, extra ? *extra : rival_effects[other.lane], other.lane);
        }
        if (guide) review.retained[review.retained_count++].emplace(*guide, guide_trails);
        for (auto i = trials.size(); i-- > 0;)
            review.retained[review.retained_count++].emplace(trials[i], ghost_trails[i]);
        replay_results = replay_captions = true;
        if (retained_ride) {
            camera.reset_observer(retained_ride->observer_history());
            retained_ride->begin_club_review();
            // The terminal live cycle owes its Paint to the reset observer,
            // after classification, before any spectator movement.
            retained_ride->paint_club_review(1, 1.f);
        } else if (review_field) {
            auto& observer = review_field->review_camera();
            // G 100115e0 clears the eye but leaves the published basis in
            // place until the first replay dispatch, not the camera preview.
            review_field->paint_review_snow(glm::vec3(0), observer.pose.forward, 1, 1.f);
            observer.start_review(review.target(), ride.sampler());
        }
        camera.start_review(review.target(), ride.sampler());
        if (audio) audio->begin_review(camera, review.sources());
    };
    const auto retry = [&] {
        clear_controls();
        result_arrows.clear();
        handoff.clear();
        reset_feedback = true;
        if (announcer) announcer->stop();
        const auto review_dispatches = playback ? playback->dispatches : 0;
        if (!field) sound_phase = current_sound_phase();
        playback.reset();
        runout = {};
        review_unavailable = replay_results = replay_captions = false;
        if (hud) hud->clear_results();
        completed.reset();
        field_crossing.reset();
        std::optional<unsigned> promoted_slot;
        if (entry && options.time_attack) {
            if (entry->contains("slot")) promoted_slot = entry->at("slot").get<unsigned>();
            scores = book->clocks();
            record = time_attack_target(scores);
            ride.set_time_attack_target(record.back());
        }
        entry.reset();
        placement.reset();
        script.reset();
        if (route_recorder && !saved_route_points) *route_recorder = RouteRecorder{};
        if (field) {
            // Only a live retry retains the old flakes. A new recording
            // discards the abandoned prefix, so its box must be reproducible.
            if (!options.ride_script.empty()) field->restart(field->draw());
            else if (recorder) field->restart();
            else field->restart_after_review(review_dispatches);
        } else if (practice && (recorded_inputs || recorder)) {
            // The recorder discards the abandoned prefix. Reconstruct the
            // launch in its header, not the weather left at the restart key.
            ride.restart();
            sound_phase = judged_draw->sound_phase;
            auto snow = SnowField::race_weather(game, config, options.weather, ride.terrain());
            auto seed = judged_draw->load_seed;
            if (snow) snow->fill_origin(seed);
            competition.emplace(game, ride, config, options.player, std::move(snow), sound_phase,
                                judged_draw->runout_ticks);
        } else if (practice) competition->restart_practice(game, options.player, sound_phase);
        else ride.restart();
        if (recorder) recorder->reset(record_race_draw ? std::optional{field->draw()} : std::nullopt);
        if (board_snow) board_snow->reset();
        local_effects.coat.reset();
        if (trees) trees->reset();
        if (view.cloud) view.cloud->reset();
        tree_particles = 0;
        board_coat.reset();
        review_coat.reset();
        if (view.interaction) view.interaction->invalidate();
        view.ground_visibility.reset();
        if (audio) audio->detach_ghosts();
        timed_sources.clear();
        refresh_pace_riders(promoted_slot);
        if (guide) guide->restart(false);
        if (guide_trails) guide_trails->restart(false);
        for (std::size_t i = 0; i < trials.size(); ++i) {
            trials[i].restart(false);
            if (ghost_trails[i]) ghost_trails[i]->restart(false);
        }
        if (audio) {
            bind_timed_sources();
            audio->reset(timed_sources);
            audio->set_sound_phase(current_sound_phase());
        }
        for (auto& effects : rival_effects) {
            effects.visible = true;
            effects.shadow.observe_rival_visibility(true, 0);
            if (effects.snow) effects.snow->reset();
            effects.coat.reset();
        }
        if (field) camera.reset(ride, field->draw().observer);
        else if (practice) camera.reset(ride, competition->observer_history());
        else camera.reset(ride);
        clock = {};
    };
    const auto can_restart = [&] {
        return restartable && !(completed && (!options.record_ride.empty() || !options.record_replay.empty()));
    };
    const auto device = view.frame_limit || !options.ride_script.empty() ? ControlDevice::keyboard : selected_control_device(game);
    const auto restart_shortcut = [&] {
        // Unlike a menu click, holding the primary across a live reset
        // should charge Jump again when mouse capture resumes.
        if (!playback && !paused && device == ControlDevice::mouse) mouse.restart();
        retry();
        if (audio) audio->sound.pause(false);
    };
    const auto menu_state = [&] {
        return RideMenuState{.replaying = playback.has_value(), .terminal = ride.frame().terminal(),
                             .running_out = running_out()};
    };
    const auto accepting_ride_controls = [&] {
        // B/E 408f90 still targets the live rider during runout.
        return !playback && (!ride.frame().terminal() || running_out());
    };
    const auto live_view = [&](SDL_Keycode shortcut) {
        if (shortcut != SDLK_C && camera.shot) return;
        const auto next = shortcut == SDLK_C
            ? (camera.selected + 1) % (camera.cameras.size() + camera.head.has_value())
            : camera.step_view(shortcut == SDLK_F1);
        if (next == camera.selected) return;
        camera.change_view(next);
        if (retained_ride) retained_ride->select_club_view(next);
        if (!camera.shot) {
            camera.refresh(ride);
            pose_dirty = true;
        }
    };
    const auto vote_for_menu = [&] {
        // The finish page can still vote while riders elsewhere are racing.
        if (!network || !started || players->finished()) return;
        const bool visible = menu->command_visible();
        if (visible != pause_vote) {
            network->request_pause(visible);
            pause_vote = visible;
        }
    };
    std::string menu_action;
    const auto handle_choice = [&](std::string_view action) {
        if (action.empty()) return;
        if (offer_ghost) {
            if (action == "ID_YES") book->keep_replay(ride, *entry);
            offer_ghost = false;
            start_review();
            clock = {};
            return;
        }
        if (action == "ID_IN_GAME_NEXT_MUSIC" || action == "ID_IN_GAME_PREV_MUSIC") {
            music->change(action == "ID_IN_GAME_NEXT_MUSIC" ? 1 : -1);
            return;
        }
        if (action == "ID_IN_GAME_RESTART") retry();
        else if (action == "ID_IN_GAME_RETURN_PLAYER_TO_TRACK") recover = accepting_ride_controls();
        else if (action == "ID_CONTINUE") {
            if (!network && !review_unavailable && menu_state().continue_starts_replay()) {
                start_review();
                clock = {};
            }
        } else {
            // Explicitly ending a live race is different from closing the
            // window. Don't publish a record or advance a replay twice.
            if (race && !completed && field->results().empty()) {
                if (action == "ID_IN_GAME_RETIRE_RACE") field->end_round(RaceField::End::scored);
                if (action == "ID_QUIT_CHAMPIONSHIP") field->end_round(RaceField::End::quit);
            }
            menu_action = action;
            quit = true;
        }
        if (!network) {
            paused = false;
            if (audio) audio->sound.pause(false);
        }
    };
    if (gamepad) gamepad->set_raw_navigation(options.ride_script.empty()
        ? device == ControlDevice::joystick : raw_navigation_selected(game));
    // Unmapped hardware may be pedals or a throttle. Only the explicit
    // Joystick choice should claim it without an SDL gamepad mapping.
    const auto use_pad = [&] {
        return device == ControlDevice::joystick || (device == ControlDevice::automatic && gamepad->mapped());
    };
    const auto prepare_input = [&] {
        const bool focused = !menu->visible() && MenuSurface::has_keyboard_focus(input_window);
        // Keep unplug fallback current without discarding timed keys in Auto.
        if (focused && device == ControlDevice::joystick && gamepad->connected()) keyboard.synchronize();
        return focused;
    };
    const auto sample_controls = [&](Uint64 deadline, bool focused) -> RideActions {
        // Network submissions sample now, not at a past local dispatch. They
        // can be sent ahead of movement or held while another peer catches up.
        if (device == ControlDevice::mouse) return network ? mouse.actions() : mouse.actions_at(deadline);
        if (menu->visible()) return {};
        std::optional<RideActions> pad;
        if (use_pad()) pad = network ? gamepad->actions(focused) : gamepad->actions_at(deadline, focused);
        if (device == ControlDevice::joystick && pad) return *pad;
        if (!focused) return {};
        const auto keys = keyboard.actions(deadline);
        return device == ControlDevice::automatic ? automatic_input.sample(keys, pad, gamepad->id()) : keys;
    };
    const auto network_controls = [&] {
        return sample_controls(SDL_GetTicksNS(), prepare_input());
    };
    const auto capture_mouse = [&] {
        if (device == ControlDevice::mouse)
            mouse.capture(!paused && !shared_pause && !playback && !menu->visible() &&
                          (!ride.frame().terminal() || running_out() || (players && !players->finished())) &&
                          MenuSurface::has_keyboard_focus(input_window));
    };
    std::array<RideMap::RemoteMarker, max_race_players> remote_map_markers{};
    int due = 0;
    const auto synchronize_pause = [&] {
        const bool hold = network->paused();
        if (hold == shared_pause) return false;
        shared_pause = hold;
        if (hold) gamepad->clear_vibration();
        due = 0;
        clock = {};
        if (!hold && MenuSurface::has_keyboard_focus(input_window)) keyboard.synchronize();
        else keyboard.reset();
        if (audio) audio->sound.pause_network(hold);
        // Deliberately keep any explicit recovery until a slot can accept it.
        return true;
    };
    FramePacer pacer(options.frame_limit_fps);
    Clock::time_point previous{};
    while (!quit) {
        const bool first_grid = !view.frame_limit && view.frames == 0;
        if (!view.frame_limit) {
            pacer.wait();
            view.display.pump_menu();
            music->update();
            if (audio) audio->sound.update_output();
            bool reset_time = paused || first_grid;
            SDL_Event event;
            while (!quit && SDL_PollEvent(&event)) {
                if (auto* host = MenuSurface::active(); host && !host->translate_input(event)) continue;
                if ((event.type == SDL_EVENT_WINDOW_FOCUS_LOST || event.type == SDL_EVENT_WINDOW_FOCUS_GAINED ||
                     event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) &&
                    event.window.windowID != SDL_GetWindowID(input_window)) continue;
                if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
                    quit = true;
                    break;
                }
                if (event.type == SDL_EVENT_KEYMAP_CHANGED) keyboard.resolve();
                if (playback && event.type == SDL_EVENT_GAMEPAD_REMOVED)
                    playback->controls.disconnect(event.gdevice.which);
                if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
                    if (playback) playback->controls.clear();
                    result_arrows.clear();
                    handoff.clear();
                    gamepad->clear_vibration();
                    mouse.capture(false);
                    keyboard.reset();
                    automatic_input = {};
                }
                if (event.type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
                    keyboard.synchronize();
                    result_arrows.synchronize();
                    if (playback && keyboard.original_timing())
                        playback->controls.resynchronize_physical(SDL_GetKeyboardState(nullptr));
                }
                if (!network && device == ControlDevice::mouse) mouse.enqueue(event);
                if (event.type == SDL_EVENT_KEY_DOWN && event.key.repeat) continue;
                if ((event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) &&
                    !paused && !shared_pause && !menu->visible()) {
                    if (!network && hud) result_arrows.physical_key(event.key);
                    if (device != ControlDevice::mouse && !playback) keyboard.enqueue(event.key);
                }
                using Screen = Gamepad::Screen;
                const auto screen = menu->visible() ? Screen::menu :
                                    playback ? Screen::replay : accepting_ride_controls() ? Screen::ride : Screen::finish;
                const auto command = gamepad->navigation(event, screen);
                const SDL_JoystickID source_pad = command != SDLK_UNKNOWN ? gamepad->id() : 0;
                if (command != SDLK_UNKNOWN) {
                    if (!MenuSurface::has_keyboard_focus(input_window)) continue;
                    const auto timestamp = event.common.timestamp;
                    event = {};
                    event.type = SDL_EVENT_KEY_DOWN;
                    event.key.timestamp = timestamp;
                    event.key.key = command;
                }
                if (menu->visible()) {
                    if (mouse.stale_menu_button(event)) continue;
                    glm::ivec2 drawable_size(view.width, view.height);
                    auto window_size = drawable_size;
                    if (event.type == SDL_EVENT_MOUSE_MOTION || event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
                        event.type == SDL_EVENT_MOUSE_BUTTON_UP) {
                        // Resizes and scale changes can arrive before the next painted frame.
                        if (!SDL_GetWindowSize(input_window, &window_size.x, &window_size.y) ||
                            !SDL_GetWindowSizeInPixels(view.display.window(), &drawable_size.x, &drawable_size.y))
                            throw std::runtime_error(SDL_GetError());
                        if (!window_size.x || !window_size.y || !drawable_size.x || !drawable_size.y) continue;
                    }
                    const auto choice = menu->input(event, window_size, drawable_size);
                    if (!choice.empty()) {
                        // Holding Control to accept Continue must not also
                        // charge a jump, even if a pad is steering in Auto.
                        if (event.type == SDL_EVENT_KEY_DOWN && command == SDLK_UNKNOWN)
                            keyboard.consume(event.key.scancode);
                        keyboard.synchronize();
                        result_arrows.synchronize();
                        if (playback && keyboard.original_timing())
                            playback->controls.resynchronize_physical(SDL_GetKeyboardState(nullptr));
                    }
                    handle_choice(choice);
                    if (network) vote_for_menu();
                    else reset_time = true;
                    continue;
                }
                if (playback && (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) &&
                    (event.key.key == SDLK_F1 || event.key.key == SDLK_F2 ||
                     event.key.key == SDLK_KP_PLUS || event.key.key == SDLK_KP_MINUS)) {
                    if (MenuSurface::has_keyboard_focus(input_window)) playback->controls.physical_key(event.key);
                    continue;
                }
                if (event.type != SDL_EVENT_KEY_DOWN && event.type != SDL_EVENT_KEY_UP) continue;
                // Review has its own camera and speed keys, but restarting
                // the ride must never steal an assigned riding or Menu key.
                const bool restart_key = event.key.key == SDLK_F5 || event.key.key == SDLK_R;
                const bool use_bindings = command == SDLK_UNKNOWN && (accepting_ride_controls() || restart_key);
                const auto shortcut = use_bindings ? keyboard.shortcut(event.key, device != ControlDevice::mouse)
                                                    : event.key.key;
                // A single SDL pump can straddle the automatic results switch.
                // Resolve the last live commands by deadline, then let replay
                // see the remaining physical keys, not live shortcut remaps.
                if (!network && use_bindings && running_out() &&
                    handoff.stage(event.key, event.key.down ? shortcut : SDLK_UNKNOWN)) continue;
                if (event.type != SDL_EVENT_KEY_DOWN) continue;
                switch (shortcut) {
                case SDLK_F3:
                    if (accepting_ride_controls()) recover = true;
                    break;
                case SDLK_ESCAPE:
                case SDLK_BACKSPACE:
                case SDLK_LCTRL:
                case SDLK_RCTRL:
                    // A controller press or custom Menu binding has no matching
                    // Escape/Backspace release. Don't latch the physical keys.
                    if (source_pad || shortcut != event.key.key) menu->open(menu_state(), can_restart());
                    else if (!menu->open_for_shortcut(shortcut, menu_state(), can_restart())) break;
                    handoff.clear();
                    if (playback) playback->controls.clear();
                    gamepad->set_ride_sampling(false);
                    gamepad->clear_vibration();
                    mouse.capture(false);
                    // The original menu suspends ride updates, not the
                    // mixer. Leave existing voices and wind running. An
                    // explicit Space pause still holds the audio device.
                    if (!network) paused = true;
                    else vote_for_menu();
                    break;
                case SDLK_RETURN:
                    if (network || review_unavailable || (!playback && !ride.frame().terminal()) || running_out()) break;
                    start_review();
                    clock = {};
                    if (audio) audio->sound.pause(false);
                    reset_time = true;
                    break;
                case SDLK_MINUS: case SDLK_PLUS: case SDLK_EQUALS:
                    if (playback) playback->controls.enqueue(event.key, source_pad);
                    break;
                case SDLK_SPACE:
                    if (network) break;
                    if (playback) {
                        replay_results = !replay_results;
                        break;
                    }
                    if (running_out() || ride.frame().terminal()) break;
                    paused = !paused;
                    if (paused) {
                        gamepad->set_ride_sampling(false);
                        gamepad->clear_vibration();
                        mouse.capture(false);
                    }
                    keyboard.synchronize();
                    result_arrows.synchronize();
                    if (audio) audio->sound.pause(paused);
                    reset_time = true;
                    break;
                case SDLK_C:
                case SDLK_F1:
                case SDLK_F2: {
                    if (playback && shortcut == SDLK_C) {
                        if (!(event.key.mod & SDL_KMOD_CTRL)) playback->controls.enqueue(event.key, source_pad);
                        break;
                    }
                    live_view(shortcut);
                    break;
                }
                case SDLK_F5:
                case SDLK_R:
                    if (keyboard.original_timing() || !can_restart()) break;
                    restart_shortcut();
                    reset_time = true;
                    break;
                default: break;
                }
            }
            if (quit) break;
            // B/E 425bff..425c44: sample F5 after the message pump, not
            // once per movement tick. Restart clears the compensated
            // keyboard only, so holding F5 can restart successive frames.
            if (keyboard.original_timing() && !network && !menu->visible() && can_restart() &&
                MenuSurface::has_keyboard_focus(input_window) &&
                keyboard.physical_restart(SDL_GetKeyboardState(nullptr), device != ControlDevice::mouse)) {
                restart_shortcut();
                reset_time = true;
            }
            const bool was_running = started && !shared_pause;
            if (network && !first_grid) {
                if (!players->finished()) {
                    // Poll even before a tick comes due or while the clock is held.
                    started = network->racing();
                    vote_for_menu(); // also casts a vote for a page already open at RaceStart
                }
                synchronize_pause();
            }
            capture_mouse();
            gamepad->set_ride_sampling(!network && !paused && !playback && !menu->visible() && use_pad());
            auto* output = use_pad() &&
                           !paused && !shared_pause && !menu->visible() &&
                           MenuSurface::has_keyboard_focus(input_window) ? &*gamepad : nullptr;
            if (!output) gamepad->clear_vibration();
            else if (reset_feedback) output->reset_feedback();
            reset_feedback = false;
            // Let the finite reset pulse play, but never send a replayed rider's forces.
            if (playback) output = nullptr;
            if (announcer) announcer->pause(paused || shared_pause);
            const auto now = Clock::now();
            if (network && !first_grid) {
                // The network controller can stall or hold all movement
                // inside an admitted cycle. Only a local menu holds Paint time.
                const bool moving = was_running && started && !shared_pause && !players->finished();
                if (moving || (shared_pause && !menu->visible())) {
                    const auto batch = clock.advance(std::chrono::duration_cast<std::chrono::nanoseconds>(now - previous));
                    if (!menu->visible()) pending_cycles += batch.dispatches;
                    if (moving) due = std::min(due + batch.dispatches, SimulationClock::dispatch_limit);
                }
                due -= pump_network(due, network_controls, audio ? &*audio : nullptr, output);
                if (synchronize_pause()) capture_mouse();
            } else if (!paused && !reset_time) {
                const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(now - previous);
                const auto batch = clock.advance(elapsed);
                pending_cycles += batch.dispatches;
                if (batch.dispatches) {
                    const bool focused = !playback && prepare_input();
                    // B/E 425d17 counts visible menu cycles before movement.
                    // 426828 polls after it, even on the cycle opening results.
                    std::int64_t result_cycles = 0;
                    const bool has_focus = MenuSurface::has_keyboard_focus(input_window);
                    const bool arrows_focused = hud && has_focus;
                    // The original observer polls the physical keyboard, not
                    // the rider's time-compensated queue. SDL levels are
                    // unchanged until the next event pump, including on entry.
                    const auto* replay_keys = keyboard.original_timing() && has_focus
                        ? SDL_GetKeyboardState(nullptr) : nullptr;
                    const auto frame_time = SDL_GetTicksNS();
                    for (int i = 0; i < batch.dispatches; ++i) {
                        // 425d05 samples at the start of each tick. Use the
                        // uncapped age so a stall doesn't backdate fresh input.
                        const auto age = (batch.remainder + SimulationClock::tick * (batch.due_ticks - i)).count();
                        const auto deadline = frame_time - std::min<Uint64>(frame_time, age);
                        const auto arrows = result_arrows.poll(deadline);
                        const auto poll_results = [&] {
                            if (arrows_focused && replay_results) hud->poll_results(arrows.up, arrows.down);
                        };
                        if (playback) {
                            if (replay_results) ++result_cycles;
                            // Set_Replay_Mode keeps the level speaker. Finish its
                            // line at audio speed without replaying rider requests.
                            if (announcer) announcer->update();
                            if (replay_keys) playback->controls.sample_physical(replay_keys);
                            playback->step(camera, audio ? &*audio : nullptr, ghost_cover, deadline,
                                           retained_ride, review_field);
                            poll_results();
                            // B/E 4266e2: only a cycle that observes hidden
                            // results clears the initial replay messages.
                            if (!replay_results) replay_captions = false;
                            pose_dirty = true;
                            continue;
                        }
                        handoff.live(deadline, live_view);
                        auto keys = sample_controls(deadline, focused);
                        if (running_out() && ride.frame().crossed_finish()) {
                            if (competition) ride_controls(keys, recover);
                            // Preserve the human crossing. Field standings must still wait
                            // for the remaining real dispatches, even with no rivals left.
                            if (field) {
                                if (!field_crossing) field_crossing = ride.report();
                            } else if (!completed) completed = finish();
                            if (audio) audio->observe(camera, true);
                            if (local_announcer) local_announcer->update();
                            if (field) step_field(keys);
                            else if (competition) competition->step(keys, recover);
                            else ride.ride_out(keys, nullptr, record_ghost, recover);
                            recover = false;
                            step_snow();
                            observe_ghosts();
                            if (audio) audio->step(true);
                            camera.follow(ride);
                            pose_dirty = true;
                        } else {
                            if (ride.frame().terminal()) {
                                if (announcer) announcer->update();
                                break;
                            }
                            step(keys, audio ? &*audio : nullptr, local_announcer ? &*local_announcer : nullptr);
                            local_vibration(output);
                        }
                        if (local_announcer) local_announcer->submit(ride.speech(), ride.scene_tick());
                        // G US 1013ff23 / EU 1013fe83 polls speed and C in
                        // live cycles too, even when Ctrl blocks camera changes.
                        if (replay_keys) live_observer_keys.sample(replay_keys, !camera.shot);
                        // B 42668b reads the preceding paint. The host continues
                        // the rest of this batch in replay, without live controls.
                        if (running_out() && (competition ? competition->replay_due() : runout.replay_due())) {
                            if (field) {
                                field->resolve_live();
                                publish_result();
                                capture_results();
                            } else if (rank_after_runout && result_ready()) {
                                publish_result();
                                capture_results();
                                if (offer_ghost) {
                                    mouse.capture(false);
                                    handoff.clear();
                                    menu->offer_ghost();
                                    break;
                                }
                            }
                            start_review();
                            if (playback) {
                                handoff.transfer(playback->controls);
                                poll_results();
                            } else handoff.clear();
                        }
                    }
                    // Menu::Paint drains the count once using the last polled
                    // speed. Ticks past the dispatch cap add time, not polls.
                    if (hud && playback && replay_results)
                        hud->advance_results(result_cycles + batch.menu_catch_up());
                    if (!competition && running_out()) runout.painted(batch);
                }
            }
            previous = now;
        }

        const auto& frame = ride.frame();
        auto pose = camera.pose;
        const auto previous_eye = view.scene.lighting.cameraPosition;
        const bool resized = view.prepare_camera(pose, camera.shot || camera.first_person() ? nullptr : &ride.terrain(),
                                                 playback ? playback->target().origin : frame.display_position());
        const auto visible = [&](const RivalModel& other) {
            if (!rival_effects[other.lane].visible) return false;
            return field || (other.prepared && !players->disconnected(other.lane));
        };
        const auto effects_for = [&](int i) -> RiderEffects& {
            return playback ? playback->riders[i + 1]->effects : rival_effects[rivals[i]->lane];
        };
        if (playback && (pose_dirty || resized)) {
            playback->prepare(view.scene, pose.eye, camera.first_person(), view.snow_cover, view.snow_rate);
            pose_dirty = false;
        } else if (pose_dirty || resized || (players && previous_eye != pose.eye)) {
            rider->set_snow_coat(view.scene, &local_effects.coat);
            if (!camera.first_person()) rider->prepare(ride, view.scene);
            local_effects.shadow.prepare(view.scene, pose.eye, ride, camera.first_person());
            for (int i = 0; i < rival_count; ++i) {
                auto& other = *rivals[i];
                auto& effects = rival_effects[other.lane];
                if (players) {
                    if (players->disconnected(other.lane)) continue;
                    // G 10082f50: an invalid newest timestamp holds the last
                    // painted nodes. The first fresh packet suffices to move them.
                    const auto& remote = players->snapshot(other.lane);
                    other.model.set_snow_coat(view.scene, &effects.coat);
                    other.prepared = other.model.prepare_remote(*other.remote_rig, remote, view.scene);
                    effects.shadow.prepare_remote(view.scene, pose.eye, *other.remote_rig, remote);
                    continue;
                }
                other.model.set_snow_coat(view.scene, &effects.coat);
                if (visible(other)) other.model.prepare(other.ride, view.scene);
                if (effects.shadow.enabled())
                    effects.shadow.prepare_rival(view.scene, pose.eye, other.ride.sampler(), other.ride.foot_animation(),
                                                 other.ride.frame(), other.ride.draw_origin(), other.ride.physics_board());
            }
            pose_dirty = false;
        }
        for (std::size_t i = 0; i < trials.size(); ++i) trials[i].prepare(*ghosts[i], view.scene);
        if (guide) guide->prepare(*guide_model, view.scene);
        local_effects.prepare();
        for (int i = 0; i < rival_count; ++i) {
            const auto lane = rivals[i]->lane;
            if (!players || (!players->disconnected(lane) && players->snapshot(lane).has_sample()))
                effects_for(i).prepare();
        }
        const double scene_tick = players ? players->tick() : ride.scene_tick() + (playback ? playback->dispatches : 0);
        if (view.interaction) {
            const auto center = playback ? playback->target().origin : ride.physics_board().position;
            const double snow_tick = playback ? double(playback->target().cursor) : scene_tick;
            view.interaction->prepare(view.scene, *view.display.renderer, {center.x, center.z}, snow_tick,
                                      options.wind, view.snow_rate, [&](PowderField& field_map) {
                board_snow->press(field_map, snow_tick);
                for (int i = 0; i < rival_count; ++i)
                    if (const auto& snow = effects_for(i).snow) snow->press(field_map, snow_tick);
            });
        }
        if (cloud) {
            if (playback)
                review_coat.sample(ride.terrain(), view.snow_cover, playback->target().path,
                                   playback->target().cursor, view.snow_rate, &ride.sampler(), rider->board_half_extent());
            rider->set_board_snow_coat(view.scene, playback ? review_coat.map() : board_coat.map());
        }
        // Snow and banners use the effective rate at Paint, even if the
        // observer changed it or the rider stopped inside this batch.
        SceneryTime time{scene_tick, false, preseek + pending_cycles, playback ? playback->clock.rate() : 1.f};
        CoursePresentation::SurfaceRiders surface;
        surface.primary = &*rider;
        if (view.interaction) {
            if (playback) {
                const auto& review = playback->target();
                surface.recorded_contact(review.path, std::size_t(review.cursor));
            } else {
                const auto support = board_snow->deck_support();
                surface.airborne = !support;
                if (support) surface.position = *support;
            }
        }
        const bool draw_player = !camera.first_person() && (!playback || playback->target().visible);
        surface.ground = &ride.terrain();
        if (draw_player) {
            surface.visible[surface.count++] = surface.primary;
            if (board_snow) surface.add_body(board_snow->body());
        }
        for (int i = 0; i < rival_count; ++i) {
            const auto& other = *rivals[i];
            if (playback ? playback->frames[i + 1]->visible : visible(other)) {
                surface.visible[surface.count++] = &other.model;
                if (const auto& snow = effects_for(i).snow) surface.add_body(snow->body());
            }
        }
        // A review replays a recording, and a frame-limited run is a capture.
        const auto play = playback || view.frame_limit ? PowderPlay::recorded : PowderPlay::live;
        if (!view.begin(pose, time, surface, play)) continue;
        time.cycles = pending_cycles;
        preseek = pending_cycles = 0;
        // Original snow marks blend without writing depth. Draw them
        // before the solid board, even when the raised strip is closer.
        local_effects.draw_marks();
        for (int i = 0; i < rival_count; ++i)
            if (!players || !players->disconnected(rivals[i]->lane)) effects_for(i).draw_marks();
        for (auto& marks : ghost_trails)
            if (marks) marks->draw(*view.display.renderer);
        if (guide_trails) guide_trails->draw(*view.display.renderer);
        for (unsigned i = 0; i < surface.count; ++i) view.draw_rider(*surface.visible[i]);
        // Keep the original visibility, trails and clock independent of this
        // final material adjustment. Only a submitted local model is protected.
        const auto& lighting = view.scene.lighting;
        const auto eye_position = [&](const RiderModel& model) {
            return glm::vec3(lighting.view * glm::vec4(model.display_origin(), 1));
        };
        const bool fade_ghosts = options.quality.fade_ghosts && draw_player &&
            ((guide && guide->visible()) || std::ranges::any_of(trials, [](const TimeTrial& trial) {
                return trial.numbered && trial.visible();
            }));
        const auto fade = fade_ghosts
            ? GhostFade(eye_position(*rider), lighting.projection, original_near_clip, options.far_clip())
            : GhostFade();
        for (std::size_t i = 0; i < trials.size(); ++i) {
            if (!trials[i].visible()) continue;
            const auto& model = *ghosts[i];
            view.draw_rider(model, fade && trials[i].numbered ? fade.opacity_scale(eye_position(model)) : 1.f);
        }
        if (guide && guide->visible())
            view.draw_rider(*guide_model, fade ? fade.opacity_scale(eye_position(*guide_model)) : 1.f);
        local_effects.draw(view);
        if (view.cloud) view.cloud->draw(*view.display.renderer);
        if (trees && !playback) tree_particles = trees->draw(*view.display.renderer);
        for (int i = 0; i < rival_count; ++i) {
            const auto lane = rivals[i]->lane;
            if (!players || !players->disconnected(lane)) effects_for(i).draw(view);
        }
        view.weather(ride.terrain(), time);
        std::string_view status;
        if (players) {
            if (players->finished()) status = confirmed ? "Results" : "Syncing results";
            else if (!started || frame.terminal()) status = "Waiting for riders";
        } else if (review_unavailable) status = "Replay unavailable   Esc: Menu";
        else if (frame.terminal() && !running_out() && !can_restart()) status = "Enter: Replay   Esc: Menu";
        if (!playback && frame.terminal() && (!rank_after_runout || !running_out()) &&
            (!field || !field->results().empty()))
            capture_results();
        const bool menu_open = menu && menu->visible();
        std::array<RideMap::Rider, max_race_players> markers;
        unsigned count = 0;
        if (hud && (playback || !frame.terminal() || running_out() || (players && !players->finished()))) {
            // In multiplayer a disconnected slot stays vacant. Solo comparison
            // recordings, unlike the selected score rows, are numbered in creation order.
            if (playback) {
                for (unsigned i = 0; i < playback->count; ++i) {
                    const auto& actor = *playback->frames[i];
                    markers[count++] = {playback->riders[i]->lane, actor.origin, actor.velocity};
                }
                unsigned slot = count;
                for (const auto& ghost : trials) markers[count++] = ghost.marker(slot++);
                if (guide) markers[count++] = guide->marker(slot);
            } else if (players || field) {
                const auto lanes = players ? players->size() : field->size();
                for (unsigned lane = 0; lane < lanes; ++lane) {
                    if (players ? players->disconnected(lane) : !field->active(lane)) continue;
                    if (players && lane != players->lobby().local_lane) {
                        if (const auto& marker = remote_map_markers[lane].update(lane, players->snapshot(lane)))
                            markers[count++] = *marker;
                    } else {
                        markers[count++] = RideMap::Rider::live(lane, players ? players->rider(lane) : field->rider(lane));
                    }
                }
            } else {
                markers[count++] = RideMap::Rider::live(0, ride);
                // Keep the held segment's heading even when the cone hides its mesh.
                unsigned slot = 1;
                for (const auto& ghost : trials) markers[count++] = ghost.marker(slot++);
                if (guide) markers[count++] = guide->marker(slot);
            }
        }
        if (hud) hud->draw_live(*view.display.renderer, view.width, view.height, options.hud_scale, ride, paused,
                                std::span(clocks).first(trials.size()), std::span(markers).first(count),
                                players ? players->rank() : field ? field->rank() : 0, status,
                                playback ? std::optional(playback->readout()) : std::nullopt, replay_results, menu_open,
                                replay_captions, running_out());
        if (menu_open || shared_pause) menu->draw(*view.display.renderer, view.width, view.height, shared_pause);
        // First-use shader work can finish several submissions after present.
        // Treat it as loading, before the countdown or a peer's RaceStart.
        view.present(first_grid ? render::FrameSync::complete : render::FrameSync::deferred);
        if (first_grid) {
            if (network) load_network();
            previous = Clock::now();
        }
        if (confirmed || (view.frame_limit && view.frames == view.frame_limit)) break;
        if (!network && (paused || (!playback && frame.terminal() && !running_out()))) SDL_WaitEventTimeout(nullptr, 50);
    }
    if (gamepad) gamepad->clear_vibration();
    close_competition();
    if (retained_ride) club_stage->capture(ride, *retained_ride);
    auto report = completed ? std::move(*completed) : finish();
    append_results(report);
    view.finish(report, playback ? review_coat.map() : board_coat.map());
    if (!menu_action.empty()) report["menu_action"] = menu_action;
    if (music) {
        if (!network) set_ride_sound_phase(current_sound_phase());
        report["music"] = music_position();
        report["music"]["song"] = music->song();
    }
    if (playback) {
        auto& review = report["review"];
        review = {{"samples", playback->target().path.points.size()}, {"actors", playback->count},
                  {"dispatches", playback->dispatches}, {"rewinds", playback->rewinds},
                  {"cursor", playback->target().cursor}, {"markers", playback->target().path.markers},
                  {"centiseconds", playback->readout().displayed_centiseconds()},
                  {"requested_rate", playback->clock.requested()}, {"rate", playback->clock.rate()}};
    } else if (review_unavailable) report["review_unavailable"] = true;
    local_effects.report(report);
    report["tree_snow_particles"] = playback ? 0u : tree_particles;
    for (int i = 0; i < rival_count; ++i) {
        const auto lane = rivals[i]->lane;
        if (players && players->disconnected(lane)) continue;
        nlohmann::json entry{{"lane", lane}, {"placed_lighting", rivals[i]->model.uses_live_lighting()}};
        entry["gameplay_visible"] = playback ? playback->frames[i + 1]->visible : rival_effects[lane].visible;
        if (players) {
            entry["model_submitted"] = rivals[i]->prepared && rival_effects[lane].visible;
            entry["sample_valid"] = players->snapshot(lane).has_sample();
        }
        (playback ? playback->riders[i + 1]->effects : rival_effects[lane]).report(entry);
        report["rival_effects"].push_back(std::move(entry));
    }
    if (guide) {
        report["guide_visible"] = guide->visible();
        report_ghost_trails(report["guide_effects"], guide_trails);
    }
    if (!trials.empty()) {
        report["ghosts_visible"] = std::ranges::count_if(trials, &TimeTrial::visible);
        auto& effects = report["ghost_effects"] = nlohmann::json::array();
        for (std::size_t i = 0; i < trials.size(); ++i)
            report_ghost_trails(effects.emplace_back(), ghost_trails[i]);
    }
    report["camera"] = camera.selected + 1;
    report["chase_camera"] = !camera.shot && !camera.first_person();
    report["first_person"] = camera.first_person();
    report["camera_mode"] = camera.shot == CourseShot::Countdown ? "countdown" :
                            camera.shot == CourseShot::Finish ? "finish" :
                            camera.shot == CourseShot::Spectator ? "spectator" :
                            camera.first_person() ? "first_person" : "chase";
    report["ride_audio"] = audio.has_value();
    if (announcer) report["announcer"] = announcer->report();
    if (audio) {
        report["audio_dispatches"] = audio->dispatches;
        report["rival_audio_dispatches"] = audio->rival_dispatches;
        report["effect_starts"] = audio->effects;
        report["gate_beeps"] = audio->gate_beeps;
        report["effects_gain"] = audio->effects_level;
        report["spatial_audio"] = audio->spatial;
        report["scenery_impacts"] = audio->collisions;
        report["rider_lines"] = audio->rider_lines;
        if (audio->collisions) report["last_impact_sound"] = audio->last_collision;
        if (audio->rider_lines) report["last_rider_voice"] = audio->last_voice;
        report["wind_ticks"] = audio->wind_ticks;
        report["wind_gains"] = {audio->wind.hum, audio->wind.whistle};
    }
    const bool smooth = options.quality.smooth_camera && !camera.first_person();
    report["smooth_camera"] = smooth;
    report["roll_radians"] = smooth && !camera.shot ? 0.f : camera.pose.roll;
    report["hud"] = hud.has_value();
    report["paused"] = paused || shared_pause;
    return report;
}
} // namespace boarder
