#include "scenery_detail.hpp"
#include "installation.hpp"
#include "model_axes.hpp"

#include <array>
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
    require(turned.visible({14, 5.99f, -7.99f}) && !turned.visible({14, 6.01f, 0}) &&
            !turned.visible({14, 2, -8.01f}) && !turned.visible({6, 2, 0}),
            "snow clipping lost camera pose or aspect");
}

void levels() {
    // Only the six axis tips exist. A half-diagonal would overstate the radius.
    constexpr std::array tips{vec3(1,0,0), vec3(-1,0,0), vec3(0,1,0), vec3(0,-1,0), vec3(0,0,1), vec3(0,0,-1)};
    require(scenery_radius(tips, vec3(0)) == 1.00001f, "SR model sphere");
    SceneryDetail model{{{1, 0, 4}, {4, 64, 1}, {6, 32, 2}}, 16};
    model.resize(640);
    const vec3 forward(0, 0, 1);
    auto select = [&](float z) { return model.select({0,0,z}, forward, 0); };
    require(select(9) == 0 && select(9.001f) == 1, "first strict switch");
    require(select(39) == 1 && select(39.001f) == 2, "second switch and reverse priority");
    require(select(159) == 2 && select(159.01f) == 3, "largest radius controls terminal cutoff");
    require(model.select({8,0,6}, forward, 0) == 1, "static selector used camera depth");
    model.resize(1280);
    require(select(18) == 0 && select(20) == 1 && select(160) == 2, "stale resolution");
    model.baked = false;
    auto projected = [&](float z) { return model.select({100,0,z}, forward, 640); };
    require(projected(0) == 0 && projected(10) == 0 && projected(10.1f) == 1, "projected size equality");
    require(projected(-20) == 1 && projected(20.1f) == 2, "absolute depth");
    require(projected(40) == 2 && projected(40.1f) == 3, "projected terminal cutoff");
    SceneryDetail trunk{{{1, 0, .5f}}, 64};
    trunk.resize(640);
    require(trunk.select({0,0,4}, forward, 0) == 0 && trunk.select({0,0,5}, forward, 0) == 1,
            "single level with minimum size");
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
    const auto basis = billboard_basis(view);
    require(basis * vec3(1, 2, 0) == vec3(-1.2f, 2, -1), "billboard pitch or translation");
    require(basis[2] == vec3(.8f, 0, 0), "billboard was renormalized");
    const glm::mat3 rolled({.8f, .6f, 0}, {-.6f, .8f, 0}, {0, 0, 1});
    const auto tilted = billboard_basis(glm::mat4(glm::transpose(glm::mat3(rolled[0], -rolled[1], -rolled[2]))));
    require(tilted[0] == vec3(.8f, 0, 0) && tilted[1] == vec3(-.6f, 1, 0), "billboard lost roll");
}
}

int main() {
    try { shadow_settings(); placement_settings(); installed_detail(); graphics_settings(); cells(); snow_clipping(); levels(); attachment_frames(); facing(); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
