#include "world.hpp"

#include <array>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
using glm::vec3;
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

struct Directory {
    fs::path root;
    Directory() {
        auto pattern = (fs::temp_directory_path() / "boarder-detail-XXXXXX").string();
        require(mkdtemp(pattern.data()), "Cannot create detail fixture");
        root = pattern;
    }
    ~Directory() { std::error_code error; fs::remove_all(root, error); }
};

void shadow_settings() {
    Directory temp;
    const auto data = temp.root / "data";
    fs::create_directories(data);
    const auto preset = data / "medium_config.txt";
    std::ofstream(preset) << "player_shadow = 0;\n";
    auto quality = original_course_quality(Installation(temp.root));
    require(!quality.player_shadow && quality.ai_shadow, "player switch overwrote AI shadow default");

    std::ofstream(data / "detail_config.txt") << "player_shadow = 0;\nai_shadow = 0;\n";
    std::ofstream(preset) << "player_shadow = 1;\n";
    quality = original_course_quality(Installation(temp.root));
    require(quality.player_shadow && !quality.ai_shadow, "preset lost detail AI shadow setting");

    std::ofstream(preset) << "ai_shadow = 1;\n";
    quality = original_course_quality(Installation(temp.root));
    require(!quality.player_shadow && quality.ai_shadow, "AI preset ignored or coupled to player shadows");

    fs::create_directories(temp.root / "saved_data");
    std::ofstream(temp.root / "saved_data/defaults.txt")
        << "default_gfx_quality = \"ID_GRAPHICS_QUALITY_SELECTION_CUSTOM\";\n";
    std::ofstream(data / "detail_config.txt") << "ai_shadow = 0;\n";
    quality = original_course_quality(Installation(temp.root));
    require(quality.player_shadow && !quality.ai_shadow, "custom shadows used standard preset");
}

void placement_settings() {
    Directory temp;
    fs::create_directories(temp.root / "data");
    fs::create_directories(temp.root / "saved_data");
    const auto defaults = temp.root / "saved_data/defaults.txt";
    const auto detail = temp.root / "data/detail_config.txt";
    std::ofstream(temp.root / "data/high_config.txt")
        << "object_location_offset_x = 32; object_location_offset_z = -2.25;";
    std::ofstream(defaults) << "default_gfx_quality = \"ID_GRAPHICS_QUALITY_SELECTION_HIGH\";";
    require(object_location_offset(Installation(temp.root)) == vec3(32, 0, -2.25f),
            "Missing detail file discarded the installed preset's placement");

    std::ofstream(detail) << "object_location_offset_x = +4; object_location_offset_x = -1.5;"
                             "Object_location_offset_z = 50; object_location_offset_y = 25;";
    require(object_location_offset(Installation(temp.root)) == vec3(-1.5f, 0, -2.25f),
            "Gameplay detail reload must replace only the named horizontal component");
    std::ofstream(defaults) << "default_gfx_quality = \"ID_GRAPHICS_QUALITY_SELECTION_CUSTOM\";";
    std::ofstream(temp.root / "data/medium_config.txt") << "object_location_offset_z = 7;";
    require(object_location_offset(Installation(temp.root)) == vec3(-1.5f, 0, 0),
            "Custom placement inherited a named preset");
}

