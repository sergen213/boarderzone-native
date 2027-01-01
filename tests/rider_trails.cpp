#include "snow.hpp"
#include "board_coating.hpp"
#include "replay_marks.hpp"
#include "pose.hpp"
#include "review_actor.hpp"
#include "ride_objects.hpp"
#include "trail_pose.hpp"
#include "trajectory.hpp"

#include <QTemporaryDir>
#include <array>
#include <bit>
#include <cmath>
#include <fstream>
#include <glm/geometric.hpp>
#include <iostream>
#include <map>
#include <stdexcept>

namespace {
using namespace boarder;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

// The airborne snow's GPU data: accepted, never run.
class IdleCompute final : public render::Compute {
public:
    render::BufferHandle createBuffer(const render::BufferDesc&) override { return ++buffers_; }
    void updateBuffer(render::BufferHandle, std::size_t, std::span<const std::byte>) override {}
    void destroyBuffer(render::BufferHandle) override {}
    render::KernelHandle kernel(std::string_view) override { return 1; }
    void dispatch(render::KernelHandle, std::span<const render::BufferHandle>, std::span<const render::TextureHandle>,
                  std::span<const std::byte>, glm::uvec3) override {}
    void barrier() override {}
    void copyToTexture(render::BufferHandle, std::size_t, render::TextureHandle, std::uint32_t,
                       std::uint32_t) override {}
    bool readBuffer(render::BufferHandle, std::size_t, std::span<std::byte>) override { return false; }

private:
    render::BufferHandle buffers_ = 0;
};

class TrailPictures final : public render::IRenderer {
    [[noreturn]] static void unexpected() { throw std::runtime_error("Unexpected rider trail renderer call"); }
public:
    render::TextureHandle createTexture(const render::TextureDesc& desc) override {
        textures.emplace_back(desc.debugName);
        first_texel_alpha.push_back(desc.pixels[3]);
        return static_cast<render::TextureHandle>(textures.size());
    }
    render::MeshHandle createMesh(const render::MeshDesc& desc) override {
        ++mesh_writes;
        auto& points = vertices[++next_mesh];
        points.assign(desc.vertices.begin(), desc.vertices.end());
        last_indices.assign(desc.indices.begin(), desc.indices.end());
        return next_mesh;
    }
    void updateMesh(render::MeshHandle mesh, std::span<const render::Vertex> points,
                    std::span<const std::uint32_t> indices) override {
        ++mesh_writes;
        vertices.at(mesh).assign(points.begin(), points.end());
        last_indices.assign(indices.begin(), indices.end());
    }
    void draw(const render::DrawItem& item) override { draws.push_back(item); }
    void destroyMesh(render::MeshHandle mesh) override { vertices.erase(mesh); }
    void destroyTexture(render::TextureHandle) override {}
    bool deviceLost() const override { return false; }
    render::Compute* compute() override { return &compute_; }
    render::Backend backend() const override { unexpected(); }
    const render::Capabilities& capabilities() const override { unexpected(); }
    void updateTexture(render::TextureHandle, std::span<const std::uint8_t>) override { unexpected(); }
    bool beginFrame(const glm::vec4&) override { unexpected(); }
    void setViewport(const render::Rect&) override { unexpected(); }
    void setScene(const render::SceneParams&) override { unexpected(); }
    void setCanvas(glm::vec2, const render::Rect&) override { unexpected(); }
    void sprite(const render::Sprite&) override { unexpected(); }
    void endFrame(hr::render::FrameSync) override { unexpected(); }
    bool readback(std::vector<std::uint8_t>&, int&, int&) override { unexpected(); }
    void resize(int, int) override { unexpected(); }
    void setVsync(bool) override { unexpected(); }
    render::FrameStats stats() const override { unexpected(); }
    render::RendererProfile profile() const override { unexpected(); }

