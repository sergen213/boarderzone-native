#pragma once

#include "render/renderer.h"

#include <algorithm>
#include <stdexcept>
#include <vector>

namespace boarder {
// Record the data before the renderer's borrowed upload spans expire. As in
// the game, handle zero means no texture and is never an uploaded resource.
class OpticsCapture final : public hr::render::IRenderer {
    [[noreturn]] static void unexpected() { throw std::runtime_error("Unexpected optics renderer operation"); }
public:
    struct Upload {
        int width, height;
        hr::render::Filter filter;
        bool generateMips;
        std::vector<std::uint8_t> rgba;
        int updated_rows = 0;
    };
    std::vector<Upload> textures;
    std::vector<std::vector<hr::render::Vertex>> meshes;
    std::vector<hr::render::DrawItem> draws;

    hr::render::TextureHandle createTexture(const hr::render::TextureDesc& desc) override {
        textures.push_back({int(desc.width), int(desc.height), desc.filter, desc.generateMips,
                            {desc.pixels.begin(), desc.pixels.end()}});
        return hr::render::TextureHandle(textures.size());
    }
    hr::render::MeshHandle createMesh(const hr::render::MeshDesc& desc) override {
        meshes.emplace_back(desc.vertices.begin(), desc.vertices.end());
        return hr::render::MeshHandle(meshes.size());
    }
    void draw(const hr::render::DrawItem& item) override { draws.push_back(item); }

    hr::render::Backend backend() const override { unexpected(); }
    const hr::render::Capabilities& capabilities() const override { unexpected(); }
    void updateTexture(hr::render::TextureHandle handle, std::span<const std::uint8_t> rgba) override {
        auto& upload = textures.at(handle - 1);
        if (rgba.size() != upload.rgba.size()) unexpected();
        std::copy(rgba.begin(), rgba.end(), upload.rgba.begin());
    }
    void updateTextureRows(hr::render::TextureHandle handle, std::span<const std::uint8_t> rgba,
                           std::uint32_t first, std::uint32_t count) override {
        auto& upload = textures.at(handle - 1);
        const auto height = unsigned(upload.height);
        if (rgba.size() != upload.rgba.size() || !count || first >= height || count > height - first) unexpected();
        const auto stride = 4 * std::size_t(upload.width);
        std::copy_n(rgba.data() + first * stride, count * stride, upload.rgba.data() + first * stride);
        if (!std::ranges::equal(upload.rgba, rgba))
            throw std::runtime_error("Partial upload left stale texels outside the updated rows");
        upload.updated_rows = int(count);
    }
    void destroyTexture(hr::render::TextureHandle) override { unexpected(); }
    void updateMesh(hr::render::MeshHandle handle, std::span<const hr::render::Vertex> vertices,
                    std::span<const std::uint32_t>) override {
        meshes.at(handle - 1).assign(vertices.begin(), vertices.end());
    }
    void destroyMesh(hr::render::MeshHandle) override { unexpected(); }
    bool beginFrame(const glm::vec4&) override { unexpected(); }
    void setViewport(const hr::render::Rect&) override { unexpected(); }
    void setScene(const hr::render::SceneParams&) override { unexpected(); }
    void setCanvas(glm::vec2, const hr::render::Rect&) override { unexpected(); }
    void sprite(const hr::render::Sprite&) override { unexpected(); }
    void endFrame(hr::render::FrameSync) override { unexpected(); }
    bool readback(std::vector<std::uint8_t>&, int&, int&) override { unexpected(); }
    void resize(int, int) override { unexpected(); }
    void setVsync(bool) override { unexpected(); }
    hr::render::FrameStats stats() const override { unexpected(); }
    hr::render::RendererProfile profile() const override { unexpected(); }
    bool deviceLost() const override { unexpected(); }
};
} // namespace boarder