void installed_detail() {
    Directory temp;
    const auto data = temp.root / "data";
    fs::create_directories(data);
    fs::create_directories(temp.root / "saved_data");
    const auto defaults = temp.root / "saved_data/defaults.txt";
    std::ofstream(defaults) << "default_graphics_detail = \"ID_GRAPHICS_DETAIL_HIGH\";";
    auto quality = original_course_quality(Installation(temp.root));
    require(quality.preset == GameDetail::standard && quality.visibility_width == 300 &&
            quality.ground_detail == 2 && !quality.enable_fog && quality.enable_texturing &&
            quality.snowflake_amount == 1 &&
            quality.textures == TextureChoice{TextureResolution::medium, TextureDepth::indexed},
            "absent quality key and files did not retain the registered defaults");

    std::ofstream(defaults) << "default_gfx_quality = \"ID_GRAPHICS_QUALITY_SELECTION_CUSTOM\";"
                               "default_gfx_quality = \"ID_GRAPHICS_QUALITY_SELECTION_HIGH\";"
                               "Default_gfx_quality = \"ID_GRAPHICS_QUALITY_SELECTION_LOW\";";
    std::ofstream(data / "detail_config.txt")
        << "visibility_cube_width = +2.5e2; ground_detail = +3; enable_fog = +1; enable_texturing = 0;"
           "amount_of_snowflakes = 1.25; player_shadow = 0; ai_trail = 0; ai_particles = 0;"
           "texture_resolution = \"Very high\"; texture_type = \"24 Bit\";";
    quality = original_course_quality(Installation(temp.root));
    require(quality.preset == GameDetail::high && quality.visibility_width == 250 &&
            quality.ground_detail == 3 && quality.enable_fog && !quality.enable_texturing &&
            quality.snowflake_amount == 1.25f && !quality.player_shadow && !quality.ai_trail &&
            !quality.ai_particles && quality.textures == TextureChoice{TextureResolution::high, TextureDepth::true_color},
            "absent installed preset changed inherited detail or texture fields");

    std::ofstream(data / "high_config.txt")
        << "player_shadow = 0; player_shadow = 1; Player_shadow = 0;"
           "ground_detail = 1; ground_detail = 4; texture_type = \"Compressed\"; texture_type = \"\";"
           "texture_resolution = \"Very high\"; texture_resolution = \"Low\"; ai_particles = 1;";
    quality = original_course_quality(Installation(temp.root));
    require(quality.player_shadow && quality.ground_detail == 4 && quality.visibility_width == 250 &&
            !quality.ai_trail && quality.ai_particles &&
            quality.textures == TextureChoice{TextureResolution::very_low, TextureDepth::indexed},
            "preset did not apply exact identifiers in file order");
}

