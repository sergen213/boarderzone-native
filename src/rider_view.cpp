#include "rider_view.hpp"
#include "enhanced_art.hpp"
#include "frame_pacer.hpp"
#include "pose.hpp"
#include "rider_model.hpp"

#include <SDL3/SDL.h>
#include <glm/ext/matrix_transform.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>

namespace boarder {
nlohmann::json animate_rider(SDL_Window* window, render::IRenderer& renderer,
                             const Installation& game, const ViewOptions& options) {
    const auto detail = original_course_quality(game, options.original_graphics);
    TextureLibrary textures(game, renderer, detail.textures, detail.enable_mipmaps(), options.quality.anisotropy > 1,
                            use_enhanced_art(options.quality, options.skip_art_pack) ? ArtPack::load() : ArtPack{});
    RiderModel rider(game, renderer, textures, options.player, options.animation, options.board);
    auto art_pack_resources = std::move(textures).take_art_pack_resources();
    const double duration = rider.duration();
    if (!(duration > 0)) throw std::runtime_error("No animation time range");
    double seconds = std::min(duration, options.seconds);
    bool paused = options.paused;
    const bool capture = !options.capture.empty();
    float yaw = 0.42f, elevation = 0.13f, distance = 3.4f;
    auto previous = std::chrono::steady_clock::now();
    bool stopping = false;
    std::optional<RecordedPreviewPose> recorded_pose;
    int width = 0, height = 0;
    render::SceneParams scene;
    scene.sun.direction = glm::normalize(glm::vec3(0.5f, 1.0f, 0.65f));
    scene.sun.color = glm::vec3(0.65f);
    scene.ambient = glm::vec3(0.55f);
    scene.shadows = false;
    FramePacer pacer(options.frame_limit_fps);
    while (!stopping) {
        if (!capture) {
            pacer.wait();
            const auto now = std::chrono::steady_clock::now();
            if (!paused) seconds = std::fmod(seconds + std::chrono::duration<double>(now - previous).count() * options.speed, duration);
            previous = now;
            SDL_Event event;
            while (SDL_PollEvent(&event)) {
                if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) stopping = true;
                if (event.type == SDL_EVENT_MOUSE_MOTION && (event.motion.state & SDL_BUTTON_LMASK)) {
                    yaw += event.motion.xrel * 0.008f;
                    elevation = std::clamp(elevation - event.motion.yrel * 0.008f, -1.5f, 1.5f);
                }
                if (event.type == SDL_EVENT_MOUSE_WHEEL)
                    distance = std::clamp(distance - event.wheel.y * 0.25f, 0.45f, 15.f);
                if (event.type != SDL_EVENT_KEY_DOWN) continue;
                switch (event.key.key) {
                case SDLK_ESCAPE: stopping = true; break;
                case SDLK_SPACE: if (!event.key.repeat) paused = !paused; break;
                case SDLK_HOME: seconds = 0; paused = true; break;
                case SDLK_END: seconds = duration; paused = true; break;
                case SDLK_LEFT: case SDLK_RIGHT:
                    seconds = std::clamp(seconds + (event.key.key == SDLK_LEFT ? -0.01 : 0.01), 0.0, duration);
                    paused = true;
                    break;
                default: break;
                }
            }
            if (stopping) break;
        }
        if (!SDL_GetWindowSizeInPixels(window, &width, &height)) throw std::runtime_error(SDL_GetError());
        if (width <= 0 || height <= 0 || !renderer.beginFrame({0.07f, 0.135f, 0.185f, 1.f})) {
            if (renderer.deviceLost()) throw std::runtime_error("Renderer lost the graphics device");
            if (capture) throw std::runtime_error("Cannot begin hidden rider frame");
            SDL_Delay(16);
            continue;
        }
        const glm::vec3 center(0, -0.83f, 0);
        const float horizontal = std::cos(elevation);
        scene.cameraPosition = center + distance * glm::vec3(horizontal * std::sin(yaw), -std::sin(elevation),
                                                              -horizontal * std::cos(yaw));
        scene.view = glm::lookAtRH(scene.cameraPosition, center, glm::vec3(0, -1, 0));
        scene.projection = projection(width, height, options.vertical_fov);
        recorded_pose = rider.prepare_preview(seconds);
        renderer.setScene(scene);
        rider.draw();
        renderer.endFrame();
        if (renderer.deviceLost()) throw std::runtime_error("Renderer lost the graphics device");
        if (capture) break;
        if (paused) SDL_WaitEventTimeout(nullptr, 50);
    }
    const auto stats = renderer.stats();
    nlohmann::json report{{"player", options.player}, {"animation", options.animation}, {"board", options.board},
                          {"seconds", seconds}, {"duration", duration}, {"width", width}, {"height", height},
                          {"renderer", render::backendName(renderer.backend())}, {"device", renderer.capabilities().deviceName},
                          {"draw_calls", stats.drawCalls}, {"triangles", stats.triangles}};
    report["art_pack_textures"] = art_pack_resources.size();
    report["art_pack_resources"] = std::move(art_pack_resources);
    if (recorded_pose) {
        const auto [current, next, fraction] = recorded_pose->pair;
        const auto& sampler = rider.recorded_sampler();
        const auto& first = sampler.recorded_animation(current);
        const auto& last = sampler.recorded_animation(next);
        const bool blend_tree = fraction != 0 && first.flip_output_z == last.flip_output_z;
        // Leg inputs still interpolate across a flip, independently of the clip tree.
        const auto interpolate = [fraction](double a, double b) { return std::lerp(a, b, double(fraction)); };
        report["recorded_pose"] = {
            {"space", "rider_local"}, {"current_sample", current}, {"next_sample", next}, {"fraction", fraction},
            {"flip_output_z", recorded_pose->flip_output_z}, {"clip_tree", blend_tree ? "blend" : "destination"},
            {"leg_adjustment", {{"left", interpolate(first.left_leg_adjustment, last.left_leg_adjustment)},
                                {"right", interpolate(first.right_leg_adjustment, last.right_leg_adjustment)}}},
        };
    }
    return report;
}
} // namespace boarder
