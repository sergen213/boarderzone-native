#include "ride_meters.hpp"
#include "replay_readout.hpp"
#include "ride_dispatch.hpp"
#include "workspace.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace boarder;

void check(bool ok, const char* message) { if (!ok) throw std::logic_error(message); }

void speedometer() {
    // The stored conversion factor is slightly below 3.6. Truncation
    // happens before any float store of the product, even at exactly 15 m/s.
    check(std::floor(live_speed_kmh({0, -15, 0})) == 53,
          "vertical speed must truncate the unrounded km/h product");
    // The squared length rounds up to the next float above 225. Taking
    // the square root directly from the wider sum would still show 053.
    check(std::floor(live_speed_kmh({12, 3, -8.485282f})) == 54,
          "round the squared velocity before the speedometer square root");
}

void load_strips() {
    const auto idle = ride_meter_offsets(0, -0.f, 0);
    check(!idle.jump && !idle.flip_up && !idle.flip_down && !idle.spin_left && !idle.spin_right,
          "neutral controls must leave only the frame");

    const auto charged = ride_meter_offsets(1, .25f, -.75f);
    check(charged.jump == .5f && charged.spin_left == .875f && charged.flip_up == .625f &&
              !charged.flip_down && !charged.spin_right,
          "each strip must slide independently across half of the repeating atlas");

    const auto reversed = ride_meter_offsets(.25f, -1, .5f);
    check(reversed.jump == .875f && reversed.spin_right == .5f && reversed.flip_down == .75f &&
              !reversed.flip_up && !reversed.spin_left,
          "reversing the axes must switch strips without reversing the fill");

    const auto first_tick = ride_meter_offsets(0, .01f, -.01f);
    check(!first_tick.jump && first_tick.spin_left == .995f && first_tick.flip_up == .995f,
          "small axis loads are visible before jump charge; no display dead zone");

    // The visibility test precedes subtraction from 1. A nonzero load
    // can round back to the same UV as an unscrolled texture.
    const auto tiny = ride_meter_offsets(0x1p-26f, -0x1p-26f, 0x1p-26f);
    check(tiny.jump == 1 && tiny.spin_right == 1 && tiny.flip_down == 1 &&
              !tiny.spin_left && !tiny.flip_up,
          "a rounded UV must not hide the active strip or show its opposite");

    const auto underflow = ride_meter_offsets(0x1p-149f, -0x1p-149f, -0x1p-148f);
    check(underflow.jump == 1 && underflow.spin_left == 1 && underflow.flip_up == 1 &&
              !underflow.spin_right && !underflow.flip_down,
          "test visibility before storing half-load, but choose direction after the store");

    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    const auto unordered = ride_meter_offsets(nan, nan, nan);
    check(!unordered.jump && !unordered.spin_left && !unordered.spin_right &&
              !unordered.flip_up && !unordered.flip_down,
          "unordered half-loads must clear both directions rather than scrolling an invalid UV");
}

void folded_ribbons() {
    const std::array<glm::vec3, 5> points{{{0, 0, 0}, {1, 0, 1}, {0, 1, 3}, {1, 1, 2}, {2, 0, 2}}};
    const std::array<surrender::Triangle, 3> folds{{{0, 1, 2}, {0, 2, 3}, {1, 3, 4}}};
    const auto order = ride_meter_face_order(points, folds);
    check(order.size() == 3 && order[0].second == 1 && order[1].second == 2 && order[2].second == 0,
          "equal opposite-edge depths must retain both faces in reverse source order");

    constexpr float far = std::numeric_limits<float>::max();
    const std::array<glm::vec3, 4> large{{{0, 0, -far}, {1, 0, far}, {0, 1, far}, {1, 1, far * .5f}}};
    const std::array<surrender::Triangle, 2> layers{{{0, 1, 2}, {0, 1, 3}}};
    const auto sorted = ride_meter_face_order(large, layers);
    check(sorted[0].second == 0 && sorted[0].first == far && sorted[1].first == far * .75f,
          "large finite depths must not collapse into an infinite tie before sorting");
}