void graphics_settings() {
    Directory temp;
    const auto data = temp.root / "data";
    fs::create_directories(data);
    fs::create_directories(temp.root / "saved_data");
    const auto defaults = temp.root / "saved_data/defaults.txt";
    const auto detail = data / "detail_config.txt";
    OriginalGraphics options;
    options.preset = GameDetail::custom;
    std::ofstream(defaults) << "default_gfx_quality = 1;\n";
    auto quality = original_course_quality(Installation(temp.root), options);
    require(quality.player_trail && quality.player_snow_particles && quality.volumetric_shadows &&
            quality.textures == TextureChoice{TextureResolution::medium, TextureDepth::indexed},
            "custom without detail file did not use registered defaults");

    struct Choice {
        const char* resolution;
        const char* depth;
        TextureChoice expected;
    };
    constexpr Choice choices[]{
        {"Low", "256 Colors", {TextureResolution::very_low, TextureDepth::indexed}},
        {"Normal", "16 Bit", {TextureResolution::low, TextureDepth::high_color}},
        {"High", "24 Bit", {TextureResolution::medium, TextureDepth::true_color}},
        {"Very high", "Compressed", {TextureResolution::high, TextureDepth::compressed}},
        {"unknown", "unknown", {TextureResolution::medium, TextureDepth::indexed}},
    };
    for (const auto& choice : choices) {
        std::ofstream(detail) << "texture_resolution = \"" << choice.resolution
                              << "\";\ntexture_type = \"" << choice.depth << "\";\n";
        require(original_course_quality(Installation(temp.root), options).textures == choice.expected,
                "custom texture choice read incorrectly");
    }

    std::ofstream(detail) << "visibility_cube_width = 432;\nplayer_trail = 0;\nplayer_snow_particles = 0;\n"
                            "volumetric_shadows = 0;\ntexture_resolution = \"Normal\";\ntexture_type = \"24 Bit\";\n";
    options.depth = TextureDepth::compressed;
    options.player_trail = true;
    options.player_lit = false;
    options.player_shadow = false;
    options.volumetric_shadows = true;
    options.snowflakes_lit = false;
    quality = original_course_quality(Installation(temp.root), options);
    require(quality.textures == TextureChoice{TextureResolution::low, TextureDepth::compressed} &&
            quality.player_trail && !quality.player_lit && !quality.player_shadow && quality.volumetric_shadows &&
            !quality.snowflakes_lit && !quality.player_snow_particles && quality.ai_shadow && quality.ai_trail,
            "partial custom controls lost detail settings or affected AI");

    options.resolution = TextureResolution::high;
    options.preset = GameDetail::installed;
    std::ofstream(defaults) << "default_gfx_quality = \"ID_GRAPHICS_QUALITY_SELECTION_CUSTOM\";\n";
    quality = original_course_quality(Installation(temp.root), options);
    require(quality.preset == GameDetail::custom && quality.textures.resolution == TextureResolution::high &&
            quality.player_trail && !quality.player_lit, "installed custom ignored overrides");

    struct Preset {
        GameDetail selection;
        const char* name;
        const char* file;
        unsigned ground;
        TextureResolution resolution;
    };
    constexpr Preset presets[]{
        {GameDetail::low, "LOW", "low_config.txt", 1, TextureResolution::very_low},
        {GameDetail::standard, "STANDARD", "medium_config.txt", 2, TextureResolution::low},
        {GameDetail::high, "HIGH", "high_config.txt", 3, TextureResolution::medium},
        {GameDetail::very_high, "VERY_HIGH", "very_high_config.txt", 4, TextureResolution::medium},
    };
    for (const auto& preset : presets) {
        std::ofstream(data / preset.file) << "ground_detail = " << preset.ground << ";\nplayer_snow_particles = 1;\n";
        options.preset = preset.selection;
        quality = original_course_quality(Installation(temp.root), options);
        require(quality.preset == preset.selection && quality.ground_detail == preset.ground &&
                quality.textures == TextureChoice{preset.resolution, TextureDepth::high_color} &&
                quality.visibility_width == 432 && quality.player_snow_particles && !quality.player_trail &&
                quality.player_lit && quality.player_shadow && !quality.volumetric_shadows && quality.snowflakes_lit,
                "named preset mixed in custom controls or discarded inherited fields");
        std::ofstream(defaults) << "default_gfx_quality = \"ID_GRAPHICS_QUALITY_SELECTION_" << preset.name << "\";\n";
        options.preset = GameDetail::installed;
        const auto installed = original_course_quality(Installation(temp.root), options);
        require(installed.preset == preset.selection && installed.ground_detail == preset.ground &&
                installed.textures == quality.textures && !installed.player_trail, "installed selection not resolved");
    }

    std::ofstream(defaults) << "default_gfx_quality = \"unexpected\";\n";
    std::ofstream(data / "medium_config.txt") << "texture_type = \"Compressed\";\n";
    quality = original_course_quality(Installation(temp.root));
    require(quality.preset == GameDetail::standard &&
            quality.textures == TextureChoice{TextureResolution::low, TextureDepth::compressed},
            "unknown preset fallback or partial texture override lost");

    const auto invalid = [&] {
        try { original_course_quality(Installation(temp.root)); }
        catch (const std::runtime_error&) { return true; }
        return false;
    };
    std::ofstream(detail) << "texture_resolution = 1;\n";
    require(invalid(), "unquoted texture name accepted");
    std::ofstream(detail) << "player_trail = \"yes\";\n";
    require(invalid(), "malformed detail flag accepted");
    for (const auto* bad : {"player_trail = 1; player_trail = 2;", "player_shadow = 0.5;",
                            "ground_detail = 2.0;", "amount_of_snowflakes = nan;",
                            "visibility_cube_width = +-1;", "visibility_cube_width = 0;"}) {
        std::ofstream(detail) << bad;
        require(invalid(), "invalid detail assignment was ignored");
    }
    std::ofstream(detail) << "player_trail = 1;\n";
    std::ofstream(defaults) << "default_gfx_quality = 1; default_gfx_quality = \"ID_GRAPHICS_QUALITY_SELECTION_LOW\";";
    require(invalid(), "malformed installed preset accepted");
    fs::remove(defaults);
    fs::remove(data / "medium_config.txt");
    options.preset = GameDetail::standard;
    try {
        original_course_quality(Installation(temp.root), options);
    } catch (const std::runtime_error&) {
        return;
    }
    throw std::runtime_error("missing explicitly selected preset silently ignored");
}