    IdleCompute compute_;
    std::vector<std::string> textures;
    std::vector<std::uint8_t> first_texel_alpha;
    std::vector<std::uint32_t> last_indices;
    std::map<render::MeshHandle, std::vector<render::Vertex>> vertices;
    std::vector<render::DrawItem> draws;
    unsigned mesh_writes = 0;
private:
    render::MeshHandle next_mesh = 0;
};

void write(const fs::path& file, std::string_view bytes) {
    std::ofstream output(file, std::ios::binary);
    output.exceptions(std::ios::badbit | std::ios::failbit);
    output << bytes;
}

void make_assets(const fs::path& root) {
    const auto snow = root / "data/snow_effect";
    fs::create_directories(snow);
    write(snow / "hand_trail_config.txt", R"(
        snow_trail_material_file="first.txt"; snow_trail_material_file="hands.txt";
        snow_trail_width=.2; snow_trail_lenght=4; snow_trail_polycount=4; snow_trail_tile=8;
        snow_trail_yoff=.15; snow_trail_depth=.3; snow_trail_alpha=.7; snow_trail_lifetime=0;
    )");
    write(snow / "body_trail_config.txt", R"(
        snow_trail_material_file="body.txt"; snow_trail_width=1;
        snow_trail_lenght=4; snow_trail_polycount=4; snow_trail_tile=4;
        snow_trail_yoff=.05; snow_trail_depth=.6; snow_trail_alpha=.6; snow_trail_lifetime=3;
    )");
    write(snow / "board_trail_config.txt", R"(
        snow_trail_material_file="board.txt"; snow_trail_width=1;
        snow_trail_lenght=4; snow_trail_polycount=4; snow_trail_tile=4;
        snow_trail_yoff=.025; snow_trail_depth=.3; snow_trail_alpha=.6; snow_trail_lifetime=3;
    )");
    write(root / "first.txt", R"(material { material_type="transparent"; texture="other.tga"; };)");
    write(root / "hands.txt", R"(
        material { material_type="transparent"; texture="other.tga"; };
        material {
            material_type="transparent"; texture="other.tga"; texture="hand.tga";
            Texture="other.tga"; tex_format="4444";
        };
        Material { material_type="transparent"; texture="other.tga"; };
    )");
    write(root / "body.txt", R"(material { material_type="transparent"; texture="body.tga"; tex_format="4444"; };)");
    write(root / "board.txt", R"(material { material_type="transparent"; texture="board.tga"; tex_format="4444"; };)");
    constexpr std::array<std::uint8_t, 22> tga{
        0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 0, 32, 0x28, 0xa0, 0xa0, 0xa0, 0xff};
    for (const auto* name : {"other.tga", "hand.tga", "body.tga", "board.tga"})
        write(root / name, {reinterpret_cast<const char*>(tga.data()), tga.size()});
}

TrailPose pose(float z, float y = 0) {
    return {{8, y, z}, {8, y, z - .25f}, {9, y, z}, {9, y, z - .25f}, {10, y, z}};
}

void check_strip(const TrailPictures& renderer, const render::DrawItem& draw, const char* texture,
                 float x, float width, float lift, float repeat, unsigned alpha) {
    const auto near = [](float lhs, float rhs) { return std::abs(lhs - rhs) < .00001f; };
    require(renderer.textures.at(draw.material.baseTexture - 1) == texture, "Wrong texture in the drawn rider mark");
    require(draw.submitInOrder && draw.material.blend == render::BlendMode::AlphaBlend &&
            draw.material.depthTest && !draw.material.depthWrite, "Snowmark may cover the deck or block the rider");
    const auto& vertices = renderer.vertices.at(draw.mesh);
    require(vertices.size() >= 6, "Rider mark is missing its moving section");
    const auto row = std::span(vertices).last(3);
    require(near(row[1].position.x, x) && near(row[2].position.x - row[0].position.x, width),
            "Rider mark used the wrong contact point or width");
    require(near(row[1].position.y, -lift), "Rider mark did not rise above the flat snow");
    require(near(row[1].uv0.y, repeat), "Rider mark used the wrong texture repeat");
    require((row[1].color >> 24) == alpha, "Rider mark used the wrong coverage");
}

void ghost_board_marks(const CourseSource& source, const CourseScene& scene, TrailPictures& renderer) {
    RiderTrails marks;
    marks.load(source, scene, glm::vec2(.25f, .5f));
    const auto step = [&](float z, bool visible_after) {
        if (marks.board_due())
            marks.sample_board(source.grid, source.cover, {{12, 0, z}, {1,0,0, 0,1,0, 0,0,1}}, {10, 0, z}, {0, 0, 1});
        marks.set_visible(visible_after);
    };
    const auto draw = [&] {
        renderer.draws.clear();
        const auto stats = marks.draw(renderer);
        require(stats.hand_segments == 0 && stats.body_segments == 0, "Board mark fell through to the rider endpoints");
        return stats.board_segments;
    };

    step(8, true);
    step(8.5f, true);
    step(9, false); // Emit with the previous latch before closing the strip.
    require(draw() == 1 && renderer.draws.size() == 1, "Ghost hid before leaving its final board mark");
    // Full contact still attenuates the board's .6 alpha by the snow's .1 solidity.
    check_strip(renderer, renderer.draws.front(), "board.tga", 12, .5f, .025f, 1, 137);

    step(9.25f, true); // Previously hidden: this tick must not spend the board cadence.
    step(9.5f, true);
    require(draw() == 1, "Revealing a ghost spent the hidden tick's board cadence");
    step(10, true);
    step(10.5f, true);
    step(11, true);
    require(draw() == 2, "Revealed ghost did not draw two separate board marks");
    const auto& rows = renderer.vertices.at(renderer.draws.front().mesh);
    require(rows.size() == 12 && rows[4].position.z == 9 && rows[7].position.z == 10 && rows[10].position.z == 11,
            "Ghost board mark joined across the hidden span");

    marks.reposition();
    require(draw() == 2, "Resetting the same ghost erased retained board strips");
    marks.reset();
    require(draw() == 0 && renderer.draws.empty(), "Replacing a ghost retained the previous ghost's board marks");

    // Corners are on the flat; the current rider is on a +X slope. Its
    // normal gives negative lateral slip and swaps the leading diagonal.
    auto slope = source.grid;
    for (unsigned row = 0; row < slope.rows; ++row)
        for (unsigned col = 6; col < slope.columns; ++col)
            slope.heights[row * slope.columns + col] = (col - 5) * slope.spacing;
    for (float z : {8.f, 9.f}) {
        marks.sample_board(slope, source.cover, {{12, 0, z}, {1,0,0, 0,1,0, 0,0,1}},
                           {32, 0, z}, {0, -1, 1});
    }
    require(draw() == 1, "Board lost contact by projecting at the rider origin");
    const auto lanes = std::span(renderer.vertices.at(renderer.draws.front().mesh)).last(3);
    require(lanes[0].position.z == 8.5f && lanes[1].position.z == 9.f && lanes[2].position.z == 9.5f,
            "Ghost slip used the flat board origin instead of the rider's slope");
}

void persistent_tracks(CourseSource& source, TrailPictures& renderer) {
    source.cover.softness[0] = 1;
    GroundSurface surface;
    auto& near = surface.levels[0];
    near.columns = near.rows = 8;
    near.points.assign(81, {0, {0, -1, 0}, 0xffb09478, {0, 0, 255, 0}});
    // Only the displayed terrain has a ridge here. The contact field is flat.
    near.points[1 * 9 + 2].height = near.points[2 * 9 + 1].height = -.6f;
    const auto ground_height = [](glm::vec3 p) {
        const float diagonal = (p.x + p.z - 4.f) * .5f;
        return -.6f * std::min(diagonal, 2.f - diagonal);
    };
    const auto relief = [&](const render::Vertex& v) { return ground_height(v.position) - v.position.y; };

    Trajectory recording;
    recording.points = {{2.6f, 0, 2.7f}, {2.6f, 0, 3.8f}, {2.6f, 0, 4.f},
                        {2.6f, 0, 4.5f}, {2.6f, 0, 5.3f}};
    recording.orientations.assign(recording.points.size(), glm::mat3(1.f));
    recording.orientations[1] = glm::mat3(.8660254f, .5f, 0.f, -.5f, .8660254f, 0.f, 0.f, 0.f, 1.f);
    recording.no_contact = {0, 0, 1, 0, 0};
    ReplayMarks marks;
    marks.load(source, recording, &surface);
    const auto seek = [&](unsigned sample) {
        renderer.draws.clear();
        return marks.draw(renderer, sample);
    };
    require(seek(1) == 1 && renderer.draws.size() == 1, "A banked mark must still draw as one section");
    const auto first = renderer.draws.front();
    const auto& vertices = renderer.vertices.at(first.mesh);
    const auto& indices = renderer.last_indices;
    const render::Vertex* center = nullptr;
    const render::Vertex* left = nullptr;
    const render::Vertex* right = nullptr;
    for (unsigned i = 0; i < first.indexCount; i += 3) {
        const auto& a = vertices.at(indices.at(i));
        const auto& b = vertices.at(indices.at(i + 1));
        const auto& c = vertices.at(indices.at(i + 2));
        const auto mid = (a.position + b.position + c.position) / 3.f;
        require(std::abs(ground_height(mid) - mid.y - (relief(a) + relief(b) + relief(c)) / 3.f) < 1e-5f,
                "A persistent mark bridged the rendered ridge");
        for (const auto* vertex : {&a, &b, &c}) {
            if (std::abs(vertex->position.z - 3.8f) > 1e-5f) continue;
            if (std::abs(vertex->uv0.x - .5f) < 1e-6f) center = vertex;
            if (std::abs(vertex->uv0.x - .22f) < 1e-6f) left = vertex;
            if (std::abs(vertex->uv0.x - .78f) < 1e-6f) right = vertex;
        }
    }
    require(center && left && right && relief(*center) > 0 && relief(*left) > relief(*center) &&
            relief(*right) > relief(*left),
            "A loaded edge failed to pile loose snow beside the packed bed");
    const auto red = [](const render::Vertex& v) { return int(v.color & 255); };
    const auto blue = [](const render::Vertex& v) { return int((v.color >> 16) & 255); };
    const int center_coverage = center->color >> 24;
    require((120 - red(*center)) * center_coverage / 255 > 15 &&
            red(*center) * 176 < blue(*center) * 120 &&
            red(*left) > 120 && red(*left) > red(*right),
            "The packed bed lost its cool contrast or the lit powder wall failed to brighten");

    require(seek(3) == 1 && renderer.draws.front().indexCount == first.indexCount &&
            seek(4) == 2 && renderer.draws.size() == 1 && renderer.draws.front().indexCount > first.indexCount &&
            seek(0) == 0 && renderer.draws.empty() &&
            seek(1) == 1 && renderer.draws.front().indexCount == first.indexCount,
            "Persistent range after a jump changed with seek order or bridged the airborne samples");

    // Travel exactly along board-right: the old across-board line has zero
    // projected width. Even on packed snow, the visible skid spans the path.
    source.cover.softness[0] = .4f;
    Trajectory skid;
    skid.points = {{7.f, 0, 7.3f}, {8.f, 0, 7.3f}};
    skid.orientations.assign(2, glm::mat3(1.f));
    skid.no_contact = {0, 0};
    ReplayMarks skidding;
    skidding.load(source, skid, &surface);
    renderer.draws.clear();
    require(skidding.draw(renderer, 1) == 1, "Sideslip left no persistent mark");
    const auto& skid_vertices = renderer.vertices.at(renderer.draws.front().mesh);
    const auto lateral = [](const render::Vertex& v) { return v.position.z; };
    const auto [low, high] = std::ranges::minmax_element(skid_vertices, {}, lateral);
    require(high->position.z - low->position.z > .9f, "Sideslip collapsed the mark along the board-right axis");

    source.cover.softness[0] = 0;
    ReplayMarks bare;
    bare.load(source, skid, &surface);
    renderer.draws.clear();
    require(bare.draw(renderer, 1) == 0 && renderer.draws.empty(), "Bare ground received a packed snow mark");
}

void rider_marks(const fs::path& root) {
    const Installation game(root);
    TrailPictures renderer;
    TextureLibrary textures(game, renderer);
    const HeightField grid{16, 16, 4.f, std::vector<float>(16 * 16)};
    CourseSource source{.game = game, .grid = grid, .directory = {}, .config = {}, .weather = "day", .level = {},
                        .textures = textures, .renderer = renderer, .model_axes = ModelAxes(Settings{}),
                        .light = {.sun_direction = {1, -1, 0}}};
    source.cover.snow_depth.fill(1);
    const CourseScene scene;
    RiderTrails marks;
    marks.load(source, scene);

    require(marks.sample_due(), "First rider mark sample skipped");
    marks.sample(grid, source.cover, pose(8));
    require(!marks.sample_due() && marks.sample_due(), "Rider marks did not sample alternating ticks");
    marks.sample(grid, source.cover, pose(9));
    const auto live = marks.draw(renderer);
    require(live.hand_segments == 2 && live.body_segments == 1 && renderer.draws.size() == 3,
            "Hands and body did not submit separate strips");
    check_strip(renderer, renderer.draws[0], "hand.tga", 8, .1f, .15f, 2, 160);
    check_strip(renderer, renderer.draws[1], "hand.tga", 9, .1f, .15f, 2, 160);
    check_strip(renderer, renderer.draws[2], "body.tga", 10, .5f, .05f, 1, 137);

    marks.set_visible(false);
    for (int i = 0; i < 3; ++i) require(!marks.sample_due(), "Hidden rider sampled a mark");
    renderer.draws.clear();
    const auto hidden = marks.draw(renderer);
    require(hidden.hand_segments == 0 && hidden.body_segments == 1 && renderer.draws.size() == 1,
            "Hiding did not finish strips according to each style's lifetime");

    marks.set_visible(true);
    require(!marks.sample_due() && marks.sample_due(), "Hiding changed the next mark sample phase");
    marks.sample(grid, source.cover, pose(10, -.45f));
    renderer.draws.clear();
    const auto resumed = marks.draw(renderer);
    require(resumed.hand_segments == 0 && resumed.body_segments == 2 && renderer.draws.size() == 1 &&
            (renderer.vertices.at(renderer.draws.front().mesh).back().color >> 24) > 0,
            "Hand and body used the same clearance threshold");

    marks.reposition();
    require(marks.sample_due(), "Recovery failed to restart the mark phase");
    require(marks.draw(renderer).body_segments == 2, "Recovery erased completed body marks");
    marks.reset();
    renderer.draws.clear();
    const auto cleared = marks.draw(renderer);
    require(cleared.hand_segments == 0 && cleared.body_segments == 0 && renderer.draws.empty(),
            "Reset left marks submitted from the previous replay position");
    ghost_board_marks(source, scene, renderer);
    persistent_tracks(source, renderer);
}

void make_powder_assets(const fs::path& root) {
    const auto effects = root / "data/snow_effect/particles";
    fs::create_directories(effects / "gfx");
    constexpr std::array<std::uint8_t, 22> particle{
        0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 0, 32, 0x28, 255, 255, 255, 255};
    write(effects / "gfx/particle.tga", {reinterpret_cast<const char*>(particle.data()), particle.size()});
    write(effects / "snow_stream_config.txt", "thingie_enabled=0;");
    write(effects / "dust_mover_config.txt", "thingie_enabled=0; null_texture=1; resistance_constant=0;");
    write(effects / "tst_board_emitter_config.txt", R"(
        emit_time=.01; min_distance=0; initial_size_from_speed=0; minimum_size=.25;
        board_side_normal_amount=0; ground_normal_amount=0; board_direction_amount=-1;
        canting_stream_percentage=0; speed_coefficient=1;
        minimum_position_speed_coefficient=1; maximum_position_speed_coefficient=1;
    )");
    fs::create_directories(root / "data/characters");
    write(root / "data/characters/player_types.txt", R"(
        player { player_config_file="rider.txt"; bone_config_file="bones.txt"; mesh_config_file="mesh.txt"; };
        player { player_config_file="offset_rider.txt"; bone_config_file="bones.txt"; mesh_config_file="mesh.txt"; };
    )");
    write(root / "rider.txt", "uniform_scale=1; board_offset={0,0,0};");
    write(root / "offset_rider.txt", "uniform_scale=1; board_offset={0,0,.75};");
    write(root / "mesh.txt", R"(skin { skin_file="rig.skn"; skin_name="body"; };)");
    write(root / "bones.txt", R"(
        bone_config { def_skl="rig.skl"; info_skin="rig.skn"; };
        sequence_data { seq { handle="canting_down0"; filename="rig.skl"; }; };
        info_skin {
            skin_point { handle="point_lfoot"; };
            skin_point { handle="point_rfoot"; };
            skin_point { handle="point_board_triangle"; };
        };
    )");

    std::string bytes;
    const auto word = [&](std::uint32_t n) {
        for (unsigned shift = 0; shift < 32; shift += 8) bytes.push_back(char(n >> shift));
    };
    const auto number = [&](float x) { word(std::bit_cast<std::uint32_t>(x)); };
    const auto name = [&](std::string_view text) { bytes.append(text); bytes.push_back('\0'); };
    name("BONE"); word(1); number(1);
    name("SIGN"); name("root"); name("scene"); word(2); word(1);
    for (float t : {0.f, 1.f}) {
        number(t);
        for (int i = 0; i < 6; ++i) number(0);
    }
    name("SIGN"); name("SIGN");
    write(root / "rig.skl", bytes);

    bytes.clear();
    name("SKIN"); word(4); word(1); word(0); name("root");
    const auto point = [&](std::string_view label, float x, float y) {
        name("SIGN"); name(label); word(1);
        word(0); number(x); number(y); number(0); number(1); word(0);
    };
    // The root maps authored +X to +Z and authored -Y to +X.
    point("body", 0, 0);
    point("point_lfoot", .25f, 0);
    point("point_rfoot", -.25f, 0);
    point("point_board_triangle", -.25f, -.25f);
    name("SIGN"); name("SIGN");
    write(root / "rig.skn", bytes);
}

void wobble_stamps(CourseSource& source, const CourseScene& scene) {
    constexpr std::uint8_t snow_weight = 48;
    const std::array<std::uint8_t, 16> tile{1,0,0,0, 1,0,0,0, 1,0,0,0, snow_weight,255-snow_weight,0,1};
    const MaterialMap mix(MaterialTiles::from_bytes({reinterpret_cast<const char*>(tile.data()), tile.size()}, 2));
    source.cover.map = &mix;
    source.cover.set_world_extent(64.f, 64.f);
    source.cover.softness[0] = 1.f;
    Trajectory route;
    const auto touchdown = [&](float x) {
        for (unsigned i = 0; i < landing_lookback; ++i) {
            route.points.push_back({13.f, i + 1 == landing_lookback ? -.5f : -2.f, 5.f});
            route.no_contact.push_back(1);
        }
        route.points.push_back({x, 0.f, 5.f});
        route.no_contact.push_back(0);
    };
    touchdown(13.f);
    touchdown(3.f); // More than 2 m from the last airborne sample, along board-right.
    const auto warp = double(route.points.size() - 1);
    // A short cut in flight interrupts the landing lookback. The subsequent
    // half-metre touchdown still presses the board, but without impact.
    for (unsigned i = 0; i < landing_lookback; ++i) {
        route.points.push_back({i < 10 ? 3.f : 4.5f, std::min(-.5f, -2.f + .5f * std::max(0, int(i) - 5)), 5.f});
        route.no_contact.push_back(1);
    }
    route.points.push_back({4.5f, 0, 5.f});
    route.no_contact.push_back(0);
    route.orientations.assign(route.points.size(), glm::mat3(1.f));

    ReplayMarks marks;
    marks.load(source, route, &scene.ground_surface, 0, true);
    const double landing = landing_lookback, end = double(route.points.size() - 1);
    PowderField actual, expected;
    actual.clear({0, 0}, end, 0, 0);
    marks.press(actual, end);
    expected.clear({0, 0}, end, 0, 0);
    constexpr float softness = snow_weight / 255.f, pad = .55f - .14f;
    const auto stamp = [&](float x, float pressure, float impact, double tick) {
        expected.press({{x, 5.f}, {x, 5.f}, .14f, softness * pressure, 0.f, softness * impact, tick,
                        {0.f, pad}, {0.f, pad}});
    };
    stamp(13.f, .30f + .35f * .5f + .5f, 1.f, landing);
    stamp(3.f, .30f, 0.f, warp);
    stamp(4.5f, .30f + .35f * .5f, 0.f, end);
    require(std::ranges::equal(actual.pixels(), expected.pixels()) && actual.active() > 0,
            "Landing stamps changed, or an airborne cut carried impact into the next touchdown");
    source.cover.map = nullptr;
}

void wobble_pivot(CourseSource& source, const CourseScene& scene) {
    // No change to the body's path or speed. The board rotates in place,
    // sweeping the tail to the left and nose to the right of the old bed.
    Trajectory route;
    route.points = {{8, 0, 7.75f}, {8, 0, 8}, {8, 0, 8}};
    route.orientations = {glm::mat3(1.f), glm::mat3(1.f),
                          glm::mat3(.6f, 0, -.8f, 0, 1, 0, .8f, 0, .6f)};
    route.no_contact.assign(3, 0);
    ReplayMarks marks;
    marks.load(source, route, &scene.ground_surface, 0, true);
    PowderField field;
    const auto pressed = [&](double tick, float x, float z) {
        field.clear({0, 0}, tick, 0, 0);
        marks.press(field, tick);
        constexpr auto pitch = PowderField::size / PowderField::extent;
        return field.pixels()[4 * (unsigned(z * pitch) * PowderField::size + unsigned(x * pitch))] < 128;
    };
    require(!pressed(1, 7.66f, 7.76f) && pressed(2, 7.66f, 7.76f) && pressed(2, 8.34f, 8.24f),
            "The track stayed on the body line instead of sweeping the turned deck");
    require(!pressed(2, 8.34f, 7.76f) && !pressed(1, 7.66f, 7.76f),
            "The deck pressed the wrong diagonal or retained future tail tracks on rewind");
}

void wobble_reversal(CourseSource& source, const CourseScene& scene, TrailPictures& renderer) {
    Trajectory route;
    route.points = {{8.25f, 0, 8.5f}, {8.375f, 0, 8.5f}, {7.375f, 0, 8.5f}, {7.125f, 0, 8.5f}};
    route.orientations.assign(route.points.size(), glm::mat3(0, 0, -1, 0, 1, 0, 1, 0, 0));
    route.orientations[0] = glm::mat3(1.f);
    route.no_contact.assign(route.points.size(), 0);

    ReplayMarks marks;
    marks.load(source, route, &scene.ground_surface, 0, true);
    renderer.draws.clear();
    require(marks.draw(renderer, 1) == 1, "The approach to the reversal left no strip");
    const auto before_fold = renderer.draws.back().indexCount;
    require(marks.draw(renderer, 2) == 1 && renderer.draws.back().indexCount == before_fold,
            "The strip drew triangles across a grounded reversal");
    require(marks.draw(renderer, 3) == 2, "The strip did not resume after the reversal");

    PowderField approach, reversal;
    approach.clear({0, 0}, 2, 0, 0);
    reversal.clear({0, 0}, 2, 0, 0);
    marks.press(approach, 1);
    marks.press(reversal, 2);
    const auto before = approach.pixels(), after = reversal.pixels();
    constexpr auto side = PowderField::size;
    constexpr float cells_per_metre = side / PowderField::extent;
    // The new pass sweeps this shoulder beyond the old strip and well
    // short of the turn sample's end: a point impression cannot build it.
    bool raised = false;
    for (unsigned z = unsigned(8.68f * cells_per_metre); z < unsigned(8.81f * cells_per_metre); ++z)
        for (unsigned x = unsigned(7.56f * cells_per_metre); x < unsigned(7.75f * cells_per_metre); ++x) {
            const auto height = (z * side + x) * 4;
            raised |= after[height] > 128 && after[height] > before[height];
        }
    require(raised, "The reversal compressed a point instead of sweeping up a berm");
}

void wobble_review(CourseSource& source, CourseScene& scene, TrailPictures& renderer, const PoseSampler& rig) {
    scene.wobble_snow = true;
    LiveSnow snow(source, scene, BoardTracks::persistent, false, 0, {.25f, .5f}, nullptr, PowderPlume::Detail::rider);
    Trajectory route;
    for (unsigned i = 0; i <= 259; ++i) route.points.push_back({8.4f, 0, 2.1f + float(i) * .049f});
    route.orientations.assign(route.points.size(), glm::mat3(1.f));
    route.no_contact.assign(route.points.size(), 0);
    route.no_contact[3] = 1;

    ReplayMarks recorded;
    recorded.load(source, route, &scene.ground_surface, 0, true);
    PowderField actual, expected;
    const auto check_press = [&](double cursor, double tick) {
        actual.clear({0, 0}, tick, 0, 0);
        expected.clear({0, 0}, tick, 0, 0);
        snow.press(actual, tick);
        recorded.press(expected, cursor);
        require(std::ranges::equal(actual.pixels(), expected.pixels()) && actual.active() > 0,
                "Review presses did not match raw contacts through the cursor");
    };
    const auto seek = [&](float cursor, bool reverse, float dispatch) {
        snow.step_review(rig, ReviewFrame{.path = route, .cursor = cursor, .origin = {40, -20, 40},
                                         .airborne = true, .visible = false, .visible_before = false},
                         reverse, dispatch);
        return snow.prepare_tracks();
    };

    const auto writes_at_entry = renderer.mesh_writes;
    const ReviewFrame initial{.path = route};
    snow.reset(&initial);
    require(snow.prepare_tracks().empty() && renderer.mesh_writes == writes_at_entry,
            "Entering results preloaded an undrawn route");
    check_press(0., 0.);

    const auto head = seek(2.75f, false, .0275f);
    require(head.size() == 1 && head.front().segments == 2 && head.front().draw.material.snowClock == 2.75f,
            "Skipped raw contacts or drew the next airborne sample");
    const auto head_draw = head.front().draw;
    check_press(2.75, 2.75);
    const auto writes_at_head = renderer.mesh_writes;
    for (float dispatch : {0.f, .01f, -.01f}) {
        const auto repeated = seek(2.75f, dispatch < 0, dispatch);
        require(repeated.size() == 1 && repeated.front().draw.indexCount == head_draw.indexCount &&
                renderer.mesh_writes == writes_at_head, "Repeated result dispatch redrew the stored prefix");
        check_press(2.75, 2.75);
    }
    check_press(2.75, 5.); // The rider's cursor can trail the target's interaction clock.
    check_press(1.5, 1.5); // The field clock must not be advanced by a future rider stroke.

    const auto later = seek(5.5f, false, .0275f);
    require(later.size() == 1 && later.front().segments == 3, "A skipped airborne contact bridged the gap");
    check_press(5.5, 5.5);
    const auto end = seek(259.f, false, 2.535f);
    require(end.size() == 2 && end[0].segments == 255 && end[1].segments == 2,
            "Forward jump omitted sections across the mesh boundary");
    const auto tail_draw = end.back().draw;
    const auto writes_at_end = renderer.mesh_writes;

    const auto reverse = seek(2.75f, true, -.01f);
    require(reverse.size() == 1 && reverse.front().draw.mesh == head_draw.mesh &&
            reverse.front().draw.indexCount == head_draw.indexCount,
            "Reverse seek drew future ribbon indices or replaced its mesh");
    check_press(2.75, 2.75);
    snow.reposition(); // The host resets all result riders, even those already traversed before a wrap.
    require(snow.prepare_tracks().empty(), "Reposition retained future ribbon triangles");
    check_press(0., 0.);
    const auto restored = seek(259.f, false, 2.59f);
    require(restored.size() == 2 && restored.back().draw.mesh == tail_draw.mesh &&
            restored.back().draw.indexCount == tail_draw.indexCount && renderer.mesh_writes == writes_at_end,
            "Replaying an already visited prefix rebuilt its meshes");
    snow.reset();
    require(snow.prepare_tracks().empty(), "Retry retained the immutable review range");
}

void wobble_recovery(CourseSource& source, const CourseScene& scene, TrailPictures& renderer, const PoseSampler& rig) {
    Trajectory route;
    for (float z : {4.f, 4.125f, 5.625f, 5.75f, 7.25f, 8.75f})
        route.points.push_back({5, 0, z});
    route.orientations.assign(route.points.size(), glm::mat3(1.f));
    route.no_contact.assign(route.points.size(), 0);

    ReplayMarks recorded;
    recorded.load(source, route, &scene.ground_surface, 0, true);
    LiveSnow review(source, scene, BoardTracks::persistent, false, 0, {.25f, .5f}, nullptr, PowderPlume::Detail::rider);
    PowderField field, reference;
    const auto packed = [&](float z) {
        constexpr auto side = PowderField::size;
        constexpr float cells_per_metre = side / PowderField::extent;
        const auto index = (unsigned(z * cells_per_metre) * side + unsigned(5.f * cells_per_metre)) * 4;
        return field.pixels()[index + 1] != 0;
    };
    const auto check = [&](float tick, unsigned segments, bool reverse) {
        renderer.draws.clear();
        require(recorded.draw(renderer, tick) == segments, "Enhanced marks lost continuous track or joined a cut");
        review.step_review(rig, ReviewFrame{.path = route, .cursor = tick}, reverse, reverse ? -.01f : .01f);
        const auto chunks = review.prepare_tracks();
        require(chunks.size() == 1 && chunks.front().segments == segments,
                "Review seek joined opposite sides of a cut or hid an earlier scar");
        field.clear({0, 0}, tick, 0, 0);
        reference.clear({0, 0}, tick, 0, 0);
        review.press(field, tick);
        recorded.press(reference, tick);
        require(std::ranges::equal(field.pixels(), reference.pixels()) &&
                packed(4.125f) && !packed(4.875f) && packed(5.625f) == (tick >= 2),
                "A short recovery erased old powder, connected the gap, or leaked a future stamp");
    };
    check(2, 1, false);
    check(5, 4, false);
    check(1, 1, true);
    check(5, 4, false);

    ReplayMarks plain;
    plain.load(source, route, &scene.ground_surface);
    require(plain.draw(renderer, 5) == 5, "Plain recorded trail acquired an Enhanced cut");
}

void offset_deck_recovery(const Installation& game, const HeightField& grid) {
    constexpr std::size_t cut = 96;
    Trajectory path;
    path.points.assign(cut + 2, {8, 0, 6.5f});
    path.orientations.assign(path.points.size(), glm::mat3(1.f));
    path.no_contact.assign(path.points.size(), 0);
    path.points[cut - 1].y = -.125f;
    path.no_contact[cut - 1] = 1;
    for (auto i : {cut, cut + 1}) {
        path.points[i].z = 8.f;
        path.orientations[i] = glm::mat3(-1,0,0, 0,1,0, 0,0,-1);
    }
    PoseSampler rig(game, "offset_rider.txt", std::vector<ReplayAnimation>(path.points.size()));
    const auto before = rig.published_board(path, {.placement = cut - 1});
    const auto after = rig.published_board(path, {.placement = cut});
    require(glm::length(after.position - before.position) < 1.f,
            "Deck fixture moved as far as the body instead of pivoting back");

    Trajectory destination;
    destination.points = {path.points[cut], path.points[cut]};
    destination.orientations.assign(2, path.orientations[cut]);
    destination.no_contact.assign(2, 0);
    SnowCover cover;
    cover.softness[0] = 1;
    BoardCoatingReplay coating, rested;
    const float fresh = rested.sample(grid, cover, destination, 0, 0, &rig);
    require(fresh > 0 && coating.sample(grid, cover, path, cut - 1, 0, &rig) > fresh,
            "The approaching deck did not carry snow into the recovery");
    coating.sample(grid, cover, path, cut, 0, &rig);
    require(coating.map().cells == rested.map().cells,
            "A body cut transferred coating or splashed the freshly planted deck");
}

void recorded_powder(const fs::path& root) {
    make_powder_assets(root);
    const Installation game(root);
    TrailPictures renderer;
    TextureLibrary textures(game, renderer);
    const HeightField grid{16, 16, 4.f, std::vector<float>(16 * 16)};
    CourseSource source{game, grid, {}, {}, "day", {}, textures, renderer, ModelAxes(Settings{})};
    source.cover.spray[0].dust = 1;
    CourseScene scene;
    scene.lighting.view = glm::mat4(1.f);

    Trajectory recording;
    for (float z : {4.f, 5.f, 6.f, 7.f, 8.f, 9.f, 13.f, 14.f})
        recording.points.push_back({8, 0, z});
    recording.orientations.assign(recording.points.size(), glm::mat3(1.f));
    recording.no_contact = {1, 1, 1, 0, 0, 1, 1, 0};
    PoseSampler rig(game, "rider.txt", std::vector<ReplayAnimation>(recording.points.size()));
    BoardEffects effects;
    effects.load(source, scene, false, true, 0, {.25f, .5f}, &rig);

    const auto seek = [&](std::size_t tick) {
        effects.seek(grid, source.cover, recording, tick);
        renderer.draws.clear();
        return effects.draw(renderer, 0).particles;
    };
    const auto z = [&](unsigned puff) {
        return renderer.vertices.at(renderer.draws.at(0).mesh).at(4 * puff).position.z;
    };
    require(seek(3) == 0, "An odd grounded record ended flight before the segment changed");
    require(seek(4) == 1 && std::abs(z(0) - 7.f) < 1e-4f,
            "Landing dust did not use the preceding board placement");
    require(seek(5) == 2 && std::abs(z(1) - 9.f) < 1e-4f,
            "An odd airborne record cut off the grounded segment's second puff");
    require(seek(6) == 2 && std::abs(z(1) - 9.1f) < 1e-4f,
            "The second puff used the odd record's four-times-faster segment");
    const auto sequential = std::array{z(0), z(1)};
    require(seek(0) == 0 && seek(6) == 2 && std::array{z(0), z(1)} == sequential,
            "Rewind and skipped-frame catch-up changed the recorded powder history");
    require(seek(6) == 2 && std::array{z(0), z(1)} == sequential,
            "Repeated drawing aged recorded powder");
    require(seek(7) == 2, "The odd final record replaced its segment's flight state");

    // A landing can have both a surface strip and airborne snow in one frame.
    {
        BoardEffects landing;
        landing.load(source, scene, true, true, 0, {.25f, .5f}, &rig);
        renderer.draws.clear();
        const auto before = renderer.mesh_writes;
        require(!landing.draw_board_trail(renderer) && renderer.draws.empty() && renderer.mesh_writes == before,
                "Empty board marks uploaded or submitted a mesh");
        landing.seek(grid, source.cover, recording, 5);
        const auto segments = landing.draw_board_trail(renderer);
        require(segments && renderer.draws.size() == 1 && renderer.draws.front().submitInOrder,
                "Landing marks did not draw alone before the rider");
        const auto stats = landing.draw(renderer, segments);
        require(stats.trail_segments == segments && stats.particles == 2 && renderer.draws.size() == 2 &&
                !renderer.draws.back().submitInOrder && renderer.draws.front().mesh != renderer.draws.back().mesh,
                "Late powder pass lost particles or repeated the landing strip");
    }

    // A results actor emits using this dispatch's contact and motion, but
    // from the already-published board. The cone takes effect afterward.
    const auto review_step = [&](std::size_t tick, float dispatch_time) {
        const auto pair = replay_pair(recording.points.size(), tick);
        const auto& point = recording.points[tick];
        const ReviewFrame frame{.path = recording, .pair = pair, .cursor = float(tick),
                                .origin = {point.x, point.y, point.z},
                                .velocity = replay_velocity(recording.points, pair.current),
                                .airborne = bool(recording.no_contact[pair.current]), .visible = tick < 4,
                                .rig = RecordedRig::after(recording.points.size(), tick),
                                .board_before = RecordedRig::before(recording.points.size(), tick),
                                .helpers_before = {}, .visible_before = tick <= 4};
        effects.step_review(grid, source.cover, rig, frame, frame.visible_before, false, dispatch_time, nullptr);
    };
    effects.reset();
    for (std::size_t tick = 0; tick <= 5; ++tick) {
        review_step(tick, .01f);
        effects.present();
        if (tick < 4) continue;
        renderer.draws.clear();
        require(effects.draw(renderer, 0).particles == 1, "A cone transition aged or emitted powder on the wrong tick");
        require(std::abs(z(0) - (tick == 4 ? 7.f : 7.1f)) < 1e-4f,
                "Review powder used the next board or the wrong segment velocity");
    }

    effects.reset();
    effects.present(); // An empty paint cannot replace the initial sampling handshake.
    for (unsigned i = 0; i < 4; ++i) review_step(4, .01f);
    effects.present();
    require(effects.draw(renderer, 0).particles == 0, "Dispatches armed grounded powder before the first nonempty paint");

    review_step(4, -.01f);
    review_step(4, 0);
    review_step(4, -.02f);
    effects.present();
    renderer.draws.clear();
    require(effects.draw(renderer, 0).particles == 2 &&
            std::abs(z(0) - 7.2f) < 1e-4f && std::abs(z(1) - 7.f) < 1e-4f,
            "Paused or reverse review dispatches changed the birth count or batched ages");
    effects.present();
    renderer.draws.clear();
    require(effects.draw(renderer, 0).particles == 2 &&
            std::abs(z(0) - 7.2f) < 1e-4f && std::abs(z(1) - 7.f) < 1e-4f,
            "A second paint aged powder without an intervening dispatch");

    source.cover.softness[0] = .75f;
    auto& terrain = scene.ground_surface.levels[0];
    terrain.columns = terrain.rows = 16;
    terrain.points.assign(17 * 17, {0, {0, -1, 0}, 0xffffffff, {0, 0, 255, 0}});
    LiveSnow snow(source, scene, BoardTracks::persistent, false, 0, {.25f, .5f}, nullptr, PowderPlume::Detail::rider);
    const auto contact = [&](float z) {
        snow.step_review(rig, ReviewFrame{.path = recording, .origin = {8.4f, 0, z}}, false, .01f);
    };
    for (unsigned i = 0; i <= 257; ++i) contact(8.1f + float(i) * .049f);
    const auto complete = snow.prepare_tracks();
    require(complete.size() == 2 && complete[0].segments == 256 && complete[1].segments == 1,
            "Terrain-clipped triangles changed the persistent mesh cadence");
    const float seam_z = 8.1f + 256.f * .049f;
    const auto seam = [&](const PersistentTrackChunk& chunk) -> const render::Vertex& {
        const auto& points = renderer.vertices.at(chunk.draw.mesh);
        const auto center = std::ranges::find_if(points, [&](const auto& point) {
            return std::abs(point.position.z - seam_z) < 1e-5f && std::abs(point.uv0.x - .5f) < 1e-6f;
        });
        require(center != points.end(), "Live chunk dropped its packed bed at the seam");
        return *center;
    };
    require(seam(complete[0]).position == seam(complete[1]).position &&
            seam(complete[0]).uv0 == seam(complete[1]).uv0 && seam(complete[0]).color == seam(complete[1]).color,
            "Live chunk restart changed the snow profile at the retained edge");
    snow.reposition();
    contact(seam_z + .2f);
    require(snow.prepare_tracks()[1].segments == 1, "Reposition joined separate tracks across a small gap");
    snow.reset();
    require(snow.prepare_tracks().empty(), "Restart retained persistent tracks from an earlier ride");
    wobble_review(source, scene, renderer, rig);
    wobble_recovery(source, scene, renderer, rig);
    wobble_pivot(source, scene);
    wobble_reversal(source, scene, renderer);
    wobble_stamps(source, scene);
    offset_deck_recovery(game, grid);
}
void wobble_touchdown(const fs::path& root) {
    const Installation game(root);
    TrailPictures renderer;
    TextureLibrary textures(game, renderer);
    const HeightField grid{16, 16, 4.f, std::vector<float>(16 * 16)};
    CourseSource source{game, grid, {}, {}, "day", {}, textures, renderer, ModelAxes(Settings{})};
    // Only the right tile is snow. Its boundary lies between either adjacent
    // publication and the actual touchdown, at just over 8.23 m.
    constexpr std::array<std::uint8_t, 20> tile{2,0,0,0, 1,0,0,0, 0,0,0,0, 1,0,0,0, 255,0,1,0};
    const MaterialMap cover(MaterialTiles::from_bytes({reinterpret_cast<const char*>(tile.data()), tile.size()}, 2));
    source.cover.map = &cover;
    source.cover.set_world_extent(17.f, 64.f);
    CourseScene scene;
    scene.wobble_snow = true;
    scene.ground_surface.palette[1].powder = .2f;

    Trajectory route;
    route.points = {{7.6f, -.6f, 5}, {8.f, -.4f, 5}, {8.4f, 0, 5}, {8.f, 0, 5}};
    route.orientations.assign(route.points.size(), glm::mat3(1.f));
    route.no_contact = {1, 1, 0, 0};
    PoseSampler rig(game, "rider.txt", std::vector<ReplayAnimation>(route.points.size()));
    BoardEffects effects;
    effects.load(source, scene, false, true, 0, {.14f, .55f}, &rig);

    effects.seek(grid, source.cover, route, 1);
    require(effects.powder_plume()->clumps().empty(), "Wobble powder launched before touchdown");
    effects.seek(grid, source.cover, route, 2);
    require(!effects.powder_plume()->clumps().empty(),
            "Wobble powder sampled the bare surface under a neighboring board publication");
}

void powder_billboards(const fs::path& root) {
    make_powder_assets(root);
    constexpr std::array<std::uint8_t, 34> tga{
        0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 2, 0, 32, 0x28,
        255, 255, 255, 0x8f, 255, 255, 255, 0x3e, 255, 255, 255, 0x24, 255, 255, 255, 0xf1};
    write(root / "puff.tga", {reinterpret_cast<const char*>(tga.data()), tga.size()});

    Trajectory recording;
    for (float z : {4.f, 5.f, 6.f, 7.f, 8.f, 9.f, 13.f, 14.f})
        recording.points.push_back({8, 0, z});
    recording.orientations.assign(recording.points.size(), glm::mat3(1.f));
    recording.no_contact = {1, 1, 1, 0, 0, 1, 1, 0};
    const HeightField grid{16, 16, 4.f, std::vector<float>(16 * 16)};
    CourseScene scene;
    // A rolled and translated rigid view: world +Y becomes eye right, +X becomes eye up.
    scene.lighting.view = {{0, 1, 0, 0}, {1, 0, 0, 0}, {0, 0, -1, 0}, {2, -3, 0, 1}};

    for (bool null_texture : {false, true}) {
        write(root / "data/snow_effect/particles/dust_mover_config.txt",
              null_texture ? "null_texture=1; resistance_constant=0;" :
                             R"(null_texture=0; resistance_constant=0; particle="puff.tga";)");
        const Installation game(root);
        TrailPictures renderer;
        TextureLibrary textures(game, renderer, {.depth = TextureDepth::high_color});
        CourseSource source{game, grid, {}, {}, "day", {}, textures, renderer, ModelAxes(Settings{})};
        source.cover.spray[0].dust = 1;
        PoseSampler rig(game, "rider.txt", std::vector<ReplayAnimation>(recording.points.size()));
        BoardEffects effects;
        effects.load(source, scene, false, true, 0, {.25f, .5f}, &rig);

        effects.seek(grid, source.cover, recording, 3);
        require(effects.draw(renderer, 0).particles == 0 && renderer.draws.empty(), "Empty powder pool drew a quad");
        effects.seek(grid, source.cover, recording, 5);
        require(effects.draw(renderer, 0).particles == 2 && renderer.draws.size() == 1, "Powder puffs split across draws");
        const auto& draw = renderer.draws.front();
        const auto& material = draw.material;
        const auto& vertices = renderer.vertices.at(draw.mesh);
        require(vertices.size() == 8 && draw.indexCount == 12 &&
                renderer.last_indices == std::vector<std::uint32_t>{0, 1, 3, 1, 2, 3, 4, 5, 7, 5, 6, 7},
                "Powder draw changed the BR–TL diagonal or reused indices from another slot");
        require(material.blend == render::BlendMode::AlphaBlend && material.depthTest && !material.depthWrite &&
                !material.lit && material.fog == render::FogMode::None, "Powder must blend baked color over tested depth");
        if (null_texture) {
            require(!material.baseTexture && renderer.textures.empty(), "Untextured powder sampled an asset");
        } else {
            require(material.baseTexture && material.mipFilter == render::MipFilter::None &&
                    renderer.textures.at(material.baseTexture - 1) == "puff.tga" &&
                    renderer.first_texel_alpha.at(material.baseTexture - 1) == 0x8f,
                    "Powder sampled global mipmaps or lost its 8888 texture precision");
        }

        const auto eye_from_mesh = scene.lighting.view * draw.model;
        constexpr std::array<glm::vec2, 4> uv{{{0, 0}, {1, 0}, {1, 1}, {0, 1}}};
        const auto near = [](float a, float b) { return std::abs(a - b) < 1e-4f; };
        for (unsigned i = 0; i < 2; ++i) {
            const auto quad = std::span(vertices).subspan(i * 4, 4);
            const auto eye = [&](unsigned j) { return eye_from_mesh * glm::vec4(quad[j].position, 1); };
            const auto bl = eye(0), br = eye(1), tr = eye(2), tl = eye(3);
            require(br.x > bl.x && tl.y > bl.y && near(br.x - bl.x, tl.y - bl.y) &&
                    near(bl.x, tl.x) && near(br.x, tr.x) && near(bl.y, br.y) && near(tl.y, tr.y),
                    "Powder square is inverted or not aligned to the rolled eye axes");
            require(near(bl.z, i ? -9.f : -7.1f), "Powder puffs were sorted by camera depth instead of pool slot");
            for (unsigned j = 0; j < 4; ++j)
                require(quad[j].uv0 == uv[j] && near(eye(j).z, bl.z) && quad[j].color == quad[0].color,
                        "Powder corner lost its original UV, depth or slot color");
        }
    }
}
} // namespace
int main() try {
    QTemporaryDir directory;
    require(directory.isValid(), "Cannot create rider trail fixture");
    const fs::path root(directory.path().toStdString());
    make_assets(root);
    rider_marks(root);
    recorded_powder(root);
    wobble_touchdown(root);
    powder_billboards(root / "powder-draw");
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
