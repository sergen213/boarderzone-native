#include "snow_field.hpp"
#include "workspace.hpp"
#include "world.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
namespace fs = std::filesystem;
using Pixel = std::array<std::uint8_t, 4>;

void require(bool condition, const char* reason) {
    if (!condition) throw std::runtime_error(reason);
}

void write_tga(const fs::path& path, std::uint8_t width, std::uint8_t height, std::span<const Pixel> pixels) {
    const std::array<std::uint8_t, 18> header{0,0,2,0,0,0,0,0,0,0,0,0,width,0,height,0,32,0x28};
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(header.data()), header.size());
    for (const auto& [r, g, b, a] : pixels) {
        const Pixel bgra{b, g, r, a};
        out.write(reinterpret_cast<const char*>(bgra.data()), bgra.size());
    }
    require(bool(out), "Cannot write texture fixture");
}

class TextureUploads final : public render::IRenderer {
    [[noreturn]] static void unexpected() { throw std::runtime_error("Unexpected texture fixture operation"); }
public:
    struct Upload {
        std::uint32_t width, height;
        bool mipmaps;
        render::Filter filter;
        std::vector<std::uint8_t> rgba;
        Pixel pixel(unsigned x, unsigned y) const {
            const auto offset = (std::size_t(y) * width + x) * 4;
            return {rgba.at(offset), rgba.at(offset + 1), rgba.at(offset + 2), rgba.at(offset + 3)};
        }
    };
    const Upload& at(render::TextureHandle handle) const { return uploads_.at(handle - 1); }
    render::TextureHandle createTexture(const render::TextureDesc& desc) override {
        uploads_.push_back({desc.width, desc.height, desc.generateMips, desc.filter, {desc.pixels.begin(), desc.pixels.end()}});
        return render::TextureHandle(uploads_.size());
    }
    render::Backend backend() const override { unexpected(); }
    const render::Capabilities& capabilities() const override { unexpected(); }
    void updateTexture(render::TextureHandle, std::span<const std::uint8_t>) override { unexpected(); }
    void destroyTexture(render::TextureHandle) override { unexpected(); }
    render::MeshHandle createMesh(const render::MeshDesc&) override { unexpected(); }
    void updateMesh(render::MeshHandle, std::span<const render::Vertex>, std::span<const std::uint32_t>) override { unexpected(); }
    void destroyMesh(render::MeshHandle) override { unexpected(); }
    bool beginFrame(const glm::vec4&) override { unexpected(); }
    void setViewport(const render::Rect&) override { unexpected(); }
    void setScene(const render::SceneParams&) override { unexpected(); }
    void draw(const render::DrawItem&) override { unexpected(); }
    void setCanvas(glm::vec2, const render::Rect&) override { unexpected(); }
    void sprite(const render::Sprite&) override { unexpected(); }
    void endFrame(hr::render::FrameSync) override { unexpected(); }
    bool readback(std::vector<std::uint8_t>&, int&, int&) override { unexpected(); }
    void resize(int, int) override { unexpected(); }
    void setVsync(bool) override { unexpected(); }
    render::FrameStats stats() const override { unexpected(); }
    render::RendererProfile profile() const override { unexpected(); }
    bool deviceLost() const override { unexpected(); }
private:
    std::vector<Upload> uploads_;
};

void reject_bad_extents() {
    for (const auto* authored : {"texture_width=3;", "texture_height=-2;", "texture_height=1.00000001;",
                                 "texture_width=8192;"}) {
        try {
            SnowfallTexture texture(parse_settings("level", authored));
        } catch (const std::runtime_error&) {
            continue;
        }
        throw std::logic_error("Snowfall accepted an invalid authored extent");
    }
}