void cells() {
    const auto visible = SceneryCells::visible({29, -29, 2}, 225);
    const auto point = [](float x, float y) {
        const vec3 p(x, y, 1);
        return SceneryCells({p, p});
    };
    // The cube ends at 127.5; the last overlapping leaf ends at 128.
    require(visible.intersects(point(127.9f, 1)) && !visible.intersects(point(128.1f, 1)), "leaf edge");
    require(!visible.intersects(point(112, 1)), "point exactly on a shared face");
    require(visible.intersects(SceneryCells({{127, 0, 1}, {134, 1, 2}})), "partly visible object");
    require(visible.intersects(point(3, 120)), "negative height rounded down instead of toward zero");
    require(SceneryCells::visible({30, 0, 0}, 225).intersects(point(145, 1)), "snap boundary");
    require(!SceneryCells::visible({-30, 0, 0}, 225).intersects(point(120, 1)), "negative snap boundary");
    require(!SceneryCells::visible({4090, 0, 0}, 225).intersects(point(4100, 1)), "outside root");
}

void snow_clipping() {
    // Exact perspective coefficients: near 1, far 257, aspect 2:1.
    glm::mat4 projection(0.f);
    projection[0][0] = .5f;
    projection[1][1] = 1.f;
    projection[2] = {0, 0, -129.f / 128, -1};
    projection[3][2] = -257.f / 128;
    const SnowClipPlanes clip(projection, glm::mat4(1.f));
    require(clip.visible({0, 0, -1}) && clip.visible({0, 0, -257}), "snow on depth planes");
    // One float beyond far: rounding the projected Z would admit this point.
    require(!clip.visible({0, 0, -257.f - 1.f / 32768}) && !clip.visible({0, 0, -.999f}),
            "snow escaped depth planes");
    // Look along +X from (10, 2, 0). A flake at depth 4 spans no area
    // for culling even if its billboard would overlap the left edge.
    glm::mat4 view(1.f);
    view[0] = {0, 0, -1, 0};
    view[2] = {1, 0, 0, 0};
    view[3] = {0, -2, 10, 1};
    const SnowClipPlanes turned(projection, view);
    require(turned.visible({14, 5.99f, -7.99f}), "snow clipping lost camera pose or aspect");
    require(turned.visible({14, 6, -8}) && turned.visible({14, -2, 8}),
            "snow on transformed clip corners");
    require(!turned.visible({14, std::nextafter(6.f, 7.f), 0}) &&
            !turned.visible({14, std::nextafter(-2.f, -3.f), 0}) &&
            !turned.visible({14, 2, std::nextafter(-8.f, -9.f)}) &&
            !turned.visible({14, 2, std::nextafter(8.f, 9.f)}),
            "snow one float outside a transformed side plane");
    require(!turned.visible({6, 2, 0}), "snow behind camera escaped clipping");
}

void trimesh_slots() {
    const TrimeshSlots mesh_slots(parse_settings("model.txt",
        "hx_mesh_name_lod0 = \"old\"; hx_mesh_name_lod0 = \"not_defined\";"
        "hx_mesh_name_lod2 = \"fir\"; hx_mesh_name_lod2 = \"pine\"; HX_mesh_name_lod1 = \"wrong\";"
        "hx_mesh_name_lod4 = \"Not_Defined\"; hx_mesh_name_space_model = \"bark\";"
        "hx_mesh_name_space_model = \"not_defined\"; lod_0_size_in_pixels = 12;"
        "lod_2_size_in_pixels = 80; lod_2_size_in_pixels = 24.5; lod_8_size_in_pixels = 7;"
        "minimum_visible_size_in_pixels = 3; minimum_visible_size_in_pixels = +7;"));
    require(mesh_slots.first_visual() == 2 && mesh_slots.models[2] == "pine" && mesh_slots.models[4] == "Not_Defined" &&
            mesh_slots.space.empty(), "trimesh lost exact slot order or sentinel handling");
    require(mesh_slots.pixels[0] == std::numeric_limits<float>::max() && mesh_slots.pixels[2] == 24.5f &&
            mesh_slots.pixels[4] == 0 && mesh_slots.minimum_pixels == 7, "trimesh pixel assignments or slot zero");
    try {
        TrimeshSlots invalid(parse_settings("model.txt", "minimum_visible_size_in_pixels = 1.5;"));
    } catch (const std::runtime_error&) {
        return;
    }
    throw std::runtime_error("fractional minimum accepted as a floating switch");
}

