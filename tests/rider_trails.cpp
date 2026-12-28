#include "snow.hpp"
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
#include <iostream>
#include <map>
#include <stdexcept>

namespace {
using namespace boarder;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

class TrailPictures final : public render::IRenderer {
    [[noreturn]] static void unexpected() { throw std::runtime_error("Unexpected rider trail renderer call"); }
public:
    render::TextureHandle createTexture(const render::TextureDesc& desc) override {
        textures.emplace_back(desc.debugName);
        first_texel_alpha.push_back(desc.pixels[3]);
        return static_cast<render::TextureHandle>(textures.size());
    }
    render::MeshHandle createMesh(const render::MeshDesc&) override {
        vertices.try_emplace(++next_mesh);
        return next_mesh;
    }
    void updateMesh(render::MeshHandle mesh, std::span<const render::Vertex> points,
                    std::span<const std::uint32_t> indices) override {
        vertices.at(mesh).assign(points.begin(), points.end());
        last_indices.assign(indices.begin(), indices.end());
    }
    void draw(const render::DrawItem& item) override { draws.push_back(item); }
    void destroyMesh(render::MeshHandle mesh) override { vertices.erase(mesh); }
    void destroyTexture(render::TextureHandle) override {}
    bool deviceLost() const override { return false; }
    render::Backend backend() const override { unexpected(); }
    const render::Capabilities& capabilities() const override { unexpected(); }
    void updateTexture(render::TextureHandle, std::span<const std::uint8_t>) override { unexpected(); }
    bool beginFrame(const glm::vec4&) override { unexpected(); }
    void setViewport(const render::Rect&) override { unexpected(); }
    void setScene(const render::SceneParams&) override { unexpected(); }
    void setCanvas(glm::vec2, const render::Rect&) override { unexpected(); }
    void sprite(const render::Sprite&) override { unexpected(); }
    void endFrame() override { unexpected(); }
    bool readback(std::vector<std::uint8_t>&, int&, int&) override { unexpected(); }
    void resize(int, int) override { unexpected(); }
    void setVsync(bool) override { unexpected(); }
    render::FrameStats stats() const override { unexpected(); }
    render::RendererProfile profile() const override { unexpected(); }

    std::vector<std::string> textures;
    std::vector<std::uint8_t> first_texel_alpha;
    std::vector<std::uint32_t> last_indices;
    std::map<render::MeshHandle, std::vector<render::Vertex>> vertices;
    std::vector<render::DrawItem> draws;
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

void rider_marks(const fs::path& root) {
    make_assets(root);
    const Installation game(root);
    TrailPictures renderer;
    TextureLibrary textures(game, renderer);
    const HeightField grid{16, 16, 4.f, std::vector<float>(16 * 16)};
    CourseSource source{game, grid, {}, {}, "day", {}, textures, renderer, ModelAxes(Settings{})};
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
}

void make_powder_assets(const fs::path& root) {
    const auto effects = root / "data/snow_effect/particles";
    fs::create_directories(effects);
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
    )");
    write(root / "rider.txt", "uniform_scale=1; board_offset={0,0,0};");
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
        return effects.draw(renderer).particles;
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
        effects.step_review(grid, source.cover, rig, frame, frame.visible_before, false, dispatch_time);
    };
    effects.reset();
    for (std::size_t tick = 0; tick <= 5; ++tick) {
        review_step(tick, .01f);
        effects.present();
        if (tick < 4) continue;
        renderer.draws.clear();
        require(effects.draw(renderer).particles == 1, "A cone transition aged or emitted powder on the wrong tick");
        require(std::abs(z(0) - (tick == 4 ? 7.f : 7.1f)) < 1e-4f,
                "Review powder used the next board or the wrong segment velocity");
    }

    effects.reset();
    effects.present(); // An empty paint cannot replace the initial sampling handshake.
    for (unsigned i = 0; i < 4; ++i) review_step(4, .01f);
    effects.present();
    require(effects.draw(renderer).particles == 0, "Dispatches armed grounded powder before the first nonempty paint");

    review_step(4, -.01f);
    review_step(4, 0);
    review_step(4, -.02f);
    effects.present();
    renderer.draws.clear();
    require(effects.draw(renderer).particles == 2 &&
            std::abs(z(0) - 7.2f) < 1e-4f && std::abs(z(1) - 7.f) < 1e-4f,
            "Paused or reverse review dispatches changed the birth count or batched ages");
    effects.present();
    renderer.draws.clear();
    require(effects.draw(renderer).particles == 2 &&
            std::abs(z(0) - 7.2f) < 1e-4f && std::abs(z(1) - 7.f) < 1e-4f,
            "A second paint aged powder without an intervening dispatch");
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
        require(effects.draw(renderer).particles == 0 && renderer.draws.empty(), "Empty powder pool drew a quad");
        effects.seek(grid, source.cover, recording, 5);
        require(effects.draw(renderer).particles == 2 && renderer.draws.size() == 1, "Powder puffs split across draws");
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
    rider_marks(root);
    recorded_powder(root);
    powder_billboards(root / "powder-draw");
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