void placement() {
    const auto center = ride_meter_position({0, 0, 0}, 1, {0, 0, 0});
    check(center.x == 512 && center.y == 384,
          "zero displacement must center the model origin, not its bounds");

    // Both stock On_Screen_Display blocks use the same clip-space origin.
    // Equal model distances on either axis must give equal pixel lengths.
    const glm::vec3 origin{-.7f, -.7f, 0};
    const auto anchor = ride_meter_position({0, 0, 0}, .3f, origin);
    const auto upper_left = ride_meter_position({-.5f, -.5f, 0}, .3f, origin);
    const auto lower_right = ride_meter_position({.5f, .5f, 0}, .3f, origin);
    const auto near = [](float a, float b) { return a > b - .0001f && a < b + .0001f; };
    check(near(anchor.x, 153.6f) && near(anchor.y, 115.2f),
          "the meter anchor belongs to the lower left of the 1024 by 768 viewport");
    check(near(anchor.x - upper_left.x, 76.8f) && near(upper_left.y - anchor.y, 76.8f) &&
              near(lower_right.x - anchor.x, 76.8f) && near(anchor.y - lower_right.y, 76.8f),
          "opposite ribbon vertices must stay centered and square around the translated origin");
    const auto corner = ride_meter_position({.25f, -.375f, .5f}, .5f, {-1, -1, .25f});
    check(corner.x == 64 && corner.y == 96 && corner.z == .5f,
          "meter scale and Y inversion must precede translation; preserve depth for folds");
    const auto edge = ride_meter_position({0, -.03f, 0}, 1, {-1, -1, 0});
    check(edge.y == 15.360008239746094f, "round the translated clip coordinate before viewport conversion");
}