void baked_patches() {
    using enum PatchSurface;
    // Village Easy's small bridge starts with the side texture (slot 1),
    // then returns to it after each section of the base (slot 0).
    const std::array bridge{depth_write, depth_write};
    const std::array faces{1u, 1u, 0u, 1u, 0u};
    const auto parts = baked_patch_order(faces, bridge);
    require(parts.size() == 4 && parts[0].part == 1 && parts[0].index_count == 6 &&
            parts[1].part == 0 && parts[1].first_index == 0 && parts[2].part == 1 &&
            parts[2].first_index == 6 && parts[2].index_count == 3 && parts[3].first_index == 3,
            "A returning texture lost face order or reused its first triangle");
    const std::array surfaces{absent, blended, depth_write, blended, depth_write};
    const std::array mixed{1u, 4u, 0u, 3u, 2u, 1u};
    const auto order = baked_patch_order(mixed, surfaces);
    require(order.size() == 5 && order[0].part == 3 && order[1].part == 1 &&
            order[2].part == 0 && order[3].part == 2 && order[4].part == 0 &&
            order[4].first_index == 3,
            "Missing textures or the depth pass changed the order inside a group");
    std::vector<std::uint32_t> alternating(65537);
    for (std::size_t i = 1; i < alternating.size(); i += 2) alternating[i] = 1;
    try {
        baked_patch_order(alternating, bridge);
    } catch (const std::runtime_error&) {
        return;
    }
    throw std::runtime_error("An unbounded patch stream could flood the draw queue");
}

void levels() {
    // Only the six axis tips exist. A half-diagonal would overstate the radius.
    constexpr std::array tips{vec3(1,0,0), vec3(-1,0,0), vec3(0,1,0), vec3(0,-1,0), vec3(0,0,1), vec3(0,0,-1)};
    require(scenery_radius(tips, vec3(0)) == 1.00001f, "SR model sphere");
    SceneryDetail model{{{1, 0, 4}, {4, 64, 1}, {6, 32, 2}}, 16};
    model.resize(640);
    const glm::mat4 identity(1);
    const SceneryView camera(vec3(0), identity, identity, 640);
    auto select = [&](float z) { return model.select(camera, {0,0,z}, 0); };
    require(select(9) == 0 && select(9.001f) == 1, "first strict switch");
    require(select(39) == 1 && select(39.001f) == 2, "second switch and reverse priority");
    require(select(159) == 2 && select(159.01f) == 3, "largest radius controls terminal cutoff");
    require(model.select(camera, {8,0,6}, 0) == 1, "static selector used camera depth");
    const SceneryView shifted({-0x1p-24f, 0, 0}, identity, identity, 128);
    model.resize(128);
    require(model.select(shifted, {1,0,0}, 0) == 1, "baked eye subtraction narrowed before squaring");
    model.resize(1280);
    require(select(18) == 0 && select(20) == 1 && select(160) == 2, "stale resolution");
    model.baked = false;
    auto projected = [&](float z) { return model.select(camera, {100,0,z}, 1); };
    require(projected(0) == 3 && projected(10) == 0 && projected(10.1f) == 1, "projected size equality");
    require(projected(-20) == 1 && projected(20.1f) == 2, "absolute depth");
    // At 40 the stored squared span rounds down. The resulting diameter
    // rounds to 16 for switching but falls short of 16 for visibility.
    require(projected(39.99f) == 2 && projected(40) == 3, "rounded minimum admitted a smaller model");
    model.minimum_pixels = 20;
    require(projected(32) == 2 && projected(32.01f) == 3, "exact projected minimum is inclusive");
    model.minimum_pixels = 0;
    require(projected(0) == 3, "multi-level unordered projection bypassed the minimum");
    const auto sphere = live_scenery_sphere({{1,0,0}, {3,0,0}}, {5,7,9}, .1f);
    require(sphere.center == vec3(5.2f,7,9) && sphere.radius == .3f - .2f, "box scaled after centering");
    // The vertical tips collapse to a single point when rounded in world space.
    require(model.select(camera, {0,4096,-.001f}, .0001f) == 2, "live projection skipped world endpoint stores");
    // Look down +X, rolled so the camera vertical is along Z. Only the
    // vertical projection and viewport height set this diameter.
    glm::mat4 view(1);
    view[0] = {0,0,-1,0};
    view[1] = {-1,0,0,0};
    view[2] = {0,1,0,0};
    view[3] = {3,-5,10,1};
    glm::mat4 projection(1);
    projection[0][0] = .5f;
    projection[1][1] = 2;
    const SceneryView rolled({10,3,5}, view, projection, 256);
    require(model.select(rolled, {18,3,5}, 1) == 0 && model.select(rolled, {19,3,5}, 1) == 1,
            "live selector lost camera axis, translation, or projection scale");
    SceneryDetail trunk{{{1, 0, .5f}}, 64};
    trunk.resize(640);
    require(trunk.select(camera, {0,0,4}, 0) == 0 && trunk.select(camera, {0,0,5}, 0) == 1,
            "single level with minimum size");
    trunk.baked = false;
    trunk.minimum_pixels = 0;
    require(trunk.select(camera, vec3(0), 1) == 0, "single unbounded model should bypass projection");
}

