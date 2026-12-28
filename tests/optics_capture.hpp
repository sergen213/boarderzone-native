#pragma once

#include "render/renderer.h"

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
    void updateTexture(hr::render::TextureHandle, std::span<const std::uint8_t>) override { unexpected(); }
    void destroyTexture(hr::render::TextureHandle) override { unexpected(); }
    void updateMesh(hr::render::MeshHandle, std::span<const hr::render::Vertex>,
                    std::span<const std::uint32_t>) override { unexpected(); }
    void destroyMesh(hr::render::MeshHandle) override { unexpected(); }
    bool beginFrame(const glm::vec4&) override { unexpected(); }
    void setViewport(const hr::render::Rect&) override { unexpected(); }
    void setScene(const hr::render::SceneParams&) override { unexpected(); }
    void setCanvas(glm::vec2, const hr::render::Rect&) override { unexpected(); }
    void sprite(const hr::render::Sprite&) override { unexpected(); }
    void endFrame() override { unexpected(); }
    bool readback(std::vector<std::uint8_t>&, int&, int&) override { unexpected(); }
    void resize(int, int) override { unexpected(); }
    void setVsync(bool) override { unexpected(); }
    hr::render::FrameStats stats() const override { unexpected(); }
    hr::render::RendererProfile profile() const override { unexpected(); }
    bool deviceLost() const override { unexpected(); }
};
} // namespace boarder