std::string panel_mesh() {
    const std::uint32_t face[]{0, 1, 2}, material[]{0};
    const float points[]{0, 0, 0, 1, 0, 0, 0, 0, 1};
    const float uv[]{0, 0, .5f, 0, .5f, 1};
    const float transform[]{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const auto bytes = []<typename T, std::size_t Size>(const T (&data)[Size]) {
        return std::string_view(reinterpret_cast<const char*>(data), sizeof(data));
    };
    const struct Chunk {
        unsigned kind, sibling, child;
        std::string_view payload;
    } chunks[] {
        {0, 7, 1, {}}, {1, 2, 0, bytes(face)}, {2, 3, 0, bytes(points)}, {4, 4, 0, bytes("panel")},
        {5, 5, 0, bytes(uv)}, {6, 6, 0, bytes(transform)}, {10, 0, 0, bytes(material)},
        {11, 0, 8, {}}, {12, 9, 0, bytes(material)}, {13, 0, 10, {}},
        {14, 11, 0, bytes(material)}, {15, 0, 0, bytes("panel.tga")},
    };
    constexpr auto node = [](unsigned index) { return 428 + index * 28; };
    const unsigned table = node(std::size(chunks));
    const unsigned count = std::ranges::count_if(chunks, [](const auto& c) { return !c.payload.empty(); });
    std::string data(table + count * 8, '\0');
    data.replace(0, 24, "SurRender database file\x1a", 24);
    data.replace(64, 12, "\xde\xad\xba\xbe\xc0\x01\xbe\xef\0\1\0\0", 12);
    const auto store = [&](unsigned offset, std::uint32_t value) { std::memcpy(data.data() + offset, &value, 4); };
    store(92, node(0)); store(96, std::size(chunks)); store(100, table); store(104, count);
    unsigned payload = 0;
    for (unsigned i = 0; i < std::size(chunks); ++i) {
        const auto& chunk = chunks[i];
        store(node(i), chunk.kind);
        store(node(i) + 4, chunk.payload.empty() ? 0xffffffffu : payload);
        if (chunk.sibling) store(node(i) + 12, node(chunk.sibling));
        if (chunk.child) store(node(i) + 16, node(chunk.child));
        if (chunk.payload.empty()) continue;
        store(table + payload * 8, data.size());
        store(table + payload * 8 + 4, chunk.payload.size());
        data.append(chunk.payload);
        ++payload;
    }
    return data;
}

class MeterPictures final : public render::IRenderer {
    using Pixel = std::array<std::uint8_t, 4>;
    std::vector<Pixel> uploads_;
    std::vector<std::string> mesh_names_;
    [[noreturn]] static void unexpected() { throw std::logic_error("Unexpected meter renderer operation"); }

public:
    struct Picture { std::string_view mesh; Pixel pixel; render::MipFilter mip; float scroll; };
    std::vector<Picture> pictures;

    render::TextureHandle createTexture(const render::TextureDesc& desc) override {
        check(desc.pixels.size() == 4, "Expected a one-pixel meter fixture");
        const auto p = desc.pixels;
        uploads_.push_back({p[0], p[1], p[2], p[3]});
        return static_cast<render::TextureHandle>(uploads_.size());
    }
    render::MeshHandle createMesh(const render::MeshDesc& desc) override {
        mesh_names_.push_back(desc.debugName);
        return static_cast<render::MeshHandle>(mesh_names_.size());
    }
    void setScene(const render::SceneParams&) override {}
    void draw(const render::DrawItem& item) override {
        pictures.push_back({mesh_names_.at(item.mesh - 1), uploads_.at(item.material.baseTexture - 1),
                            item.material.mipFilter, item.material.baseOffset.x});
    }

    render::Backend backend() const override { unexpected(); }
    const render::Capabilities& capabilities() const override { unexpected(); }
    void updateTexture(render::TextureHandle, std::span<const std::uint8_t>) override { unexpected(); }
    void destroyTexture(render::TextureHandle) override { unexpected(); }
    void updateMesh(render::MeshHandle, std::span<const render::Vertex>, std::span<const std::uint32_t>) override { unexpected(); }
    void destroyMesh(render::MeshHandle) override { unexpected(); }
    bool beginFrame(const glm::vec4&) override { unexpected(); }
    void setViewport(const render::Rect&) override { unexpected(); }
    void setCanvas(glm::vec2, const render::Rect&) override { unexpected(); }
    void sprite(const render::Sprite&) override { unexpected(); }
    void endFrame(hr::render::FrameSync) override { unexpected(); }
    bool readback(std::vector<std::uint8_t>&, int&, int&) override { unexpected(); }
    void resize(int, int) override { unexpected(); }
    void setVsync(bool) override { unexpected(); }
    render::FrameStats stats() const override { unexpected(); }
    render::RendererProfile profile() const override { unexpected(); }
    bool deviceLost() const override { unexpected(); }
};

void authored_panels() {
    const Workspace fixture(std::filesystem::temp_directory_path() / "meter-material");
    const auto save = [&](const std::string& path, std::string_view contents) {
        const auto file = fixture.root / path;
        std::filesystem::create_directories(file.parent_path());
        std::ofstream output(file, std::ios::binary);
        output.write(contents.data(), contents.size());
        check(bool(output), "Cannot save meter fixture");
    };
    save("data/general/system_classes.txt", "On_Screen_Display { loc={-.7,-.7,0}; scale=.3; };");
    const std::string dir = "data/hud/meters/";
    save(dir + "panel.hx", panel_mesh());
    constexpr char pixel[] = "\0\0\2\0\0\0\0\0\0\0\0\0\1\0\1\0\x20\x28\x93\x47\x5c\x76";
    save(dir + "panel.tga", {pixel, sizeof(pixel) - 1});
    for (std::string name : {"frames", "jump", "spin_left", "spin_right", "flip_up", "flip_down"}) {
        save(dir + "tricnf_" + name + ".txt", R"(hx_file="data/hud/meters/panel.hx"; hx_mesh_name_lod0="panel"; scale={1,1,1};)");
        save(dir + "matlist_" + name + ".txt",
             R"(material { material_name="panel.tga"; texture="data/hud/meters/panel.tga"; material_type="transparent"; )"
             + std::string(name == "jump" ? R"(tex_format="8888"; material_mipmap=0; };)" : R"(tex_format="4444"; };)"));
    }
    const Installation game(fixture.root);
    const HeightField grid{256, 128, 1, {}};
    MeterPictures renderer;
    TextureLibrary textures(game, renderer, {.depth = TextureDepth::true_color});
    const CourseSource source{game, grid, {}, {}, "day", {}, textures, renderer, ModelAxes(Settings{})};
    const RideMeters meters(source);
    meters.draw(renderer, 680, 510, 510.f / 768, 0, 1, .25f, -.75f);
    const auto& drawn = renderer.pictures;
    check(drawn.size() == 4 && drawn[0].mesh == "spin_left" && drawn[1].mesh == "flip_up" &&
          drawn[2].mesh == "jump" && drawn[3].mesh == "frames",
          "The translucent frame must composite above the visible strips, spin before flip before jump");
    check(drawn[2].pixel == std::array<std::uint8_t, 4>{0x5c, 0x47, 0x93, 0x76} &&
          drawn[3].pixel == std::array<std::uint8_t, 4>{0x55, 0x44, 0x99, 0x77} &&
          drawn[2].mip == render::MipFilter::None && drawn[3].mip == render::MipFilter::Point,
          "The same atlas must preserve authored precision and mip policy for each panel");
    // Exercise the rendered ribbons using the same controller snapshot as
    // the live HUD, not the delayed impulse or the current gesture axes.
    RideDispatch dispatch;
    const RideDispatchTuning tuning{3, 4, 2, .5f, 2.5f, .3f};
    DownhillState downhill{};
    downhill.motion.no_contact = false;
    DownhillSettings settings{.forces = {.damping = {2, 10, .5f}}};
    settings.finish.jump = {.4f, .5f, .04f, 250};
    RideInputState input;
    input.joystick = input.jump = true;
    input.horizontal = .25f;
    input.longitudinal = .75f;
    const auto step = [&](int animation) {
        return dispatch_ride(dispatch, tuning, settings, downhill, input, animation, false);
    };
    const auto draw = [&](const RideDispatchFrame& frame) {
        renderer.pictures.clear();
        meters.draw(renderer, 680, 510, 510.f / 768, 0,
                    dispatch.charge.load_fraction, frame.first_offset, frame.second_offset);
    };
    const auto charged = [&] {
        check(drawn.size() == 4 && drawn[0].mesh == "spin_left" && drawn[0].scroll == .875f &&
              drawn[1].mesh == "flip_up" && drawn[1].scroll == .625f &&
              drawn[2].mesh == "jump" && drawn[2].scroll == .5f && drawn[3].mesh == "frames",
              "released or aborted jump changed the visible charge ribbons");
    };
    step(1);
    for (int tick = 0; tick < 80; ++tick) step(3);
    input.jump = false;
    draw(step(3));
    charged();
    downhill.motion.no_contact = true;
    input.horizontal = -.75f;
    input.longitudinal = -.25f;
    draw(step(5));
    charged();
    input.jump = true; // Break the charged air trick before landing readiness.
    const auto abort = step(6);
    check(abort.damp_rotation, "meter fixture did not enter the aborted trick path");
    draw(abort);
    charged();
    downhill.motion.no_contact = input.jump = false;
    draw(step(8));
    charged(); // State 8 has requested riding, but state 1 has not dispatched yet.
    draw(step(8));
    check(drawn.size() == 1 && drawn.front().mesh == "frames",
          "entry to riding must hide all three previously visible charge ribbons");
}
} // namespace

int main() try {
    speedometer();
    load_strips();
    folded_ribbons();
    placement();
    authored_panels();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