void resizes() {
    const Workspace fixture(fs::temp_directory_path() / "flake-texture");
    fs::create_directory(fixture.root / "data");
    std::array<Pixel, 16> half{};
    half[0] = {253, 31, 0, 255};
    half[1][1] = half[4][1] = 31;
    write_tga(fixture.root / "data/half.tga", 4, 4, half);
    const std::array square{Pixel{10,0,0,255}, Pixel{110,1,0,255}, Pixel{30,0,0,255}, Pixel{150,2,0,255}};
    write_tga(fixture.root / "data/square.tga", 2, 2, square);
    const std::array line{Pixel{11,0,0,255}, Pixel{31,0,0,255}};
    write_tga(fixture.root / "data/line.tga", 2, 1, line);
    const std::array shrink{Pixel{}, Pixel{}, Pixel{}, Pixel{200,0,0,0}};
    write_tga(fixture.root / "data/shrink.tga", 4, 1, shrink);

    const Installation game(fixture.root);
    TextureUploads renderer;
    TextureLibrary textures(game, renderer, {TextureResolution::medium, TextureDepth::high_color}, false);
    const auto tile = [&](const char* authored) {
        const SnowfallTexture flake(parse_settings("level", authored));
        return textures.texture(flake.name, flake.format, {flake.width, flake.height}, flake.mipmaps);
    };
    const auto original = tile(R"(texture_name="data/half.tga"; texture_format="8888";)");
    const auto reduced = tile(R"(texture_name="data/half.tga"; texture_format="8888";
                                texture_width=2; texture_height=2; texture_use_mipmap=0;)");
    require(reduced != original && renderer.at(original).pixel(0, 0) == half[0] &&
            renderer.at(reduced).width == 2 && renderer.at(reduced).height == 2 && !renderer.at(reduced).mipmaps &&
            renderer.at(reduced).pixel(0, 0) == Pixel{64,24,0,64},
            "Authored halving must resample the uploaded base even with mipmaps disabled");
    require(textures.texture("DATA/HALF.TGA", "8888", {4, 4}, false) == original,
            "An unchanged source with global mips off must reuse the base-only upload");
    const auto packed = textures.texture("data/half.tga", "4444", {2, 2});
    require(renderer.at(packed).pixel(0, 0) == Pixel{68,17,0,68}, "Packed channels were reduced before resampling");
    const auto resized_default_format = textures.texture("data/half.tga", "not_defined", {2, 2});
    require(renderer.at(resized_default_format).pixel(0, 0) == Pixel{64,24,0,64},
            "The automatic 16-bit format changed an explicitly resized texture");

    const auto horizontal = tile(R"(texture_name="data/square.tga"; texture_format="8888"; texture_width=4;)");
    require(renderer.at(horizontal).width == 4 && renderer.at(horizontal).height == 2 &&
            renderer.at(horizontal).pixel(0, 0)[0] == 60 && renderer.at(horizontal).pixel(1, 0)[0] == 10 &&
            textures.texture("data/square.tga", "8888", {4, 2}) == horizontal,
            "Horizontal enlargement lost repeat, phase, or the inherited height");
    const auto vertical = textures.texture("data/square.tga", "8888", {0, 4});
    require(renderer.at(vertical).width == 2 && renderer.at(vertical).height == 4 &&
            renderer.at(vertical).pixel(0, 1)[0] == 30 && renderer.at(vertical).pixel(0, 3)[0] == 10,
            "Vertical enlargement lost its different phase or repeated edge");
    const auto filtered = textures.texture("data/square.tga", "8888", {8, 4});
    require(renderer.at(filtered).pixel(0, 0) == Pixel{75,0,0,255} &&
            renderer.at(filtered).pixel(1, 0)[0] == 48 && renderer.at(filtered).pixel(5, 0)[0] == 102,
            "General scaling must round the horizontal RGBA8 pass before filtering vertically");
    const auto narrowed = textures.texture("data/shrink.tga", "8888", {2, 0});
    require(renderer.at(narrowed).pixel(0, 0)[0] == 25 && renderer.at(narrowed).pixel(1, 0)[0] == 75,
            "One-axis reduction must use the widened, normalized triangle instead of nearest or a box");

    const auto doubled = textures.texture("data/square.tga", "8888", {4, 4});
    require(renderer.at(doubled).pixel(1, 1)[0] == 75 && renderer.at(doubled).pixel(0, 3)[0] == 30,
            "Doubled texture lost interpolation or the deterministic trailing edge");
    const auto one_row = textures.texture("data/line.tga", "8888", {4, 2});
    require(renderer.at(one_row).pixel(1, 0)[0] == 20 && renderer.at(one_row).pixel(1, 1)[0] == 20 &&
            renderer.at(one_row).pixel(3, 1)[0] == 31, "One-row enlargement must extend its initialized edge");

    TextureLibrary mixed(game, renderer, {}, true, true);
    const auto base_only = mixed.texture("data/square.tga", "8888", {4, 0}, false);
    const auto mipped = mixed.texture("DATA/SQUARE.TGA", "8888", {4, 2});
    const auto& base = renderer.at(base_only);
    const auto& with_mips = renderer.at(mipped);
    require(!base.mipmaps && base.filter == render::Filter::Linear &&
            with_mips.mipmaps && with_mips.filter == render::Filter::Trilinear && base.rgba == with_mips.rgba,
            "A base-only request and a mip request must sample the same resized pixels through different filters");
    require(mixed.texture("data/square.tga", "8888", {4, 2}, false) == base_only &&
            mixed.texture("data/square.tga", "8888", {4, 0}) == mipped,
            "Matching effective extents and mip modes must reuse the uploaded textures");
}
} // namespace

int main() try {
    reject_bad_extents();
    resizes();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