void attachment_frames() {
    const auto fixed = parse_settings("fir.txt", "location_offset={3,-2,1}; scale_random=10; enable_melt=0;");
    const auto baked = model_policy(fixed, false, false);
    require(baked.bake && baked.fit && baked.offset == vec3(0), "static tree acquired a child frame");
    const auto plane = model_policy(fixed, true, false);
    require(!plane.bake && !plane.fit && plane.offset == vec3(3,-2,1), "billboard origin or terrain fit");
    const auto animated = parse_settings("fire.txt", "trimesh_file=\"model.txt\"; location_offset={3,-2,1}; enable_melt=0;"
                                                    "texture_animation_file_list=\"fire.txt\";");
    const auto live = model_policy(animated, false, false);
    require(!live.bake && !live.fit && live.offset == plane.offset, "animated mesh ignored attachment");
    const HeightField ground{};
    const glm::mat3 turn({0,0,-1}, {0,1,0}, {1,0,0});
    const ModelPlacement placement(ground, turn, {10,20,30}, live.offset, 2, 0);
    require(placement.world({1,2,3}) == vec3(17,22,25), "uniform scale moved the attachment pivot");
}

void facing() {
    // Look along +X with pitch; the down axis retains its X component.
    const glm::mat3 camera({0,0,-1}, {-.6f,.8f,0}, {.8f,.6f,0});
    glm::mat4 view(glm::transpose(glm::mat3(camera[0], -camera[1], -camera[2])));
    view[3] = {123, 17, -200, 1};
    const auto basis = SceneryFacingAxes(view).upright;
    require(basis * vec3(1, 2, 0) == vec3(-1.2f, 2, -1), "billboard pitch or translation");
    require(basis[2] == vec3(.8f, 0, 0), "billboard was renormalized");
    const glm::mat3 rolled({.8f, .6f, 0}, {-.6f, .8f, 0}, {0, 0, 1});
    const SceneryFacingAxes tilted(glm::mat4(glm::transpose(glm::mat3(rolled[0], -rolled[1], -rolled[2]))));
    require(tilted.upright[0] == vec3(.8f, 0, 0) && tilted.upright[1] == vec3(-.6f, 1, 0), "billboard lost roll");
}

class SceneryUploads final : public render::IRenderer {
    [[noreturn]] static void unexpected() { throw std::runtime_error("Unexpected scenery renderer operation"); }
public:
    render::Backend backend() const override { unexpected(); }
    const render::Capabilities& capabilities() const override { unexpected(); }
    render::TextureHandle createTexture(const render::TextureDesc& desc) override {
        require(desc.width == 1 && desc.height == 1, "Invalid scenery fixture texture");
        if (desc.debugName == "data/gray.vst") {
            require(desc.pixels.size() == 4 && desc.pixels[0] == 150 && desc.pixels[1] == 150 &&
                    desc.pixels[2] == 150 && desc.pixels[3] == 255, "Grayscale texture upload lost luminance or alpha");
            return 2;
        }
        return 1;
    }
    void updateTexture(render::TextureHandle, std::span<const std::uint8_t>) override { unexpected(); }
    void destroyTexture(render::TextureHandle) override {}
    render::MeshHandle createMesh(const render::MeshDesc& desc) override {
        require(!desc.vertices.empty() && !desc.indices.empty(), "Empty scenery upload");
        return 1;
    }
    void updateMesh(render::MeshHandle, std::span<const render::Vertex>, std::span<const std::uint32_t>) override { unexpected(); }
    void destroyMesh(render::MeshHandle) override {}
    bool beginFrame(const glm::vec4&) override { unexpected(); }
    void setViewport(const render::Rect&) override { unexpected(); }
    void setScene(const render::SceneParams&) override { unexpected(); }
    void draw(const render::DrawItem&) override { unexpected(); }
    void setCanvas(glm::vec2, const render::Rect&) override { unexpected(); }
    void sprite(const render::Sprite&) override { unexpected(); }
    void endFrame() override { unexpected(); }
    bool readback(std::vector<std::uint8_t>&, int&, int&) override { unexpected(); }
    void resize(int, int) override { unexpected(); }
    void setVsync(bool) override { unexpected(); }
    render::FrameStats stats() const override { unexpected(); }
    render::RendererProfile profile() const override { unexpected(); }
    bool deviceLost() const override { unexpected(); }
};

