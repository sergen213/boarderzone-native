#include "course_view.hpp"
#include "detail_arguments.hpp"
#include "follow_camera.hpp"
#include "ride_surface.hpp"
#include "keyboard_bindings.hpp"
#include "ride_device.hpp"
#include "gamepad.hpp"
#include "live_ride.hpp"
#include "board_config.hpp"
#include "race_field.hpp"
#include "rival_pilot.hpp"
#include "network_field.hpp"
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
#include "cloud_layer.hpp"
#include "lamp_halos.hpp"
#include "sun_flare.hpp"
#include "ground_visibility.hpp"
#include "ground_draw.hpp"
#include "replay_marks.hpp"
#include "replay_clock.hpp"
#include "review_actor.hpp"
#include "review_clock.hpp"
#include "review_recording.hpp"
#include "replay_transform.hpp"
#include "replay_hud.hpp"
#include "replay_director.hpp"
#include "replay_video.hpp"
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
#include <chrono>
#include <cmath>
#include <iostream>
#include <fstream>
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
        VideoSession() { if (!SDL_Init(SDL_INIT_VIDEO)) throw std::runtime_error(SDL_GetError()); }
        ~VideoSession() { SDL_Quit(); }
    } session_;
    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window_{nullptr, SDL_DestroyWindow};
