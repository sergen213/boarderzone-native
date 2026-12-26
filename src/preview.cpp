#include "surrender/hx.hpp"

#include <SDL3/SDL.h>
#include <glm/glm.hpp>
#include <glm/ext/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iterator>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace boarder {
namespace {

[[noreturn]] void video_error(const std::string& operation) {
    throw std::runtime_error(operation + ": " + SDL_GetError());
}

struct Video {
    Video() {
        if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) video_error("Cannot initialize SDL video");
    }
    ~Video() { SDL_QuitSubSystem(SDL_INIT_VIDEO); }
};

glm::dvec3 point(const surrender::Position& p) {
    return {p[0], p[1], p[2]};
}

// Keep the relative positions of the raw meshes. Do the fit in double so
// subtraction and squaring cannot overflow even at the limits of HX floats.
void fit(surrender::Database& model, const std::filesystem::path& path) {
    glm::dvec3 low(std::numeric_limits<double>::max()), high = -low;
    for (const auto& mesh : model.meshes) {
        if (mesh.triangles.empty()) continue;
        for (const auto& p : mesh.positions) {
            low = glm::min(low, point(p));
            high = glm::max(high, point(p));
        }
    }
    const auto center = (low + high) * 0.5;
    double radius_squared = 0;
    for (const auto& mesh : model.meshes) {
        if (mesh.triangles.empty()) continue;
        for (const auto& p : mesh.positions) {
            const auto offset = point(p) - center;
            radius_squared = std::max(radius_squared, glm::dot(offset, offset));
        }
    }
    if (radius_squared == 0) throw std::runtime_error(path.string() + ": no HX triangles with spatial extent");
    const double scale = 1.0 / std::sqrt(radius_squared);
    for (auto& mesh : model.meshes) {
        if (mesh.triangles.empty()) continue;
        for (auto& p : mesh.positions) {
            const glm::vec3 v((point(p) - center) * scale);
            p = {v.x, v.y, v.z};
        }
    }
}

struct View {
    float yaw = 0.55f, pitch = 0.35f, zoom = 1.0f;
    bool spinning = true;

    bool handle(const SDL_Event& event) {
        switch (event.type) {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            return false;
        case SDL_EVENT_KEY_DOWN:
            if (event.key.repeat) break;
            if (event.key.key == SDLK_ESCAPE) return false;
            if (event.key.key == SDLK_SPACE) spinning = !spinning;
            if (event.key.key == SDLK_R) *this = View{};
            break;
        case SDL_EVENT_MOUSE_MOTION:
            if (event.motion.state & SDL_BUTTON_LMASK) {
                spinning = false;
                yaw += event.motion.xrel * 0.01f;
                pitch += event.motion.yrel * 0.01f;
            }
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            zoom = std::clamp(zoom * std::exp2(event.wheel.y * 0.2f), 0.1f, 16.0f);
            break;
        }
        return true;
    }
};

struct Raster {
    SDL_Surface& surface;
    float* depth;

    Uint32* row(int y) const {
        return reinterpret_cast<Uint32*>(static_cast<Uint8*>(surface.pixels) + std::size_t(y) * surface.pitch);
    }

    void triangle(glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 tint) const {
        const auto ab = b - a, ac = c - a;
        const auto normal = glm::cross(ab, ac);
        if (normal.z == 0) return;
        const auto low = glm::min(a, glm::min(b, c));
        const auto high = glm::max(a, glm::max(b, c));
        const int left = std::max(0, int(std::ceil(low.x))), right = std::min(surface.w - 1, int(std::floor(high.x)));
        const int top = std::max(0, int(std::ceil(low.y))), bottom = std::min(surface.h - 1, int(std::floor(high.y)));
        if (left > right || top > bottom) return;

        // Two-sided lighting: do not assume a winding convention for HX.
        const glm::vec3 light(-0.36f, -0.48f, 0.8f);
        tint *= 0.32f + 0.68f * std::abs(glm::dot(glm::normalize(normal), light));
        const Uint32 color = 0xff000000u | (Uint32(tint.r) << 16) | (Uint32(tint.g) << 8) | Uint32(tint.b);
        const float inverse_area = 1.0f / normal.z;
        for (int y = top; y <= bottom; ++y) {
            auto* pixels = row(y);
            auto* z = depth + std::size_t(y) * surface.w;
            const float dy = float(y) - a.y;
            for (int x = left; x <= right; ++x) {
                const float dx = float(x) - a.x;
                const float u = (dx * ac.y - dy * ac.x) * inverse_area;
                const float v = (dy * ab.x - dx * ab.y) * inverse_area;
                if (u < 0 || v < 0 || u + v > 1) continue;
                const float distance = a.z + u * ab.z + v * ac.z;
                if (distance > z[x]) {
                    z[x] = distance;
                    pixels[x] = color;
                }
            }
        }
    }
};

struct Frame {
    std::unique_ptr<SDL_Texture, decltype(&SDL_DestroyTexture)> texture{nullptr, SDL_DestroyTexture};
    std::vector<float> depth;
    std::vector<glm::vec3> projected;