void write_plane(const fs::path& path) {
    constexpr char texture_name[] = "frame.tga";
    constexpr std::array kinds{1u, 2u, 4u, 5u, 6u, 10u, 12u, 14u, 15u};
    constexpr std::array sizes{12u, 36u, 2u, 24u, 64u, 4u, 4u, 4u, unsigned(sizeof(texture_name))};
    constexpr std::array payload_nodes{1u, 2u, 3u, 4u, 5u, 6u, 8u, 10u, 11u};
    constexpr unsigned root = 428, chunk_count = 12, table = root + chunk_count * 28;
    constexpr unsigned data = table + kinds.size() * 8;
    std::array<char, data + 142 + 8 + sizeof(texture_name)> bytes{};
    const auto node = [](unsigned index) { return root + index * 28; };
    const auto word = [&](unsigned offset, std::uint32_t value) { std::memcpy(bytes.data() + offset, &value, 4); };
    std::memcpy(bytes.data(), "SurRender database file\x1a", 24);
    std::memcpy(bytes.data() + 64, "\xde\xad\xba\xbe\xc0\x01\xbe\xef\0\1\0\0", 12);
    word(92, root);
    word(96, chunk_count);
    word(100, table);
    word(104, kinds.size());
    word(root + 4, 0xffffffff);
    word(root + 12, node(7)); // Mesh and material are root siblings.
    word(root + 16, node(1));
    word(node(7), 11);
    word(node(7) + 4, 0xffffffff);
    word(node(7) + 16, node(8)); // Material ID and texture are siblings.
    word(node(8) + 12, node(9));
    word(node(9), 13);
    word(node(9) + 4, 0xffffffff);
    word(node(9) + 16, node(10)); // Texture slot and basename.
    word(node(10) + 12, node(11));
    for (unsigned index = 1; index < 6; ++index) word(node(index) + 12, node(index + 1));
    unsigned cursor = data;
    for (unsigned i = 0; i < kinds.size(); ++i) {
        const auto chunk = node(payload_nodes[i]);
        word(chunk, kinds[i]);
        word(chunk + 4, i);
        word(table + i * 8, cursor);
        word(table + i * 8 + 4, sizes[i]);
        cursor += sizes[i];
    }
    std::memcpy(bytes.data() + cursor - sizeof(texture_name), texture_name, sizeof(texture_name));
    word(data + 4, 1);
    word(data + 8, 2);
    constexpr float positions[]{-1,0,0, 3,-2,0, 3,2,0};
    std::memcpy(bytes.data() + data + 12, positions, sizeof(positions));
    bytes[data + 48] = 'v';
    constexpr float transform[]{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    std::memcpy(bytes.data() + data + 74, transform, sizeof(transform));
    std::ofstream(path, std::ios::binary).write(bytes.data(), bytes.size());
}

void placed_alignment() {
    Directory fixture;
    const auto data = fixture.root / "data";
    fs::create_directories(data / "general/day");
    std::ofstream(data / "general/system_classes.txt") << "resource_handler { object_default_x_angle=0; }";
    std::ofstream(data / "general/day/object_classes.txt");
    std::ofstream(data / "material.txt") << "material { material_name=\"frame.tga\"; texture=\"data/frame.tga\"; }";
    write_plane(data / "plane.hx");
    constexpr char pixel[] = "\0\0\2\0\0\0\0\0\0\0\0\0\1\0\1\0\x18\x20\xff\xff\xff";
    std::ofstream(data / "frame.tga", std::ios::binary).write(pixel, sizeof(pixel) - 1);
    constexpr char gray[] = "\0\0\3\0\0\0\0\0\0\0\0\0\1\0\1\0\x08\x20\x96";
    std::ofstream(data / "Gray.VsT", std::ios::binary).write(gray, sizeof(gray) - 1);

    constexpr std::array states{"", "align_to_camera=0;", "align_to_camera=1;"};
    for (unsigned state = 0; state < states.size(); ++state) {
        std::ofstream(data / ("model" + std::to_string(state) + ".txt"))
            << "hx_file=\"data/plane.hx\"; hx_mesh_name_lod0=\"v\"; scale={1,1,1}; " << states[state];
    }
    {
        std::ofstream classes(data / "general/object_classes.txt");
        std::ofstream placements(data / "object_data.txt");
        for (const std::string_view group : {"live", "plane", "baked"}) {
            for (unsigned state = 0; state < states.size(); ++state) {
                const auto name = std::string(group) + std::to_string(state);
                classes << name << (group == "plane" ? "_2d_mesh" : "_mesh") << " {"
                        << "trimesh_file=\"data/model" << state << ".txt\"; material_file=\"data/material.txt\";"
                        << "location_offset={0,1,0};"
                        << (group == "live" ? "texture_animation_file_list=\"data/frame.tga\";" : "") << "}\n";
                placements << name << " { loc={2,0,3}; uniform_scale=2; }\n";
            }
        }
    }
    const Installation game(fixture.root);
    const HeightField grid{4, 4, 1, std::vector<float>(16)};
    SceneryUploads renderer;
    TextureLibrary textures(game, renderer, {TextureResolution::medium, TextureDepth::high_color});
    require(textures.texture("DATA/GRAY.vSt") == 2, "Case-insensitive Targa alias did not reach the texture upload");
    const CourseSource source{game, grid, "data/", "", "day", {}, textures, renderer};
    CourseScene scene;
    build_scenery(source, scene);
    if (!scene.warnings.empty()) throw std::runtime_error("Scenery fixture: " + *scene.warnings.begin());
    require(scene.instances.size() == 9, "Fixture did not build all scenery placements");

    const glm::mat3 camera({0,0,-1}, {-.6f,.8f,0}, {.8f,.6f,0});
    const SceneryFacingAxes axes(glm::mat4(glm::transpose(glm::mat3(camera[0], -camera[1], -camera[2]))));
    for (unsigned i = 0; i < scene.instances.size(); ++i) {
        const auto& instance = scene.instances[i];
        const auto& detail = scene.details.at(instance.detail.value());
        const auto& part = scene.objects.at(instance.first);
        const bool plane = i / states.size() == 1, baked = i / states.size() == 2;
        const bool aligned = i % states.size() == 2 && !baked;
        const auto pose = detail.facing(axes, part.draw.model, instance.scale);
        require(vec3(part.draw.model[3]) == vec3(2, baked ? 0 : 1, 3),
                "Camera alignment changed the live attachment or baked anchor");
        require(pose.has_value() == (plane || aligned), "Camera alignment was inferred from the scenery group");
        if (aligned) {
            require(part.center == vec3(2,0,0), "Aligned instance lost its scaled model-space bounds");
            require(glm::length(pose->basis[1] - vec3(-.6f,.8f,0) * (plane ? std::sqrt(1.36f) : 1.f)) < 1e-6f &&
                    glm::length(pose->basis[2] - vec3(.8f,.6f,0) * (plane ? .8f : 1.f)) < 1e-6f,
                    "Aligned Trimesh lost camera pitch or the pre-alignment axis lengths");
        } else if (plane) {
            require(pose->basis[1] == vec3(-.6f,1,0) && pose->basis[2] == vec3(.8f,0,0),
                    "Missing or false Trimesh flag disabled the upright plane transform");
        } else {
            require(part.center == vec3(4, baked ? 0 : 1, 3), "Unaligned instance lost its placed bounds");
        }
    }
}
}

int main() {
    try { shadow_settings(); placement_settings(); installed_detail(); graphics_settings(); cells(); snow_clipping(); trimesh_slots(); baked_patches(); levels(); attachment_frames(); facing(); placed_alignment(); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