public:
    std::unique_ptr<render::IRenderer> renderer;
    SDL_Window* window() const { return window_.get(); }
    Display(const ViewOptions& options, bool batch, const char* title) {
        render::InitOptions settings;
        settings.vsync = !batch;
        settings.anisotropy = float(options.quality.anisotropy);
        settings.msaaSamples = options.quality.samples;
        settings.rayShadows = options.quality.ray_shadows && options.sunlight > 0;
        std::string failures;
        for (const auto backend : {Backend::Vulkan, Backend::OpenGL}) {
            if (!options.renderer.empty() && options.renderer != render::backendName(backend)) continue;
            render::prepareWindowHints(backend, settings);
            auto flags = render::requiredWindowFlags(backend) | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
            if (batch) flags |= SDL_WINDOW_HIDDEN;
            window_.reset(SDL_CreateWindow(title, options.width, options.height, flags));
            std::string error;
            if (window_) renderer = render::createRenderer(backend, window(), settings, error);
            else error = SDL_GetError();
            if (renderer) {
                if (!failures.empty()) std::cerr << failures << "Using OpenGL instead.\n";
                return;
            }
            failures += std::string(render::backendName(backend)) + ": " + error + "\n";
            window_.reset();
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
    bool free = false;
    bool show_riders = true;
    bool show_hud = true;
    float yaw = 0, pitch = 0;
    CameraPose pose{};
    bool quit = false;

    void events(SDL_Window* window, int last, std::span<const CameraView> views, Gamepad& gamepad) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) quit = true;
            if (event.type == SDL_EVENT_MOUSE_MOTION && free) {
                yaw += event.motion.xrel * 0.003f;
                pitch = std::clamp(pitch + event.motion.yrel * 0.003f, -1.52f, 1.52f);
            }
            const auto command = gamepad.navigation(event, Gamepad::Screen::viewer);
            const bool keyboard = event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat;
            if (!keyboard && (command == SDLK_UNKNOWN || SDL_GetKeyboardFocus() != window)) continue;
            switch (keyboard ? event.key.key : command) {
            case SDLK_ESCAPE: quit = true; break;
            case SDLK_C: camera = (camera + 1) % views.size(); break;
            case SDLK_F1: camera = views[camera].nearer; break;
            case SDLK_F2: camera = views[camera].farther; break;
            case SDLK_R: show_riders = !show_riders; break;
            case SDLK_H: show_hud = !show_hud; break;
            case SDLK_MINUS: change_speed(false); break;
            case SDLK_EQUALS: change_speed(true); break;
            case SDLK_SPACE: toggle_pause(last); break;
            case SDLK_HOME: seek(0); break;
            case SDLK_END: seek(last); paused = true; break;
            case SDLK_LEFT: case SDLK_RIGHT: {
                const int jump = !keyboard || (event.key.mod & SDL_KMOD_SHIFT) ? 100 : 1;
                const bool left = (keyboard ? event.key.key : command) == SDLK_LEFT;
                seek(std::clamp(std::floor(sample) + (left ? -jump : jump), 0.0, double(last)));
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
    }
    void fly(float elapsed) {
        const auto* keys = SDL_GetKeyboardState(nullptr);
        const float distance = std::min(elapsed, 0.1f) * (keys[SDL_SCANCODE_LSHIFT] ? 110.f : 18.f);
        pose.forward = {std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch)};
        const auto right = glm::normalize(glm::cross(pose.forward, up));
        pose.eye += distance * (pose.forward * float(keys[SDL_SCANCODE_W] - keys[SDL_SCANCODE_S])
                   + right * float(keys[SDL_SCANCODE_D] - keys[SDL_SCANCODE_A])
                   + up * float(keys[SDL_SCANCODE_E] - keys[SDL_SCANCODE_Q]));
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
    std::array<double, count> total{};
    Clock::time_point previous;
    std::vector<double> frame_ms;
    std::vector<double> gpu_ms;

    explicit CourseBenchmark(int frames) {
        if (frames) {
            frame_ms.reserve(frames);
            gpu_ms.reserve(frames);
        }
    }

    void mark(Stage stage, Clock::time_point now = Clock::now()) {
        total[stage] += std::chrono::duration<double, std::milli>(now - previous).count();
        previous = now;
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
        auto& gpu = result["gpu_ms"] = nlohmann::json::array();
        for (double ms : gpu_ms) {
            if (ms >= 0) gpu.push_back(ms);
            else gpu.push_back(nullptr);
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
        const auto profile = renderer.profile();
        result["uploads"] = {{"textures", profile.textureCreates}, {"texture_bytes", profile.textureUploadBytes},
                             {"meshes", profile.meshCreates}, {"mesh_bytes", profile.meshUploadBytes}};
        result["builds"] = {{"shader_stages", profile.shaderBuilds}, {"shader_ms", profile.shaderBuildMs},
                            {"pipelines", profile.pipelineBuilds}, {"pipeline_ms", profile.pipelineBuildMs}};
        if (profile.pipelineCacheHits >= 0) result["builds"]["pipeline_cache_hits"] = profile.pipelineCacheHits;
        if (profile.deviceHeapUsageBytes >= 0) result["device_heap_usage_bytes"] = profile.deviceHeapUsageBytes;
        std::ifstream status("/proc/self/status");
        for (std::string line; std::getline(status, line);) {
            if (line.starts_with("VmHWM:")) result["process_peak_rss_kib"] = std::stoull(line.substr(6));
            if (line.starts_with("VmRSS:")) result["process_rss_kib"] = std::stoull(line.substr(6));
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
          tracks(options.tracks.value_or(rider && detail.player_trail ? BoardTracks::original : BoardTracks::off)),
          powder(options.powder.value_or(rider && detail.player_snow_particles)) {}
};

struct CoursePresentation {
    const ViewOptions& options;
    const CourseAppearance& appearance;
    const int frame_limit;
    Display display; // Keep the renderer alive until all scene meshes are gone.
    CourseScene scene;
    Snowfall snowfall;
    CloudLayer clouds;
    SnowDrift drift;
    SnowCover snow_cover;
    std::optional<MaterialMap> snow_materials;
    unsigned visible_drifts = 0;
    LampHalos halos;
    SunFlare flare;
    DazzleProbes probes;
    bool separate_sky = false;
    unsigned visible_halos = 0, flare_sprites = 0;
    std::size_t ray_triangles = 0;
    bool generated_ground_shadows = false;
    int width = 0, height = 0, frames = 0;
    glm::vec3 submitted_camera_eye{};
    GroundDraw terrain;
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

    void load(const Installation& game, const HeightField& grid, const std::string& directory,
              const std::string& config, auto load_riders, const MaterialMap* ride_materials = nullptr) {
        const auto start = Clock::now();
        const auto light_file = directory + options.weather + "/level_data.txt";
        {
            const auto& quality = appearance.detail;
            auto level = read_settings(game.require(light_file));
            TextureLibrary textures(game, *display.renderer, quality.textures, quality.enable_mipmaps(level),
                                    options.quality.anisotropy > 1);
            CourseSource source{game, grid, directory, config, options.weather, std::move(level), textures,
                                *display.renderer};
            source.cover.map = ride_materials;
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
            if (options.quality.ray_shadows && directional) {
                if (rays) scene.shadow_triangles.emplace();
                else scene.warnings.insert("Vulkan ray queries unavailable; using shadow maps instead");
            }
            scene.snow_bounce = options.quality.snow_bounce;
            ground_width = quality.visibility_width;
            visibility_width = options.quality.visibility_width ? float(options.quality.visibility_width)
                                                               : quality.visibility_width;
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
            build_scenery(source, scene);
            if (want_halos) halos.load(source, scene);
            // Carriers become known during placement. Release their occluders
            // before loading terrain if no marker will ever be drawn.
            if (!halos.active() && !flare.active()) scene.occlusion = {};
            source.shadow_bake = nullptr;
            generated_ground_shadows = source.ground_shadows.generated();
            build_ground(source, scene, options.quality.terrain_occlusion);
            if (scene.shadow_triangles) {
                auto& vertices = *scene.shadow_triangles;
                if (!vertices.empty()) {
                    rays->buildShadowScene(vertices);
                    ray_triangles = vertices.size() / 3;
                } else scene.warnings.insert("No opaque triangles for ray shadows; using shadow maps instead");
                scene.shadow_triangles.reset();
            }
            lighting.shadows = directional && (options.quality.shadows || (options.quality.ray_shadows && !ray_triangles));
            lighting.shadowStrength = (lighting.shadows || ray_triangles) ? 0.5f : 0.f;
            build_sky(source, scene);
            separate_sky = std::ranges::any_of(scene.sky, [](const auto& panel) {
                return panel.material.blend != render::BlendMode::Opaque || panel.material.depthWrite;
            });
            if (options.snow) snowfall.load(source, scene, quality, options.snow_density, options.quality.light_snow);
            if (options.quality.clouds) clouds.load(source, scene);
            load_riders(source, quality);
            textures.load_coverage(scene.occlusion);
            const bool drifting = options.quality.drifting_snow && options.wind != 0;
            if (drifting) drift.load(source);
            const bool original_tracks = appearance.tracks == BoardTracks::original;
            if (original_tracks || scene.volumetric_shadows) scene.trail_shadows = std::move(source.ground_shadows);
            if (drifting || ((appearance.powder || original_tracks) && !ride_materials)) {
                snow_cover = source.cover;
                // The viewer needs the map for board probes on later seeks.
                if (source.replay_materials)
                    snow_cover.map = &snow_materials.emplace(std::move(*source.replay_materials));
            }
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

    void draw_rider(const RiderModel& model) {
        if (const auto level = model.draw(scene.occlusion.enabled ? &scene.occlusion : nullptr)) ++rider_lods[*level];
        ++riders_submitted;
    }

    bool begin(ChasePose pose, SceneryTime time, CourseBenchmark* benchmark = nullptr) {
        auto& renderer = *display.renderer;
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
        auto& lighting = scene.lighting;
        lighting.view = camera_view_matrix(pose);
        if (options.lamps) nearby_lights(scene.active_lamps(), lighting);
        lighting.shadowCenter = pose.eye + pose.forward * 25.f;
        lighting.shadowRadius = 60;
        const auto clip_from_world = lighting.projection * lighting.view;
        const Frustum frustum(clip_from_world);
        scene.occlusion.begin(pose.eye, pose.forward, original_near_clip);
        const GroundVisibility ground(ground_width, scene.ground_detail, pose.eye, lighting.view, lighting.projection);
        terrain.prepare(renderer, scene, ground, pose.eye, clip_from_world);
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
        if (options.quality.drifting_snow && options.wind != 0)
            visible_drifts = drift.draw(renderer, scene.lighting, grid, snow_cover, seconds, options.wind);
        snowfall.draw(renderer, scene, time, options.wind);
    }

    void present() {
        display.renderer->endFrame();
        if (display.renderer->deviceLost()) throw std::runtime_error("Renderer lost the graphics device");
        ++frames;
    }

    void finish(nlohmann::json& report) const {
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
        report["dynamic_shadows"] = scene.lighting.shadows;
        report["requested_ray_shadows"] = options.quality.ray_shadows;
        report["ray_shadows"] = ray_triangles != 0;
        report["ray_triangles"] = ray_triangles;
        report["snow_bounce"] = scene.snow_bounce;
        report["mountain_fog"] = scene.lighting.mountainFog;
        const auto& light = scene.lighting;
        report["course_fog"] = light.fogEnd > light.fogStart;
        if (light.fogEnd > light.fogStart) {
            report["fog_start"] = light.fogStart;
            report["fog_end"] = light.fogEnd;
            report["fog_color"] = {light.fogColor.r, light.fogColor.g, light.fogColor.b};
        }
        report["clouds"] = options.quality.clouds;
        report["drifting_snow"] = options.quality.drifting_snow;
        report["visible_drifts"] = visible_drifts;
        report["terrain_occlusion"] = options.quality.terrain_occlusion;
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

void scale_pointer(SDL_Event& event, SDL_Window* window) {
    if (event.type == SDL_EVENT_MOUSE_MOTION) {
        const float density = SDL_GetWindowPixelDensity(window);
        event.motion.x *= density;
        event.motion.y *= density;
    } else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) {
        const float density = SDL_GetWindowPixelDensity(window);
        event.button.x *= density;
        event.button.y *= density;
    }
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
                   std::span<const ReplayMarks> marks, std::string_view route_path) {
    auto& cameras = course_cameras.cameras;
    const auto& options = view.options;
    auto& renderer = *view.display.renderer;
    const auto& route = riders.front().recording.points;
    BoardEffectStats board_stats;
    Explorer viewer{{options.sample, options.paused, options.speed}, course_cameras.initial_view};
    unsigned drawn_segments = 0;
    const int last = static_cast<int>(route.size()) - 1;
    float roll = 0;
    const auto* last_camera = std::get_if<RecordedChaseCamera>(&cameras.back());
    const bool has_head = last_camera && last_camera->first_person();
    const auto first_person = [&] { return has_head && viewer.camera + 1 == cameras.size() && !viewer.free; };
    const auto follow = [&] {
        auto& selected = cameras[viewer.camera];
        if (auto* chase = std::get_if<RecordedChaseCamera>(&selected)) {
            const auto pose = chase->sample(viewer.sample);
            viewer.pose = {pose.eye, pose.forward};
            roll = pose.roll;
        } else {
            viewer.pose = follow_recording(route, viewer.sample, grid, std::get<FollowCamera>(selected));
            roll = 0;
        }
    };
    follow();
    const int frame_limit = view.frame_limit;
    std::optional<ReplayVideo> video;
    std::vector<std::uint8_t> pixels;
    std::optional<Gamepad> gamepad;
    if (!frame_limit) gamepad.emplace();
    double submit_ms = 0, gpu_ms = 0;
    CourseBenchmark benchmark(options.benchmark_frames);
    const bool measuring = options.benchmark_frames != 0;
    int timed_frames = 0;
    auto previous = Clock::now();
    while (!viewer.quit) {
        if (measuring) benchmark.previous = Clock::now();
        double elapsed = 0;
        if (!frame_limit) {
            // Settle time in the previous playback state before applying commands.
            const auto now = Clock::now();
            viewer.advance(now - previous, last);
            elapsed = std::chrono::duration<double>(now - previous).count();
            previous = now;
            viewer.events(view.display.window(), last, course_cameras.views, *gamepad);
            if (viewer.quit) break;
        } else if (!options.video.empty()) {
            SDL_Event event;
            while (SDL_PollEvent(&event))
                if (event.type == SDL_EVENT_QUIT) throw std::runtime_error("Replay export interrupted");
            // Index the 100 Hz recording directly. Encoding and presentation time never advance playback.
            viewer.sample = std::min(double(last), options.sample + view.frames * 100.0 * options.speed / options.video_fps);
        } else if (options.benchmark_frames) {
            viewer.sample = std::min(double(last), options.sample + view.frames);
        }
        if (viewer.free) {
            viewer.fly(float(elapsed));
            roll = 0;
        } else follow();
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
                const auto pair = smooth_rider ? named_pair(count, viewer.sample) : replay_pair(count, viewer.sample);
                const auto world = replay_transform(rider.recording, pair, smooth_rider);
                // First person hides the mesh, not the shadow. Translucent
                // comparison riders do not own a shadow (G 100927ae).
                if (primary)
                    shadow.prepare(view.scene, viewer.pose.eye, rider.model->recorded_sampler(), rider.recording,
                                   viewer.sample, first_person());
                if (!primary || !first_person()) rider.model->prepare(rider.recording, pair, view.scene, world, smooth_rider);
            }
        }
        if (!view.begin(camera, {viewer.sample, true}, measuring ? &benchmark : nullptr)) continue;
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
        effects.seek(grid, view.snow_cover, riders.front().recording, std::size_t(viewer.sample));
        board_stats = effects.draw(renderer);
        drawn_segments += board_stats.trail_segments;
        if (rider_trails) {
            rider_trails->seek(grid, view.snow_cover, riders.front().recording, std::size_t(viewer.sample));
            rider_trails->draw(renderer);
        }
        if (measuring) benchmark.mark(CourseBenchmark::tracks);
        view.weather(grid, {viewer.sample, true});
        if (measuring) benchmark.mark(CourseBenchmark::weather);
        if (hud && viewer.show_hud)
            hud->draw(renderer, view.width, view.height, options.hud_scale, viewer.sample);
        if (measuring) benchmark.mark(CourseBenchmark::hud);
        view.present();
        const auto end = Clock::now();
        const auto elapsed_ms = std::chrono::duration<double, std::milli>(end - view.frame_start).count();
        submit_ms += elapsed_ms;
        const auto stats = renderer.stats();
        if (measuring) {
            benchmark.mark(CourseBenchmark::present, end);
            benchmark.frame_ms.push_back(elapsed_ms);
            benchmark.gpu_ms.push_back(stats.gpuMs);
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
        if ((viewer.paused || viewer.speed == 0) && !viewer.free) SDL_WaitEventTimeout(nullptr, 50);
    }
    nlohmann::json report{{"route", route_path}, {"sample", viewer.sample}};
    view.finish(report);
    if (video) {
        video->finish();
        report["video"] = {{"path", options.video.string()}, {"fps", options.video_fps},
                           {"first_sample", options.sample}, {"speed", options.speed}};
    }
    if (view.frames) report["mean_submit_and_present_ms"] = submit_ms / view.frames;
    report["gpu_timing_samples"] = timed_frames;
    if (timed_frames) report["mean_gpu_ms"] = gpu_ms / timed_frames;
    benchmark.report(report, renderer);
    report["camera"] = viewer.camera + 1;
    report["speed"] = viewer.speed;
    report["powder_particles"] = board_stats.particles;
    report["stream_triangles"] = board_stats.stream_triangles;
    report["stream_shadow_triangles"] = board_stats.stream_shadow_triangles;
    report["smooth_camera"] = options.quality.smooth_camera && !first_person();
    report["chase_camera"] = std::holds_alternative<RecordedChaseCamera>(cameras[viewer.camera]) && !viewer.free && !first_person();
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
    if (recording.empty()) {
        const auto objects = read_settings(game.require(directory + "object_data.txt"));
        const auto position = vector3(block(objects, "Player_Start_Location"), "loc");
        route.push_back({position.x, position.y, position.z});
        std::cerr << "No recording for this course. Static view from Player_Start_Location; press F to fly.\n";
    } else {
        recording_data = read_replay_motion(*primary_file, appearance.tracks != BoardTracks::off || appearance.powder || show_riders,
                                            show_riders || board_effects ? &animations : nullptr);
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
    std::optional<ReplayHud> hud;
    std::vector<ReplayMarks> marks;
    std::optional<PoseSampler> hidden_sampler;
    BoardEffects effects;
    RiderShadow shadow;
    std::optional<RecordedRiderTrails> rider_trails;
    view.load(game, grid, directory, config, [&](const CourseSource& source, const CourseQuality& quality) {
        if (appearance.tracks == BoardTracks::persistent) marks.emplace_back().load(source, recording_data, true);
        riders.push_back(std::move(primary));
        if (show_riders) {
            riders.front().model = std::make_unique<RiderModel>(source, view.scene, options.player, options.board,
                                                                std::move(animations), glm::vec4(1));
            auto& model = *riders.front().model;
            if (quality.player_shadow)
                shadow.load(source, view.scene, model.recorded_sampler(), model.board_half_extent());
            if (original_tracks) rider_trails.emplace(source, view.scene, model.recorded_sampler());
        }
        if (board_effects) {
            if (auto& model = riders.front().model) {
                effects.load(source, view.scene, original_tracks, appearance.powder, options.wind,
                             model->board_half_extent(), &model->recorded_sampler());
            } else {
                // A DAT has no equipment selection. Match the solo defaults
                // without submitting a rider or loading its textures.
                auto& rig = hidden_sampler.emplace(game, "data/characters/akiko/plrcnf.txt", std::move(animations));
                effects.load(source, view.scene, original_tracks, appearance.powder, options.wind,
                            rig.board_half_extent(game, {game, "data/boards/board_1/boardcnf.txt"}), &rig);
            }
        }
        cameras = read_cameras(game, halfpipe_level(source.level), options, grid, riders.front().recording,
                               riders.front().model.get());
        unsigned palette = 0;
        const auto compare = [&](const fs::path& file) {
            if (fs::equivalent(*primary_file, file))
                throw std::runtime_error("Comparison must be a different recording from this course");
            std::vector<ReplayAnimation> comparison_poses;
            auto comparison = read_replay_motion(file, true, show_riders ? &comparison_poses : nullptr);
            marks.emplace_back().load(source, comparison, false, palette++);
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
    });
    return render_course(view, effects, shadow, rider_trails ? &*rider_trails : nullptr,
                         riders, hud, grid, cameras, marks, recording);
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

    std::optional<std::size_t> sample(const LiveFrame& player) const { return clock.sample_at(player.tick); }

    void observe(std::size_t completed, const RecoveryView& observer, RecordedRiderTrails* trails,
                 const HeightField& grid, const SnowCover& cover) {
        pair = clock.pair_at(completed);
        const auto origin = interpolate_position(path.points, pair.current, pair.fraction);
        body = {origin.x, origin.y, origin.z};
        // G 10080140/10080420: use the post-advance recorder position.
        // The ghost geometry bound is 2 m, with no AI distance cut.
        const bool visible = observer.in_cone(origin, 2.f);
        if (trails) trails->step(grid, cover, path, pair, body, visible);
        in_view = visible;
    }

    void observe_review(const ReviewFrame& frame, RecordedRiderTrails* trails,
                        const HeightField& grid, const SnowCover& cover) {
        pair = frame.pair;
        body = {frame.origin.x, frame.origin.y, frame.origin.z};
        in_view = frame.visible;
        if (trails) trails->step(grid, cover, path, pair, body, in_view);
    }

    void restart(bool same_actor) {
        pair = clock.pair_at(0);
        body = path.points.front();
        if (!same_actor) in_view = true;
    }

    bool visible() const { return in_view; }
    RideMap::Rider marker(unsigned slot) const {
        return RideMap::Rider::ghost(slot, body, path.points, pair.current);
    }
    void prepare(RiderModel& model, const CourseScene& scene) const {
        if (!visible()) return;
        glm::mat4 world(path.orientations[pair.next]);
        world[3] = {body.x, body.y, body.z, 1.f};
        model.prepare(path, pair, scene, world);
    }

private:
    LiveGhostClock clock;
    ReplayPair pair;
    TrackPoint body;
    bool in_view = true;
};

// A lane owns its emitter clocks and meshes. All lanes borrow the same
// terrain and texture library; none writes into the field's simulation.
struct RiderEffects {
    std::optional<LiveSnow> snow;
    RiderShadow shadow;
    std::span<const ScenePart> tracks;
    BoardEffectStats stats;
    RiderTrailStats rider_trail_stats;
    unsigned segments = 0;
    bool visible = true;

    void load(const CourseSource& source, const CourseScene& scene, const RiderModel& model,
              const LiveRide& ride, bool project_shadow, BoardTracks style, bool powder, float wind,
              bool human) {
        if (project_shadow) shadow.load(source, scene, ride.sampler(), model.board_half_extent());
        if (style != BoardTracks::off || powder) {
            const auto* rig = human && style == BoardTracks::original ? &ride.sampler() : nullptr;
            snow.emplace(source, scene, style, powder, wind, model.board_half_extent(), rig);
        }
    }

    void prepare() {
        if (!snow) return;
        snow->present();
        tracks = snow->prepare_tracks();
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
                segments += strip.draw.indexCount / 6;
            }
        }
        stats = snow ? snow->draw_effects() : BoardEffectStats{};
        rider_trail_stats = snow ? snow->draw_rider_trails() : RiderTrailStats{};
        segments += stats.trail_segments;
    }

    void report(nlohmann::json& output) const {
        output["rider_shadow_quads"] = shadow.quads();
        output["original_track_segments"] = stats.trail_segments;
        output["visible_trace_segments"] = segments;
        report_rider_trails(output, rider_trail_stats);
        output["powder_particles"] = stats.particles;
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

        Rider(LiveRide& ride, RiderModel& model, RiderEffects& effects, unsigned lane)
            : source(ride), model(model), effects(effects), lane(lane), actor(ride.review().path) {
            source.sampler().begin_review(ride.review().poses);
            if (effects.snow) effects.snow->reset();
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
    std::vector<SDL_Keycode> controls;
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

    void step(LiveCamera& camera, LiveAudio* audio, const SnowCover& cover) {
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
        for (auto key : controls) {
            if (key == SDLK_C) camera.toggle_review_view(target(), ride.sampler());
            else clock.change_speed(key == SDLK_EQUALS);
        }
        controls.clear();
        if (wrapped) camera.rewind_review(target(), ride.sampler());
        else camera.follow_review(target(), ride.sampler());
        clock.finish_cycle(camera.shot == CourseShot::Spectator ? &camera.director : nullptr);
        if (audio) audio->step_review(camera, sources());
        ++dispatches;
    }

    void prepare(const CourseScene& scene, glm::vec3 eye, bool first_person) {
        for (unsigned i = 0; i < count; ++i) {
            auto& rider = *riders[i];
            const auto& frame = rider.actor.frame();
            auto& rig = rider.source.sampler();
            const bool head = i == 0 && first_person;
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

    glm::vec4 tint(std::size_t count) const {
        auto color = count == 1 ? glm::vec4(.35f,.85f,1,1) : ghost_colors.at(slot);
        color.a = .5f;
        return color;
    }

    nlohmann::json comparison(const LiveFrame& player, const GhostTiming& timing) const {
        using nlohmann::json;
        auto deltas = json::array(), targets = json::array();
        for (unsigned i = 0; i <= timing.checkpoints; ++i) {
            targets.push_back(timing.results[i]);
            deltas.push_back(player.results[i] > 0 ? json(timing.delta_centiseconds(i, player.results[i])) : json(nullptr));
        }
        const auto index = sample(player);
        return {{"sample", index ? json(*index) : json(nullptr)},
                {"rider", path.rider.empty() ? "" : decode_player_text(path.rider)},
                {"start_tick", timing.start_tick}, {"finish_tick", timing.finish_tick},
                {"results", std::move(targets)}, {"player_minus_ghost_centiseconds", std::move(deltas)}};
    }
};
} // namespace

nlohmann::json play_course(const Installation& game, const ViewOptions& options,
                           Championship* race, NetworkSession* network) {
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
    if (options.guide && mode == CourseMode::Downhill && !options.time_attack)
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
    LiveRide ride(game, config, options.player, options.board, options.weather,
                  options.keep_ghost || ask_for_ghost || !options.record_replay.empty(),
                  options.time_qualifier ? RaceDistance::FirstCheckpoint : RaceDistance::Full, options.goofy);
    if (route_recorder) ride.record_route(*route_recorder);
    std::optional<NetworkField> players;
    if (network) players.emplace(game, network->lobby(), ride);
    bool confirmed = false, started = false;
    std::optional<ArcadeRace> arcade;
    std::optional<RaceField> field;
    if (race) field.emplace(game, *race, ride);
    else if (options.arcade_seed) {
        arcade.emplace(arcade_race(game, config, options.player, options.board, *options.arcade_seed,
                                  options.player_name));
        field.emplace(game, *arcade, ride);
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
    std::optional<PaceRider> guide;
    if (options.guide) guide.emplace(game.require(directory + "replays/guide.dat"), options.simulate_only);
    std::optional<LiveCamera> chase;
    if (!options.simulate_only)
        chase.emplace(game, ride, directory, options.camera, options.distance,
                      options.quality.clear_replay_camera, !options.time_qualifier);
    const auto ghost_count = options.comparisons.size() + options.local_comparisons.size();
    if (ghost_count > ghost_colors.size()) throw std::runtime_error("At most five ghosts per race");
    std::vector<TimeTrial> trials;
    trials.reserve(ghost_count);
    std::array<TrialClock, ghost_colors.size()> clocks;
    const auto add_ghost = [&](const fs::path& path, unsigned slot, std::string_view key, bool numbered) {
        const auto index = trials.size();
        auto& trial = trials.emplace_back(path, options.simulate_only, slot, key, numbered);
        clocks[index] = {trial.slot, ride.measure_ghost(trial.path)};
    };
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
    std::vector<RideCommand> commands;
    std::optional<RideRecorder> recorder;
    if (!options.ride_script.empty() || !options.record_ride.empty()) {
        RideIdentity identity{game_edition(game), config, resource_key(options.player),
                              resource_key(options.board), options.weather, options.arcade_seed, options.goofy};
        if (network) identity.network = {network->lobby().local_lane, unsigned(players->size())};
        identity.championship_race = race != nullptr;
        if (!options.ride_script.empty()) commands = read_ride_script(options.ride_script, identity);
        if (!options.record_ride.empty()) recorder.emplace(options.record_ride, identity);
    }
    RideScriptCursor script(commands);
    std::optional<nlohmann::json> completed, entry, field_crossing;
    bool offer_ghost = false;
    const auto finish = [&] {
        if (!options.record_ride.empty()) recorder->finish();
        auto report = field_crossing ? std::move(*field_crossing) : ride.report();
        if (saved_route_points) report["ai_route"] = {{"key", route_key}, {"points", saved_route_points}};
        if (options.time_qualifier) report["mode"] = "experimental_time_qualification";
        if (guide) {
            const auto index = guide->sample(ride.frame());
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
        if (placement) {
            report["high_times"] = {{"seconds", time_attack_seconds(ride.frame().elapsed)},
                                    {"position", placement->position}, {"replay_slot", placement->replay_slot},
                                    {"replay_eligible", placement->replay_eligible()}};
        }
        if (!options.record_replay.empty()) {
            const auto rider = text(read_settings(game.require(options.player)), "player_name");
            ride.save_replay(options.record_replay, rider);
            report["replay_samples"] = ride.frame().tick;
        }
        if (entry) report["entry"] = *entry;
        if (players) {
            report["mode"] = "network_race";
            report["field"] = players->report();
            report["checksum"] = players->checksum();
            report["confirmed"] = confirmed;
        }
        if (field) {
            report["mode"] = arcade ? "experimental_arcade_race" : "experimental_championship_race";
            report["field"] = field->report();
            if (arcade) report["arcade_seed"] = arcade->seed;
            if (race && !field->results().empty())
                report["round"] = round_summary(field->commit(*race));
        }
        return report;
    };
    // Simulation-only runs never construct a presentation. When present, it
    // owns the renderer for all of the lane and playback effect meshes.
    std::optional<CourseAppearance> course_appearance;
    std::optional<CoursePresentation> presentation;
    RiderEffects local_effects;
    auto& board_snow = local_effects.snow;
    std::array<RiderEffects, max_race_players> rival_effects;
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
    const auto publish_result = [&] {
        if (options.time_attack && eligible_race_time(ride.scored_times()))
            placement = time_attack_placement(scores, ride.frame().elapsed);
        // B 426e19: publish only after the standings are final, before replay.
        if (!options.record_book.empty()) {
            entry = book->finish(ride, display_name, options.weather, options.keep_ghost, field ? &*field : nullptr);
            offer_ghost = ask_for_ghost && placement && placement->replay_eligible();
        }
    };
    const auto step = [&](RideActions keys, LiveAudio* sound = nullptr, RideAnnouncer* speaker = nullptr) {
        if (ride.frame().terminal()) return;
        script.apply(ride.frame().tick, keys, recover);
        if (recorder) recorder->record(ride.frame().tick, keys, recover);
        if (sound) sound->observe(*chase);
        // The original scene cycle visits the speaker before the rider groups.
        if (speaker) speaker->update();
        if (!field) ride.step(keys, recover);
        else if (accelerated) field->step(keys, recover, observe_rival);
        else field->step_live(keys, recover, observe_rival);
        // G 10085689/96 runs for a missed split too, before the finish tick is sampled.
        if (route_recorder && ride.frame().crossed_finish() && route_recorder->finish()) {
            const auto points = route_recorder->points();
            append_ai_route(*options.ai_route_project, route_key, points);
            saved_route_points = points.size();
        }
        if (board_snow) board_snow->step(ride);
        observe_ghosts();
        if (field ? !field->results().empty() : ride.frame().phase == RacePhase::finished) publish_result();
        recover = false;
        if (sound) sound->step();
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
                if (!ride.frame().terminal() && !players->disconnected(local_lane)) {
                    // A full queue must not consume relative motion or a jump edge.
                    if (!keys) keys = controls();
                    input = {*keys, recover};
                    script.apply(network->next_input(), input.keys, input.recover);
                }
                // A coasting rider still occupies a lockstep seat, but no
                // longer supplies rider controls to the committed input stream.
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
            if (moving && board_snow) board_snow->step(ride);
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
                        effects.snow->step_remote(remote, effects.visible);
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
            if (players->finished()) network->finish(players->checksum());
            else if (players->tick() % NetworkSession::check_interval == 0) network->check(players->checksum());
        }
        if (players->finished()) confirmed = network->confirmed();
        return advanced;
    };
    const auto advance_to_sample = [&] {
        if (network && accelerated) {
            network->loaded(players->checksum());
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
    if (!chase) {
        advance_to_sample();
        return finish();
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
    std::optional<LiveAudio> audio;
    std::optional<RideAnnouncer> announcer;
    std::optional<RideMusic> music;
    std::optional<RideMenu> menu;
    const auto prefix = menu_prefix(options.career_event, mode, network != nullptr);
    const bool restartable = prefix == "ARCADE" || prefix == "PRACTISE";
    std::optional<RiderModel> rider, guide_model;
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
    std::optional<ReplayHud> hud;
    std::array<std::optional<RiderEffects>, max_race_players> review_effects;
    std::optional<ResultReview> playback;
    const bool record_review = !network && !accelerated;
    if (record_review) ride.enable_review();
    view.load(game, ride.terrain(), directory, config, [&](const CourseSource& source, const CourseQuality& quality) {
        // G 1007a697 and 10083977: local Goofy rotates the loaded deck.
        // Network local (10094376) and remote (10085b53) both start unturned.
        rider.emplace(source, view.scene, ride.sampler(), ride.board_config(), options.goofy && !network);
        local_effects.load(source, view.scene, *rider, ride, quality.player_shadow,
                           appearance.tracks, appearance.powder, options.wind, true);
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
                rival.remote_rig.emplace(game, rival.ride.sampler().player_config(), ReplayAnimation{});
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
            // US 10129ed0 / EU 10129e30 switch the rider nodes and effects
            // together before movement. Use the field's gameplay decision,
            // not the separately selected presentation camera or frustum.
            observe_rival = [&](std::size_t lane, const LiveRide& other, bool visible) {
                auto& effects = rival_effects[lane];
                effects.visible = visible;
                if (effects.snow) effects.snow->step(other, visible);
            };
        }
        if (guide || !trials.empty()) {
            // G 1007ae41..56 uses roster entry zero for both ghost and board.
            const auto roster = read_settings(game.require("data/characters/player_types.txt"));
            const auto player = text(block(roster, "player"), "player_config_file");
            const auto board = first_board_config(game);
            const bool original_tracks = appearance.tracks == BoardTracks::original;
            if (original_tracks) ghost_cover = source.cover;
            if (guide) {
                guide_model.emplace(source, view.scene, guide_character(game, roster), board,
                                    std::move(guide->poses), glm::vec4(1, 1, 1, .6f));
                if (original_tracks)
                    guide_trails.emplace(source, view.scene, guide_model->recorded_sampler(), guide_model->board_half_extent());
            }
            for (std::size_t i = 0; i < trials.size(); ++i) {
                auto& model = ghosts[i].emplace(source, view.scene, player, board,
                                                std::move(trials[i].poses), trials[i].tint(trials.size()));
                if (original_tracks)
                    ghost_trails[i].emplace(source, view.scene, model.recorded_sampler(), model.board_half_extent());
            }
        }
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
            const bool show_records = clock_mode != HudTimeMode::solo && clock_mode != HudTimeMode::network &&
                                      clock_mode != HudTimeMode::practice;
            if (show_records && !book) book.emplace(game, config, options.record_book);
            hud.emplace(source, display_name.empty() ? std::string_view("Player") : display_name,
                        field ? &*field : nullptr, show_records ? &*book : nullptr, clock_mode);
        }
        if (!view.frame_limit) {
            // G 100dae78: even Practice picks its list from the weather's level flags.
            const auto* vars = find_setting(source.level, "Variable");
            const bool pipe = ride.uses_halfpipe() || (vars && number(vars->children, "stadion", 0));
            music.emplace(game, pipe, music_gain(), music_counters());
            if (const auto* speaker = find_setting(source.level, "Speaker"); speaker && tricks) {
                const float gain = voices_gain();
                if (gain > 0) try {
                    // G 10141be3 calls operator!=, not operator==. The original
                    // calls Alpine a quarter pipe and Village a half pipe.
                    const auto discipline = mode == CourseMode::BigAir ? "big_air" :
                                            directory.contains("/alpine/") ? "quarter_pipe" : "half_pipe";
                    auto character = text(read_settings(game.require(options.player)), "player_name");
                    announcer.emplace(game, text(speaker->children, "phrase_file"),
                                     text(speaker->children, "speaker_sample_dir"), std::move(character),
                                     discipline, gain);
                } catch (const std::runtime_error& error) {
                    std::cerr << "Announcer unavailable: " << error.what() << '\n';
                }
            }
            menu.emplace(source, prefix, restartable, music->can_change(), ask_for_ghost);
        }
    }, &ride.material_map());
    advance_to_sample();
    if (announcer && !ride.frame().tick) announcer->introduce();
    if (offer_ghost) menu->offer_ghost();

    SimulationClock clock;
    // G 1013feb5/10140569: outer course cycles since the last paint, not
    // committed rider ticks. A preseek positions scenery before the first
    // picture, without making the freshly opened flake box fall for an entire run.
    unsigned preseek = players ? players->tick() : ride.scene_tick();
    unsigned pending_cycles = 0;
    bool paused = !network && options.paused, quit = false, replay_results = false, replay_captions = false;
    bool shared_pause = false, pause_vote = false;
    FinishRunout runout;
    bool review_unavailable = false;
    const auto running_out = [&] {
        // B/E 426645 latches the completed rider's name even on a missed gate.
        // An automatic review is not a successful --record-replay export.
        const auto& frame = ride.frame();
        if (!automatic_replay || playback || offer_ghost || review_unavailable) return false;
        // A namesake can arm the host delay while the local rider still has control.
        if (field) return field->finish_pending();
        return frame.crossed_finish() && (options.record_replay.empty() || frame.phase == RacePhase::finished);
    };
    if (!view.frame_limit) {
        try {
            const bool spatial_audio = QSettings("boarderzone-native", "viewer").value(spatial_audio_key, true).toBool();
            audio.emplace(game, config, ride, options.player, field ? &*field : nullptr, players ? &*players : nullptr,
                          effects_gain(), voices_gain(), spatial_audio);
            if (paused) audio->sound.pause(true);
        } catch (const std::runtime_error& error) {
            audio.reset();
            std::cerr << "Rider audio unavailable: " << error.what() << '\n';
        }
    }
    if (network && !accelerated) network->loaded(players->checksum());
    // A restart reads the newly published DAT slots. The lock shifts only
    // this race's choices with their recordings, never the menu preferences.
    const auto refresh_ghosts = [&](unsigned inserted) {
        // A comparison set is either numbered, local or a single named replay.
        if (trials.empty() || !trials.front().numbered) return;
        const bool locked = read_course_defaults(game).lock_ghosts;
        std::size_t count = 0;
        for (const auto& trial : trials) {
            const auto slot = shifted_ghost_slot(trial.slot, inserted, locked);
            if (!slot) continue;
            const auto key = directory + "replays/replay_" + std::to_string(*slot) + ".dat";
            auto& next = trials[count];
            next = TimeTrial(book->ghost(game, *slot), false, *slot, key, true);
            clocks[count] = {*slot, ride.measure_ghost(next.path)};
            ++count;
        }
        trials.erase(trials.begin() + count, trials.end());
        for (std::size_t i = 0; i < count; ++i) {
            auto& model = *ghosts[i];
            model.replace_ghost(game, std::move(trials[i].poses), trials[i].tint(count));
            if (ghost_trails[i]) ghost_trails[i]->replace(model.recorded_sampler());
        }
        for (std::size_t i = count; i < ghosts.size(); ++i) {
            ghost_trails[i].reset();
            ghosts[i].reset();
        }
    };

    RideMouse mouse(view.display.window());
    RideKeyboard keyboard;
    std::optional<Gamepad> gamepad;
    if (!view.frame_limit) gamepad.emplace();
    const auto clear_controls = [&] {
        gamepad->clear_vibration();
        mouse.capture(false);
        keyboard.reset();
        if (announcer) announcer->stop();
        paused = false;
        recover = false;
        pose_dirty = true;
    };
    const auto start_review = [&] {
        clear_controls();
        if (playback) {
            playback->rewind();
            playback->controls.clear();
            camera.rewind_review(playback->target(), ride.sampler());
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
        auto& review = playback.emplace();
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
        camera.start_review(review.target(), ride.sampler());
        if (audio) audio->begin_review(camera, review.sources());
    };
    const auto retry = [&] {
        clear_controls();
        playback.reset();
        runout = {};
        review_unavailable = replay_results = replay_captions = false;
        if (hud) hud->clear_results();
        completed.reset();
        field_crossing.reset();
        if (entry && options.time_attack) {
            if (entry->contains("slot")) refresh_ghosts(entry->at("slot").get<unsigned>());
            scores = book->clocks();
            record = time_attack_target(scores);
            ride.set_time_attack_target(record.back());
        }
        entry.reset();
        placement.reset();
        script.reset();
        if (recorder) recorder->reset();
        if (route_recorder && !saved_route_points) *route_recorder = RouteRecorder{};
        if (field) field->restart();
        else ride.restart();
        if (audio) audio->reset();
        if (board_snow) board_snow->reset();
        if (guide) guide->restart(false);
        if (guide_trails) guide_trails->restart(false);
        for (std::size_t i = 0; i < trials.size(); ++i) {
            trials[i].restart(false);
            if (ghost_trails[i]) ghost_trails[i]->restart(false);
        }
        for (auto& effects : rival_effects) {
            effects.visible = true;
            if (effects.snow) effects.snow->reset();
        }
        camera.reset(ride);
        clock = {};
    };
    const auto can_restart = [&] {
        return restartable && !(completed && (!options.record_ride.empty() || !options.record_replay.empty()));
    };
    const auto menu_state = [&] {
        return RideMenuState{.replaying = playback.has_value(), .terminal = ride.frame().terminal(),
                             .running_out = running_out()};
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
            return;
        }
        if (action == "ID_IN_GAME_NEXT_MUSIC" || action == "ID_IN_GAME_PREV_MUSIC") {
            music->change(action == "ID_IN_GAME_NEXT_MUSIC" ? 1 : -1);
            return;
        }
        if (action == "ID_IN_GAME_RESTART") retry();
        else if (action == "ID_IN_GAME_RETURN_PLAYER_TO_TRACK") recover = true;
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
    const auto device = view.frame_limit || !commands.empty() ? ControlDevice::keyboard : selected_control_device(game);
    const auto other_controls = [&]() -> std::optional<RideActions> {
        if (device == ControlDevice::mouse) return mouse.actions();
        if (menu->visible()) return RideActions{};
        const bool focused = SDL_GetKeyboardFocus() == view.display.window();
        if (device == ControlDevice::joystick) {
            if (const auto actions = gamepad->actions(focused)) {
                if (focused) keyboard.synchronize();
                return actions;
            }
        }
        if (!focused) return RideActions{};
        return std::nullopt;
    };
    const auto network_controls = [&] {
        if (const auto actions = other_controls()) return *actions;
        return keyboard.actions(SDL_GetTicksNS());
    };
    const auto capture_mouse = [&] {
        if (device == ControlDevice::mouse)
            mouse.capture(!paused && !shared_pause && !playback && !menu->visible() &&
                          (!ride.frame().terminal() || running_out()) &&
                          SDL_GetKeyboardFocus() == view.display.window());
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
        if (!hold && SDL_GetKeyboardFocus() == view.display.window()) keyboard.synchronize();
        else keyboard.reset();
        if (audio) audio->sound.pause_network(hold);
        // Deliberately keep any explicit recovery until a slot can accept it.
        return true;
    };
    auto previous = Clock::now();
    while (!quit) {
        if (!view.frame_limit) {
            music->update();
            bool reset_time = paused;
            SDL_Event event;
            while (!quit && SDL_PollEvent(&event)) {
                if ((event.type == SDL_EVENT_WINDOW_FOCUS_LOST || event.type == SDL_EVENT_WINDOW_FOCUS_GAINED ||
                     event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) &&
                    event.window.windowID != SDL_GetWindowID(view.display.window())) continue;
                if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
                    quit = true;
                    break;
                }
                if (event.type == SDL_EVENT_KEYMAP_CHANGED) keyboard.resolve();
                if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
                    gamepad->clear_vibration();
                    mouse.capture(false);
                    keyboard.reset();
                }
                if (event.type == SDL_EVENT_WINDOW_FOCUS_GAINED) keyboard.synchronize();
                if (event.type == SDL_EVENT_KEY_DOWN && event.key.repeat) continue;
                if ((event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) &&
                    device != ControlDevice::mouse && !playback && !paused && !shared_pause && !menu->visible())
                    keyboard.enqueue(event.key);
                using Screen = Gamepad::Screen;
                const auto screen = menu->visible() ? Screen::menu :
                                    playback ? Screen::replay : ride.frame().terminal() ? Screen::finish : Screen::ride;
                const auto command = gamepad->navigation(event, screen);
                if (command != SDLK_UNKNOWN) {
                    if (SDL_GetKeyboardFocus() != view.display.window()) continue;
                    event = {};
                    event.type = SDL_EVENT_KEY_DOWN;
                    event.key.key = command;
                }
                if (menu->visible()) {
                    if (mouse.stale_menu_button(event)) continue;
                    scale_pointer(event, view.display.window());
                    const auto choice = menu->input(event, view.width, view.height);
                    if (!choice.empty()) keyboard.synchronize();
                    handle_choice(choice);
                    if (network) vote_for_menu();
                    else reset_time = true;
                    continue;
                }
                if (event.type != SDL_EVENT_KEY_DOWN) continue;
                const bool use_bindings = command == SDLK_UNKNOWN && !playback && !ride.frame().terminal() &&
                                          device != ControlDevice::mouse;
                const auto shortcut = use_bindings ? keyboard.shortcut(event.key) : event.key.key;
                switch (shortcut) {
                case SDLK_ESCAPE:
                case SDLK_BACKSPACE:
                case SDLK_LCTRL:
                case SDLK_RCTRL:
                    if (!menu->open_for_shortcut(shortcut, menu_state(), can_restart())) {
                        if (shortcut == SDLK_BACKSPACE) recover = true;
                        break;
                    }
                    gamepad->clear_vibration();
                    mouse.capture(false);
                    if (!network) {
                        paused = true;
                        if (audio) audio->sound.pause(true);
                    } else vote_for_menu();
                    break;
                case SDLK_RETURN:
                    if (network || review_unavailable || (!playback && !ride.frame().terminal()) ||
                        (field && field->finish_pending())) break;
                    start_review();
                    clock = {};
                    if (audio) audio->sound.pause(false);
                    reset_time = true;
                    break;
                case SDLK_MINUS:
                case SDLK_EQUALS:
                    if (playback) playback->controls.push_back(shortcut);
                    break;
                case SDLK_SPACE:
                    if (network) break;
                    if (playback) {
                        replay_results = !replay_results;
                        replay_captions = false;
                        break;
                    }
                    if (ride.frame().terminal()) break;
                    paused = !paused;
                    if (paused) gamepad->clear_vibration();
                    keyboard.synchronize();
                    if (audio) audio->sound.pause(paused);
                    reset_time = true;
                    break;
                case SDLK_C:
                case SDLK_F1:
                case SDLK_F2: {
                    if (playback && shortcut == SDLK_C) {
                        if (!(event.key.mod & SDL_KMOD_CTRL)) playback->controls.push_back(shortcut);
                        break;
                    }
                    if (shortcut != SDLK_C && camera.shot) break;
                    const auto next = shortcut == SDLK_C
                        ? (camera.selected + 1) % (camera.cameras.size() + camera.head.has_value())
                        : camera.step_view(shortcut == SDLK_F1);
                    if (next == camera.selected) break;
                    camera.change_view(next);
                    if (!camera.shot) {
                        camera.director.reset();
                        if (playback) camera.refresh_review(playback->target(), ride.sampler());
                        else camera.refresh(ride);
                        pose_dirty = true;
                    }
                    break;
                }
                case SDLK_R:
                    if (!can_restart()) break;
                    retry();
                    if (audio) audio->sound.pause(false);
                    reset_time = true;
                    break;
                default: break;
                }
            }
            if (quit) break;
            const bool was_running = started && !shared_pause;
            if (network) {
                if (!players->finished()) {
                    // Poll even before a tick comes due or while the clock is held.
                    started = network->racing();
                    vote_for_menu(); // also casts a vote for a page already open at RaceStart
                }
                synchronize_pause();
            }
            capture_mouse();
            auto* output = device == ControlDevice::joystick && options.ride_script.empty() &&
                           !paused && !shared_pause && !menu->visible() && !playback &&
                           SDL_GetKeyboardFocus() == view.display.window() ? &*gamepad : nullptr;
            if (!output) gamepad->clear_vibration();
            if (announcer) announcer->pause(paused || shared_pause);
            const auto now = Clock::now();
            if (network) {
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
                    const auto other = playback ? RideActions{} : other_controls();
                    const auto frame_time = other ? 0 : SDL_GetTicksNS();
                    for (int i = 0; i < batch.dispatches; ++i) {
                        if (playback) {
                            playback->step(camera, audio ? &*audio : nullptr, ghost_cover);
                            pose_dirty = true;
                            continue;
                        }
                        // 425d05 samples at the start of each tick. Use the
                        // uncapped age so a stall doesn't backdate fresh input.
                        const auto age = (batch.remainder + SimulationClock::tick * (batch.due_ticks - i)).count();
                        const auto keys = other ? *other :
                            keyboard.actions(frame_time - std::min<Uint64>(frame_time, age));
                        if (running_out() && ride.frame().crossed_finish()) {
                            // Preserve the human crossing. Field standings must still wait
                            // for the remaining real dispatches, even with no rivals left.
                            if (field) {
                                if (!field_crossing) field_crossing = ride.report();
                            } else if (!completed) completed = finish();
                            if (audio) audio->observe(camera, true);
                            if (announcer) announcer->update();
                            if (field) field->step_live(keys, false, observe_rival);
                            else ride.ride_out(keys);
                            if (board_snow) board_snow->step(ride);
                            observe_ghosts();
                            if (audio) audio->step(true);
                            camera.follow(ride);
                            pose_dirty = true;
                        } else {
                            if (ride.frame().terminal()) {
                                if (announcer) announcer->update();
                                break;
                            }
                            step(keys, audio ? &*audio : nullptr, announcer ? &*announcer : nullptr);
                            local_vibration(output);
                            if (offer_ghost) {
                                mouse.capture(false);
                                menu->offer_ghost();
                            }
                            if (audio && ride.frame().terminal() && !automatic_replay) audio->sound.stop_board();
                        }
                        if (announcer) announcer->submit(ride.speech(), ride.scene_tick());
                        // B 42668b reads the preceding paint. The host continues
                        // the rest of this batch in replay, without live controls.
                        if (running_out() && runout.replay_due()) {
                            if (field) {
                                field->resolve_live();
                                publish_result();
                                if (hud) hud->capture_results(ride.frame(), 0, false);
                            }
                            start_review();
                        }
                    }
                    if (running_out()) runout.painted(batch);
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
            playback->prepare(view.scene, pose.eye, camera.first_person());
            pose_dirty = false;
        } else if (pose_dirty || resized || (players && previous_eye != pose.eye)) {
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
                    other.prepared = other.model.prepare_remote(*other.remote_rig, remote, view.scene);
                    effects.shadow.prepare_remote(view.scene, pose.eye, *other.remote_rig, remote);
                    continue;
                }
                effects.shadow.hide();
                if (!visible(other)) continue;
                other.model.prepare(other.ride, view.scene);
                effects.shadow.prepare(view.scene, pose.eye, other.ride);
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
        // Snow and banners use the effective rate at Paint, even if the
        // observer changed it or the rider stopped inside this batch.
        SceneryTime time{scene_tick, false, preseek + pending_cycles, playback ? playback->clock.rate() : 1.f};
        if (!view.begin(pose, time)) continue;
        time.cycles = pending_cycles;
        preseek = pending_cycles = 0;
        if (!camera.first_person() && (!playback || playback->target().visible)) view.draw_rider(*rider);
        for (int i = 0; i < rival_count; ++i) {
            const auto& other = *rivals[i];
            if (playback ? playback->frames[i + 1]->visible : visible(other)) view.draw_rider(other.model);
        }
        for (std::size_t i = 0; i < trials.size(); ++i)
            if (trials[i].visible()) view.draw_rider(*ghosts[i]);
        if (guide && guide->visible()) view.draw_rider(*guide_model);
        local_effects.draw(view);
        for (int i = 0; i < rival_count; ++i) {
            const auto lane = rivals[i]->lane;
            if (!players || !players->disconnected(lane)) effects_for(i).draw(view);
        }
        for (auto& marks : ghost_trails)
            if (marks) marks->draw(*view.display.renderer);
        if (guide_trails) guide_trails->draw(*view.display.renderer);
        view.weather(ride.terrain(), time);
        std::string_view status;
        if (players) {
            if (players->finished()) status = confirmed ? "Results" : "Syncing results";
            else if (!started || frame.terminal()) status = "Waiting for riders";
        } else if (review_unavailable) status = "Replay unavailable   Esc: Menu";
        else if (frame.terminal() && !running_out() && !can_restart()) status = "Enter: Replay   Esc: Menu";
        if (hud && !playback && frame.terminal() && !network && (!field || !field->results().empty())) {
            const bool published = entry && entry->contains("place");
            const unsigned place = placement ? placement->position :
                                   tricks && published ? entry->at("place").get<unsigned>() : 0;
            hud->capture_results(frame, place, published);
        }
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
        view.present();
        if (confirmed || (view.frame_limit && view.frames == view.frame_limit)) break;
        if (!network && (paused || (!playback && frame.terminal() && !running_out()))) SDL_WaitEventTimeout(nullptr, 50);
    }
    if (gamepad) gamepad->clear_vibration();
    auto report = completed ? std::move(*completed) : finish();
    view.finish(report);
    if (!menu_action.empty()) report["menu_action"] = menu_action;
    if (music) {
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