    explicit Frame(const surrender::Database& model) {
        std::size_t capacity = 0;
        for (const auto& mesh : model.meshes)
            if (!mesh.triangles.empty()) capacity = std::max(capacity, mesh.positions.size());
        projected.resize(capacity);
    }

    void draw(SDL_Renderer* renderer, const surrender::Database& model, const View& view) {
        int width, height;
        if (!SDL_GetRenderOutputSize(renderer, &width, &height)) video_error("Cannot query preview dimensions");
        if (width <= 0 || height <= 0) throw std::runtime_error("Preview has no drawable area");
        if (!texture || texture->w != width || texture->h != height) {
            texture.reset(SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
                                            width, height));
            if (!texture) video_error("Cannot create preview texture");
            if (!SDL_SetTextureBlendMode(texture.get(), SDL_BLENDMODE_NONE)) video_error("Cannot set preview blend mode");
        }
        depth.assign(std::size_t(width) * height, -std::numeric_limits<float>::infinity());
        SDL_Surface* surface;
        if (!SDL_LockTextureToSurface(texture.get(), nullptr, &surface)) video_error("Cannot lock preview texture");
        const Raster raster{*surface, depth.data()};
        for (int y = 0; y < height; ++y) std::fill_n(raster.row(y), width, 0xff101b2bu);

        const auto tilt = glm::rotate(glm::mat4(1.0f), view.pitch, glm::vec3(1, 0, 0));
        const glm::mat3 rotation(glm::rotate(tilt, view.yaw, glm::vec3(0, 1, 0)));
        const float scale = 0.46f * float(std::min(width, height)) * view.zoom;
        const glm::vec3 center(0.5f * float(width - 1), 0.5f * float(height - 1), 0);
        const glm::vec3 colors[] = {{141, 212, 250}, {252, 186, 92}, {106, 226, 186}, {225, 166, 246}};
        std::size_t index = 0;
        for (const auto& mesh : model.meshes) {
            if (mesh.triangles.empty()) continue;
            const auto tint = colors[index++ % std::size(colors)];
            for (std::size_t i = 0; i < mesh.positions.size(); ++i) {
                const auto& p = mesh.positions[i];
                const auto rotated = rotation * glm::vec3(p[0], p[1], p[2]);
                projected[i] = center + rotated * glm::vec3(scale, -scale, scale);
            }
            for (const auto& [a, b, c] : mesh.triangles)
                raster.triangle(projected[a], projected[b], projected[c], tint);
        }
        SDL_UnlockTexture(texture.get());
        if (!SDL_RenderTexture(renderer, texture.get(), nullptr, nullptr)) video_error("Cannot draw preview");
    }
};

void save_frame(SDL_Renderer* renderer, const std::filesystem::path& path) {
    std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> pixels(SDL_RenderReadPixels(renderer, nullptr),
                                                                     SDL_DestroySurface);
    if (!pixels) video_error("Cannot read preview pixels");
    auto* output = SDL_IOFromFile(path.c_str(), "wbx");
    if (!output) video_error("Cannot create new capture " + path.string());
    if (!SDL_SaveBMP_IO(pixels.get(), output, true)) video_error("Cannot write BMP " + path.string());
}

} // namespace

void preview_mesh(const std::filesystem::path& path, const std::string& renderer,
                  const std::filesystem::path& capture) {
    auto model = surrender::load_hx(path);
    fit(model, path);
    Video video;
    const auto title = "HX preview: " + path.filename().string() + "  |  Drag to rotate, scroll to zoom, Space to pause, R to reset";
    const SDL_WindowFlags flags = capture.empty() ? SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY : SDL_WINDOW_HIDDEN;
    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window(
        SDL_CreateWindow(title.c_str(), 960, 640, flags), SDL_DestroyWindow);
    if (!window) video_error("Cannot open preview window");
    std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> display(
        SDL_CreateRenderer(window.get(), renderer.empty() ? nullptr : renderer.c_str()), SDL_DestroyRenderer);
    if (!display) video_error("Cannot create SDL renderer " + (renderer.empty() ? "(automatic)" : renderer));

    Frame frame(model);
    View view;
    if (!capture.empty()) {
        frame.draw(display.get(), model, view);
        save_frame(display.get(), capture);
        return;
    }

    constexpr Uint64 interval = 1'000'000'000 / 60;
    for (;;) {
        const auto start = SDL_GetTicksNS();
        SDL_Event event;
        while (SDL_PollEvent(&event)) if (!view.handle(event)) return;
        const bool minimized = SDL_GetWindowFlags(window.get()) & SDL_WINDOW_MINIMIZED;
        if (!minimized) {
            frame.draw(display.get(), model, view);
            if (!SDL_RenderPresent(display.get())) video_error("Cannot present preview");
        }
        if (!view.spinning || minimized) {
            if (!SDL_WaitEvent(&event)) video_error("Cannot wait for preview input");
            if (!view.handle(event)) return;
        } else {
            const auto elapsed = SDL_GetTicksNS() - start;
            if (elapsed < interval) SDL_DelayNS(interval - elapsed);
            const float seconds = float(SDL_GetTicksNS() - start) * 1.0e-9f;
            view.yaw = std::remainder(view.yaw + 0.4f * seconds, glm::radians(360.0f));
        }
    }
}

} // namespace boarder
