#include "world.hpp"
#include "course_view.hpp"
#include "dazzle.hpp"
#include "shadow_bake.hpp"

#include <algorithm>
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

void scenery_paint_clock() {
    SceneryMotion motion;
    motion.texture_clips.push_back({
        TextureSequence(parse_settings("texture", R"(
            texture_animation_file_list = "one,two,three,four";
            texture_animation_frame_delta = 0.5;
        )")),
        {11, 12, 13, 14}
    });
    std::array<ScenePart, 1> objects{};
    motion.textures.push_back({0, 0, 0, 0});
    const auto texture_at = [&](SceneryTime time) {
        motion.advance(time, objects);
        return objects[0].draw.material.baseTexture;
    };
    require(texture_at({900}) == 11, "The ride cursor must not advance textures on an empty paint");
    require(texture_at({900, false, 5, -2}) == 13, "Reverse review must still advance textures by nominal cycles");
    require(texture_at({900, false, 2, 0}) == 14, "Stopped review must still advance textures");
    require(texture_at({0}) == 14, "Retry must not reset the existing texture phase");
    require(texture_at({3, false, 2, 1}) == 11, "Texture wrap failed after retry");
    require(texture_at({5, true, 100, -2}) == 13 && texture_at({1, true}) == 11 &&
            texture_at({5, true}) == 13, "DAT textures must use the seek sample, not retained phase or live cycles");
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
    options.custom_base = GameDetail::high;
    options.preset = GameDetail::installed;
    std::ofstream(defaults) << "default_gfx_quality = \"ID_GRAPHICS_QUALITY_SELECTION_CUSTOM\";\n";
    quality = original_course_quality(Installation(temp.root), options);
    require(quality.preset == GameDetail::custom &&
            quality.textures == TextureChoice{TextureResolution::low, TextureDepth::true_color} &&
            !quality.player_trail && quality.player_lit, "Installed Custom picked up inactive native preferences");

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
        std::ofstream(data / preset.file) << "ground_detail = " << preset.ground << ";\nplayer_snow_particles = 1;\n"
                                             "enable_fog = 1;\nenable_texturing = 0;\nai_particles = 0;\n";
        options.preset = preset.selection;
        quality = original_course_quality(Installation(temp.root), options);
        require(quality.preset == preset.selection && quality.ground_detail == preset.ground &&
                quality.textures == TextureChoice{preset.resolution, TextureDepth::high_color} &&
                quality.visibility_width == 432 && quality.player_snow_particles && !quality.player_trail &&
                quality.player_lit && quality.player_shadow && !quality.volumetric_shadows && quality.snowflakes_lit,
                "named preset mixed in custom controls or discarded inherited fields");
        const auto custom = original_course_quality(Installation(temp.root),
            {.preset = GameDetail::custom, .custom_base = preset.selection, .player_trail = true});
        require(custom.preset == GameDetail::custom && custom.textures == quality.textures &&
                custom.ground_detail == preset.ground && custom.visibility_width == 432 &&
                custom.enable_fog && !custom.enable_texturing && !custom.ai_particles &&
                custom.player_snow_particles && custom.player_trail,
                "Custom discarded hidden base settings when overriding a single control");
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
    SceneryDetail zero_cutoff{{{1, 0, 1}, {2, 0, 0}}};
    zero_cutoff.resize(640);
    require(zero_cutoff.select(camera, {0,0,1}, 0) == 1, "Collapsed zero-pixel detail lost its unordered switch");
    zero_cutoff.levels.back().radius = 1;
    zero_cutoff.resize(640);
    require(zero_cutoff.select(camera, {0,0,1}, 0) == 0, "Nonzero zero-pixel detail must not switch at finite distance");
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
    glm::mat4 rolled_lens(1);
    rolled_lens[0][0] = .5f;
    rolled_lens[1][1] = 2;
    const SceneryView rolled({10,3,5}, view, rolled_lens, 256);
    require(model.select(rolled, {18,3,5}, 1) == 0 && model.select(rolled, {19,3,5}, 1) == 1,
            "live selector lost camera axis, translation, or projection scale");
    SceneryDetail trunk{{{1, 0, .5f}}, 64};
    trunk.resize(640);
    require(trunk.select(camera, {0,0,4}, 0) == 0 && trunk.select(camera, {0,0,5}, 0) == 1,
            "single level with minimum size");
    trunk.baked = false;
    trunk.minimum_pixels = 0;
    require(trunk.select(camera, vec3(0), 1) == 0, "single unbounded model should bypass projection");

    SceneryDetail live_lens{{{1, 0, .005f}, {2, 50, .005f}}, 5};
    live_lens.baked = false;
    SceneryDetail baked_lens{{{1, 0, 2.5f}, {2, 100, 2.5f}}, 5};
    for (const int width : {480, 1280}) {
        for (const float fov : {original_vertical_fov, 60.f}) {
            const auto lens = projection(width, 360, fov);
            const SceneryView centered(vec3(0), identity, lens, 360);
            const std::size_t expected = fov == original_vertical_fov ? 1 : 0;
            // Eye-space depth is inside the near plane, but HMG still uses
            // the actual depth for detail. Clipping is a separate draw step.
            require(live_lens.select(centered, {.06f, 0, -.05f}, .005f) == expected,
                    "live detail clamped near depth or used horizontal viewport scale");
            baked_lens.resize(360 * lens[1][1]);
            // The authored 100-pixel switch is at 11 units for stock FOV
            // and about 14.6 for 60 degrees, independently of aspect ratio.
            require(baked_lens.select(centered, {0, 0, -12}, 0) == expected,
                    "baked detail did not retain vertical pixel scale");
        }
    }
}

void attachment_frames() {
    const auto fixed = parse_settings("fir.txt", "location_offset={3,-2,1}; scale_random=10; enable_melt=0;");
    const auto baked = model_policy(fixed, ModelSource::mesh, false);
    require(baked.bake && baked.fit && baked.offset == vec3(0), "static mesh acquired a child frame");
    const auto plane = model_policy(fixed, ModelSource::billboard, false);
    require(!plane.bake && !plane.fit && plane.offset == vec3(3,-2,1), "billboard origin or terrain fit");
    const auto animated = parse_settings("fire.txt", "trimesh_file=\"model.txt\"; location_offset={3,-2,1}; enable_melt=0;"
                                                    "texture_animation_file_list=\"fire.txt\";");
    const auto live = model_policy(animated, ModelSource::mesh, false);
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
    struct MaskUpload {
        render::Filter filter;
        bool generate_mips;
        render::MipRounding rounding;
        std::array<std::uint8_t, 8> pixels;
    };
    static constexpr render::TextureHandle first_mask = 3;
    std::vector<MaskUpload> masks_;
public:
    std::vector<std::vector<std::uint32_t>> mesh_colors;
    std::vector<std::vector<render::Vertex>> mesh_vertices;
    const MaskUpload& mask(render::TextureHandle handle) const { return masks_.at(handle - first_mask); }
    render::Backend backend() const override { unexpected(); }
    const render::Capabilities& capabilities() const override { unexpected(); }
    render::TextureHandle createTexture(const render::TextureDesc& desc) override {
        if (desc.debugName == "data/medres/24bit/mask.tga") {
            auto& upload = masks_.emplace_back(desc.filter, desc.generateMips, desc.mipRounding,
                                              std::array<std::uint8_t, 8>{});
            require(desc.width == 2 && desc.height == 1 && desc.pixels.size() == upload.pixels.size(),
                    "Invalid cutout texture upload");
            std::ranges::copy(desc.pixels, upload.pixels.begin());
            return render::TextureHandle(first_mask + masks_.size() - 1);
        }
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
        auto& colors = mesh_colors.emplace_back();
        colors.reserve(desc.indices.size());
        auto& corners = mesh_vertices.emplace_back();
        corners.reserve(desc.indices.size());
        for (const auto index : desc.indices) {
            colors.push_back(desc.vertices[index].color);
            corners.push_back(desc.vertices[index]);
        }
        return render::MeshHandle(mesh_colors.size());
    }
    void updateMesh(render::MeshHandle, std::span<const render::Vertex>, std::span<const std::uint32_t>) override { unexpected(); }
    void destroyMesh(render::MeshHandle) override {}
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
};

void write_mask(const fs::path& data) {
    const auto images = data / "medres/24bit";
    fs::create_directories(images);
    // Top-origin BGRA. The two texels straddle the first nonzero 4444 alpha value.
    constexpr std::uint8_t tga[]{
        0,0,2,0,0,0,0,0,0,0,0,0,2,0,1,0,32,0x28,
        0x9f,0xb5,0xd2,0x0f, 0x9f,0xb5,0xd2,0x10,
    };
    std::ofstream(images / "mask.tga", std::ios::binary).write(reinterpret_cast<const char*>(tga), sizeof(tga));
}

void mesh_material_cutouts() {
    Directory fixture;
    write_mask(fixture.root / "data");
    const auto material = parse_settings("material.txt", R"(
        material { material_type="transparent"; alpha_test=1; texture="data/mask.tga"; tex_format="4444"; }
        material { material_type="transparent"; alpha_test=1; texture="data/mask.tga"; }
        material { material_type="transparent"; alpha_test=1; texture="data/mask.tga"; tex_format="4444";
                   material_mipmap=0; }
        material { material_type="normal"; alpha_test=1; texture="data/mask.tga"; }
        material { material_type="additive"; additive_texture="data/mask.tga"; }
        material { material_type="normal"; texture="data/mask.tga"; envmap_texture="data/mask.tga"; }
    )");

    const Installation game(fixture.root);
    SceneryUploads renderer;
    constexpr TextureChoice color{TextureResolution::medium, TextureDepth::true_color};
    TextureLibrary textures(game, renderer, color);
    const auto packed = mesh_surface(textures, &material[0].children, true).base;
    const auto full = mesh_surface(textures, &material[1].children, true).base;
    const auto no_mips = mesh_surface(textures, &material[2].children, true).base;
    const auto& packed_upload = renderer.mask(packed.baseTexture);
    const auto& full_upload = renderer.mask(full.baseTexture);
    require(packed_upload.pixels == std::array<std::uint8_t, 8>{0xdd,0xbb,0x99,0, 0xdd,0xbb,0x99,0x11} &&
            full_upload.pixels == std::array<std::uint8_t, 8>{0xd2,0xb5,0x9f,0x0f, 0xd2,0xb5,0x9f,0x10},
            "A shared filename must preserve each material's authored color and alpha precision");
    require(packed_upload.filter == render::Filter::BilinearMip && packed_upload.generate_mips &&
            full_upload.filter == render::Filter::BilinearMip && full_upload.generate_mips &&
            packed.mipFilter == render::MipFilter::Linear && full.mipFilter == render::MipFilter::Linear,
            "Classic meshes must sample the nearest mip with linear texels");
    require(no_mips.mipFilter == render::MipFilter::None,
            "The texture sampler must not override a material's disabled mipmaps");

    const auto weighted = mesh_surface(textures, &material[0].children, true, true).base;
    const auto disabled = mesh_surface(textures, &material[2].children, true, true).base;
    require(weighted.baseTexture != packed.baseTexture &&
            renderer.mask(weighted.baseTexture).rounding == render::MipRounding::AlphaWeighted &&
            renderer.mask(weighted.baseTexture).pixels == renderer.mask(packed.baseTexture).pixels,
            "Weighted cutouts must keep the original quantized base pixels");
    require(disabled.mipFilter == render::MipFilter::None && disabled.baseTexture == no_mips.baseTexture &&
            disabled.baseTexture != weighted.baseTexture,
            "A material mip opt-out must not request the weighted chain");
    const auto tested = mesh_surface(textures, &material[3].children, true, true).base;
    const auto additive = mesh_surface(textures, &material[4].children, true, true).base;
    const auto reflective = mesh_surface(textures, &material[5].children, true, true);
    require(tested.blend == render::BlendMode::AlphaTest && tested.baseTexture == full.baseTexture &&
            additive.blend == render::BlendMode::Sum && additive.baseTexture == full.baseTexture &&
            reflective.base.blend == render::BlendMode::Opaque && reflective.base.baseTexture == full.baseTexture &&
            reflective.reflection.texture == full.baseTexture,
            "Alpha testing alone, additive draws, opaque draws and reflections must keep ordinary mips");

    const auto check_sampler = [&](bool enable_mips, bool smooth_mips, render::Filter filter,
                                   render::MipFilter draw_filter, const char* failure) {
        TextureLibrary variant(game, renderer, color, enable_mips, smooth_mips);
        const auto mesh = mesh_surface(variant, &material[0].children, true).base;
        const auto& upload = renderer.mask(mesh.baseTexture);
        require(upload.filter == filter && upload.generate_mips == enable_mips && mesh.mipFilter == draw_filter,
                failure);
    };
    check_sampler(true, true, render::Filter::Trilinear, render::MipFilter::Linear,
                  "Enhanced meshes must blend adjacent mip levels");
    check_sampler(false, true, render::Filter::Linear, render::MipFilter::None,
                  "Turning mipmaps off must override enhanced filtering");

    LightOcclusion occlusion;
    occlusion.enabled = true;
    textures.load_coverage(occlusion);
    std::array<render::Vertex, 3> vertices{};
    vertices[0].position = {-1,-1,2};
    vertices[1].position = {1,-1,2};
    vertices[2].position = {0,1,2};
    vertices[0].uv0 = {0,0};
    vertices[1].uv0 = {1,0};
    vertices[2].uv0 = {.5f,1};
    constexpr std::uint32_t indices[]{0,1,2};
    render::DrawItem draw;
    draw.mesh = 1;
    occlusion.mesh(draw.mesh, vertices, indices, true);
    const auto visibility = [&](const render::Material& surface) {
        occlusion.begin({0,0,0}, {0,0,1}, .125f);
        draw.material = surface;
        occlusion.submit(draw, {0,0,2}, 2);
        return std::array{occlusion.visible({-1,-1,4}), occlusion.visible({1,-1,4})};
    };
    require(visibility(packed) == std::array{true, false} && visibility(weighted) == std::array{true, false} &&
            visibility(full) == std::array{false, false},
            "A cutout must occlude rays using its own texture's quantized alpha");
}

constexpr std::array<surrender::Position, 3> plane_positions{
    surrender::Position{-1,0,0}, surrender::Position{3,-2,0}, surrender::Position{3,2,0}};
constexpr std::array<surrender::Triangle, 1> plane_faces{surrender::Triangle{0,1,2}};

void write_plane(const fs::path& path, std::span<const surrender::Position> positions = plane_positions,
                 std::span<const surrender::Triangle> faces = plane_faces,
                 std::span<const std::uint32_t> face_materials = {}) {
    constexpr char texture_name[] = "frame.tga";
    constexpr std::array kinds{1u, 2u, 4u, 5u, 6u, 10u, 12u, 14u, 15u};
    const std::array sizes{unsigned(faces.size_bytes()), unsigned(positions.size_bytes()), 2u,
                           unsigned(faces.size() * sizeof(surrender::FaceCoordinates)), 64u,
                           unsigned(faces.size() * sizeof(std::uint32_t)), 4u, 4u, unsigned(sizeof(texture_name))};
    constexpr std::array payload_nodes{1u, 2u, 3u, 4u, 5u, 6u, 8u, 10u, 11u};
    const bool split = !face_materials.empty();
    constexpr unsigned root = 428;
    const unsigned chunk_count = split ? 14 : 12, table = root + chunk_count * 28;
    const unsigned data = table + (kinds.size() + split) * 8;
    std::size_t size = data + (split ? 4 : 0);
    for (auto bytes : sizes) size += bytes;
    std::vector<char> bytes(size);
    const auto node = [](unsigned index) { return root + index * 28; };
    const auto word = [&](unsigned offset, std::uint32_t value) { std::memcpy(bytes.data() + offset, &value, 4); };
    std::memcpy(bytes.data(), "SurRender database file\x1a", 24);
    std::memcpy(bytes.data() + 64, "\xde\xad\xba\xbe\xc0\x01\xbe\xef\0\1\0\0", 12);
    word(92, root);
    word(96, chunk_count);
    word(100, table);
    word(104, kinds.size() + split);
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
        if (kinds[i] == 10 && split)
            std::memcpy(bytes.data() + cursor, face_materials.data(), face_materials.size_bytes());
        cursor += sizes[i];
    }
    std::memcpy(bytes.data() + cursor - sizeof(texture_name), texture_name, sizeof(texture_name));
    if (split) {
        // A material with no texture name has the HX key "not_defined".
        word(node(7) + 12, node(12));
        word(node(12), 11);
        word(node(12) + 4, 0xffffffff);
        word(node(12) + 16, node(13));
        word(node(13), 12);
        word(node(13) + 4, kinds.size());
        word(table + kinds.size() * 8, cursor);
        word(table + kinds.size() * 8 + 4, 4);
        word(cursor, 1);
    }
    std::memcpy(bytes.data() + data, faces.data(), faces.size_bytes());
    std::memcpy(bytes.data() + data + sizes[0], positions.data(), positions.size_bytes());
    const auto name = data + sizes[0] + sizes[1];
    bytes[name] = 'v';
    constexpr float transform[]{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    std::memcpy(bytes.data() + name + sizes[2] + sizes[3], transform, sizeof(transform));
    std::ofstream(path, std::ios::binary).write(bytes.data(), bytes.size());
}

void scenery_mips() {
    Directory fixture;
    const auto data = fixture.root / "data";
    fs::create_directories(data / "general/day");
    std::ofstream(data / "general/system_classes.txt") << "resource_handler { object_default_x_angle=0; }";
    std::ofstream(data / "general/day/object_classes.txt");
    write_mask(data);
    write_plane(data / "plane.hx");
    std::ofstream(data / "model.txt") << "hx_file=\"data/plane.hx\"; hx_mesh_name_lod0=\"v\"; scale={1,1,1};";
    for (const auto tested : {false, true})
        std::ofstream(data / (tested ? "tested.txt" : "blend.txt"))
            << "material { material_name=\"frame.tga\"; material_type=\"transparent\";"
               "texture=\"data/mask.tga\"; alpha_test=" << tested << "; }";
    {
        std::ofstream classes(data / "general/object_classes.txt");
        std::ofstream placements(data / "object_data.txt");
        const auto place = [&](std::string_view name, bool tested, bool animated = false) {
            classes << name << (animated ? "_mesh" : "_Class")
                    << " { trimesh_file=\"data/model.txt\"; material_file=\"data/"
                    << (tested ? "tested.txt" : "blend.txt") << "\";"
                    << (animated ? "texture_animation_file_list=\"data/mask.tga\";" : "") << " }\n";
            placements << name << " { loc={2,0,3}; uniform_scale=1; }\n";
        };
        place("Tree_Fir_Cross", true);
        place("Spectator", true);
        place("Tree_Custom", false);
        place("Street_Sign", false);
        place("Stream", false, true);
    }

    const Installation game(fixture.root);
    const HeightField grid{4, 4, 1, std::vector<float>(16)};
    const auto check = [&](bool foliage, bool transparent, bool mipmaps = true) {
        SceneryUploads renderer;
        TextureLibrary textures(game, renderer, {TextureResolution::medium, TextureDepth::true_color}, mipmaps);
        CourseSource source{game, grid, "data/", "", "day", {}, textures, renderer};
        source.foliage_mips = foliage;
        source.transparent_mips = transparent;
        CourseScene scene;
        build_scenery(source, scene);
        if (!scene.warnings.empty()) throw std::runtime_error("Mip fixture: " + *scene.warnings.begin());
        require(scene.instances.size() == 5, "Missing blended scenery placements");
        const auto texture = [&](unsigned index, bool weighted, render::BlendMode blend) {
            const auto& material = scene.objects.at(scene.instances[index].first).draw.material;
            const auto& upload = renderer.mask(material.baseTexture);
            const auto rounding = weighted ? render::MipRounding::AlphaWeighted : render::MipRounding::UpForExactHalves;
            require(material.blend == blend && material.depthWrite == (blend == render::BlendMode::AlphaCoverage) &&
                    material.mipFilter == (mipmaps ? render::MipFilter::Linear : render::MipFilter::None) &&
                    upload.generate_mips == mipmaps && (!mipmaps || upload.rounding == rounding),
                    "Static foliage and other blended scenery must opt into mips independently");
            return material.baseTexture;
        };
        using enum render::BlendMode;
        const auto tree = texture(0, foliage, AlphaCoverage);
        const auto other = texture(1, transparent, AlphaCoverage);
        require(texture(2, foliage, AlphaBlend) == tree && texture(3, transparent, AlphaBlend) == other,
                "Repeated requests must reuse the chain for their placement, regardless of alpha testing");
        require((tree == other) == (!mipmaps || foliage == transparent) &&
                renderer.mask(tree).pixels == renderer.mask(other).pixels,
                "One shared image must retain identical base pixels but distinct ordinary and weighted mip chains");
        require(texture(4, false, AlphaBlend) == textures.texture("data/mask.tga"),
                "Animated replacements must retain the ordinary texture");
    };
    check(false, false);
    check(true, false); // Weighted first.
    check(false, true); // Ordinary first.
    check(true, true);
    check(true, true, false);
}

void baked_level_lighting() {
    Directory fixture;
    const auto data = fixture.root / "data";
    fs::create_directories(data / "general/day");
    std::ofstream(data / "general/system_classes.txt") << "resource_handler { object_default_x_angle=0; }";
    std::ofstream(data / "general/day/object_classes.txt");
    std::ofstream(data / "material.txt")
        << "material { material_name=\"frame.tga\"; texture=\"data/frame.tga\"; tex_format=\"4444\"; }\n"
           "material { material_name=\"not_defined\"; texture=\"data/frame.tga\"; tex_format=\"8888\"; }\n";
    constexpr char pixel[] = "\0\0\2\0\0\0\0\0\0\0\0\0\1\0\1\0\x18\x20\xff\xff\x1f";
    std::ofstream(data / "frame.tga", std::ios::binary).write(pixel, sizeof(pixel) - 1);

    constexpr std::array<surrender::Position, 6> split_positions{
        {{0,0,0}, {0,0,2}, {2,0,0}, {28,0,0}, {28,0,2}, {30,0,0}}};
    constexpr std::array<surrender::Triangle, 2> split_faces{{{0,1,2}, {3,4,5}}};
    constexpr std::array<std::uint32_t, 2> materials{0,1};
    constexpr std::array<surrender::Position, 3> rotated_positions{{{0,0,0}, {0,0,12}, {4,0,0}}};
    constexpr std::array<surrender::Position, 3> fitted_positions{{{0,12,0}, {0,12,12}, {4,12,0}}};
    write_plane(data / "split.hx", split_positions, split_faces, materials);
    write_plane(data / "rotated.hx", rotated_positions);
    write_plane(data / "fitted.hx", fitted_positions);
    {
        std::ofstream classes(data / "general/object_classes.txt");
        for (const std::string_view name : {"split", "rotated", "fitted"}) {
            std::ofstream(data / (std::string(name) + ".txt"))
                << "hx_file=\"data/" << name << ".hx\"; hx_mesh_name_lod0=\"v\"; scale={1,1,1};";
            classes << name << "_mesh { trimesh_file=\"data/" << name
                    << ".txt\"; material_file=\"data/material.txt\"; }\n";
        }
        classes << "lamp_light { light_offset={0,0,0}; light_intensity=64; light_attenuation_limit=256;"
                   " light_color={1,0,0}; }\n";
    }
    // A half-unit lamp range isolates the level midpoint from both material
    // midpoints, and the rotated world midpoint from the rotated local midpoint.
    std::ofstream(data / "object_data.txt")
        << "split { loc={10,0,10}; }\n"
           "lamp { loc={25,0,11}; offset={0,8,0}; }\n"
           "rotated { loc={10,0,40}; quat={0.9238795,{0,0.3826834,0}}; }\n"
           "lamp { loc={14.24264,0,42.82843}; offset={0,2,0}; }\n"
           "fitted { loc={10,0,70}; melt_height=-2; }\n"
           "lamp { loc={12,0,76}; offset={0,4,0}; }\n";

    const Installation game(fixture.root);
    const HeightField grid{48, 96, 1, std::vector<float>(48 * 96)};
    SceneryUploads renderer;
    TextureLibrary textures(game, renderer);
    const CourseSource source{game, grid, "data/", "", "day", {}, textures, renderer};
    CourseScene scene;
    scene.lighting.ambient = {};
    scene.lighting.sun.color = {};
    scene.shadow_triangles.emplace();
    scene.shadow_radiance.emplace();
    build_scenery(source, scene);
    if (!scene.warnings.empty()) throw std::runtime_error("Baked lighting fixture: " + *scene.warnings.begin());
    const auto lit = [&](std::size_t index) {
        const auto& draw = scene.objects.at(index).draw;
        const auto colors = std::span(renderer.mesh_colors.at(draw.mesh - 1)).subspan(draw.firstIndex, draw.indexCount);
        return std::ranges::all_of(colors, [](std::uint32_t color) {
            return (color & 0xffffff00u) == 0xff000000u && (color & 0xffu) != 0;
        });
    };
    require(lit(0) && lit(1), "Both material batches should receive the visual level's point light");
    require(lit(2), "A rotated level should use its world AABB midpoint, not its transformed local midpoint");
    require(lit(3), "A fitted level should test the point light against its fitted height");
    const auto& hits = *scene.shadow_radiance;
    require(scene.shadow_triangles->size() == 12 && hits.size() == 4,
            "Rigid or fitted geometry lost a static hit");
    for (unsigned i = 0; i < hits.size(); ++i) {
        const auto& draw = scene.objects.at(i).draw;
        const auto& colors = renderer.mesh_colors.at(draw.mesh - 1);
        unsigned red = 0;
        for (unsigned j = 0; j < 3; ++j) red += colors.at(draw.firstIndex + j) & 255u;
        const unsigned paint = i == 1 ? 0x1f : 0x11; // Full precision vs 4444 expansion.
        require(hits[i] == (red * paint + 382) / 765,
                "Static hit lost its painted format, placement light, primitive order or non-ground flag");
    }
}

void live_caster_faces() {
    Directory fixture;
    const auto data = fixture.root / "data";
    fs::create_directories(data / "general/night");
    std::ofstream(data / "general/system_classes.txt") << "resource_handler { object_default_x_angle=0; }";
    std::ofstream(data / "general/object_classes.txt")
        << "live_mesh { trimesh_file=\"data/model.txt\"; material_file=\"data/material.txt\";"
           "texture_animation_file_list=\"data/frame.tga\"; }";
    std::ofstream(data / "general/night/object_classes.txt");
    std::ofstream(data / "object_data.txt") << "live { loc={9,0,4}; offset={0,-4,0}; }";
    std::ofstream(data / "model.txt") << "hx_file=\"data/plane.hx\"; hx_mesh_name_lod0=\"v\"; scale={1,1,1};";
    std::ofstream(data / "material.txt") << "material { material_name=\"frame.tga\"; texture=\"data/frame.tga\"; }";
    constexpr char pixel[] = "\0\0\2\0\0\0\0\0\0\0\0\0\1\0\1\0\x18\x20\xff\xff\xff";
    std::ofstream(data / "frame.tga", std::ios::binary).write(pixel, sizeof(pixel) - 1);
    constexpr std::array<surrender::Position, 7> positions{
        plane_positions[0], plane_positions[1], plane_positions[2], surrender::Position{10,0,8},
        surrender::Position{10,0,8}, surrender::Position{17,0,8}, surrender::Position{1,-1,0}};
    // The leading collinear face survives conversion, unlike the repeated-position tail.
    constexpr std::array<surrender::Triangle, 3> faces{
        surrender::Triangle{0,6,1}, plane_faces[0], surrender::Triangle{3,4,5}};
    write_plane(data / "plane.hx", positions, faces);

    const Installation game(fixture.root);
    constexpr unsigned width = 16, height = 16;
    const HeightField grid{width, height, 2, std::vector<float>(width * height)};
    SceneryUploads renderer;
    TextureLibrary textures(game, renderer, {TextureResolution::medium, TextureDepth::high_color});
    CourseSource source{game, grid, "data/", "", "night", {}, textures, renderer};
    std::array<std::uint8_t, width * height> depth{};
    ShadowBake bake(grid, vec3(0,-1,0), width, height, depth);
    source.shadow_bake = &bake;
    CourseScene scene;
    scene.shadow_triangles.emplace();
    scene.shadow_radiance.emplace();
    scene.lighting.ambient = {.25f, .5f, .75f};
    scene.lighting.sun.color = {};
    build_scenery(source, scene);
    require(scene.shadow_inputs == 6 && scene.shadow_triangles->size() == 3 &&
            scene.shadow_radiance->size() == 1 && scene.shadow_radiance->front() == 0x00bf7f3fu,
            "A collinear face consumed a hit or changed the surviving placement's light");
    require(depth[2 * width + 6] == 255, "A valid live polygon did not cast");
    require(depth[6 * width + 13] == 0, "A live polygon discarded during model conversion still cast");
}

void hidden_marker_casters() {
    Directory fixture;
    const auto data = fixture.root / "data";
    fs::create_directories(data / "general/day");
    std::ofstream(data / "general/system_classes.txt") << "resource_handler { object_default_x_angle=0; }";
    std::ofstream(data / "general/day/object_classes.txt");
    std::ofstream(data / "general/object_classes.txt")
        << "Player_Start_Location_Class {trimesh_file=\"data/marker.txt\"; material_file=\"data/marker_mat.txt\";}\n"
           "Camera_Class {editor_trimesh_file=\"data/marker.txt\"; editor_material_file=\"data/marker_mat.txt\";}\n"
           "Start_Point_Class {trimesh_file=\"data/marker.txt\"; material_file=\"data/marker_mat.txt\";}\n";
    std::ofstream(data / "marker.txt") << "hx_file=\"data/marker.hx\"; hx_mesh_name_lod0=\"v\"; scale={1,1,1};";
    std::ofstream(data / "marker_mat.txt") << "material { material_name=\"frame.tga\"; material_type=\"normal\"; }";
    std::ofstream(data / "object_data.txt")
        << "Player_Start_Location {loc={12,150,8}; offset={0,-4,0}; uniform_scale=2;"
           "quat={0,{0,1,0}}; melt_height=2; level_inclusion_mask=0;}\n"
           "Camera {loc={20,150,14}; offset={4,-4,6}; quat={0,{0,1,0}}; melt_height=2; level_inclusion_mask=0;}\n"
           "Start_Point {loc={12,0,20}; offset={0,-4,0};}\n";
    constexpr std::array<surrender::Position, 3> positions{{{0,0,0}, {0,0,4}, {4,0,0}}};
    write_plane(data / "marker.hx", positions);

    const Installation game(fixture.root);
    constexpr unsigned size = 32;
    const HeightField grid{size, size, 2, std::vector<float>(size * size)};
    SceneryUploads renderer;
    TextureLibrary textures(game, renderer);
    CourseSource source{game, grid, "data/", "", "day", {}, textures, renderer};
    std::array<std::uint8_t, size * size> depth{};
    ShadowBake bake(grid, vec3(0,-1,0), size, size, depth);
    source.shadow_bake = &bake;
    CourseScene scene;
    scene.shadow_triangles.emplace();
    build_scenery(source, scene);
    require(depth[4 * size + 2] == 255, "The hidden rider start must cast with its authored rotation and scale");
    require(depth[10 * size + 14] == 255, "The hidden camera must cast with its offset but not its authored rotation");
    require(depth[10 * size + 6] == 0, "The timing start is not an editor mesh caster");
    require(scene.objects.empty() && scene.shadow_triangles->empty() && renderer.mesh_colors.empty(),
            "Editor markers must stay absent from visible and ray-traced scenery");

    fs::remove(data / "marker.hx");
    source.shadow_bake = nullptr;
    CourseScene supplied_map;
    build_scenery(source, supplied_map);
    require(supplied_map.warnings.empty(), "Editor geometry was opened even though no map was being baked");
}

// Two faces folded by 30 degrees along an edge where their materials change,
// placed once as a live mesh and once as a baked class part.
void smooth_seams() {
    Directory fixture;
    const auto data = fixture.root / "data";
    fs::create_directories(data / "general/day");
    std::ofstream(data / "general/system_classes.txt") << "resource_handler { object_default_x_angle=0; }";
    std::ofstream(data / "general/day/object_classes.txt");
    std::ofstream(data / "general/object_classes.txt")
        << "live_mesh { trimesh_file=\"data/model.txt\"; material_file=\"data/material.txt\"; }\n"
           "solid_class { trimesh_file=\"data/model.txt\"; material_file=\"data/material.txt\"; }";
    std::ofstream(data / "object_data.txt") << "live { loc={3,0,3}; } solid { loc={9,0,3}; }";
    std::ofstream(data / "model.txt") << "hx_file=\"data/fold.hx\"; hx_mesh_name_lod0=\"v\"; scale={1,1,1};";
    std::ofstream(data / "material.txt")
        << "material { material_name=\"frame.tga\"; texture=\"data/frame.tga\"; }"
           "material { material_name=\"not_defined\"; texture=\"data/frame.tga\"; }";
    constexpr char pixel[] = "\0\0\2\0\0\0\0\0\0\0\0\0\1\0\1\0\x18\x20\xff\xff\xff";
    std::ofstream(data / "frame.tga", std::ios::binary).write(pixel, sizeof(pixel) - 1);
    constexpr std::array<surrender::Position, 4> positions{
        plane_positions[0], plane_positions[1], plane_positions[2], surrender::Position{5,0,1.1547f}};
    constexpr std::array<surrender::Triangle, 2> faces{plane_faces[0], surrender::Triangle{2,1,3}};
    constexpr std::array<std::uint32_t, 2> materials{0, 1};
    write_plane(data / "fold.hx", positions, faces, materials);

    const Installation game(fixture.root);
    const HeightField grid{16, 16, 1, std::vector<float>(16 * 16)};
    for (const bool smooth : {false, true}) {
        SceneryUploads renderer;
        TextureLibrary textures(game, renderer);
        const CourseSource source{game, grid, "data/", "", "day", {}, textures, renderer};
        CourseScene scene;
        scene.smooth_normals = smooth;
        build_scenery(source, scene);
        if (!scene.warnings.empty()) throw std::runtime_error("Seam fixture: " + *scene.warnings.begin());
        require(scene.instances.size() == 2, "Missing folded placements");
        for (const auto& instance : scene.instances) {
            require(instance.count == 2, "The two materials must stay separate batches");
            const auto corners = [&](unsigned part) {
                const auto& draw = scene.objects.at(instance.first + part).draw;
                return std::span(renderer.mesh_vertices.at(draw.mesh - 1)).subspan(draw.firstIndex, draw.indexCount);
            };
            unsigned shared = 0, joined = 0;
            for (const auto& a : corners(0))
                for (const auto& b : corners(1))
                    if (a.position == b.position) {
                        ++shared;
                        joined += a.normal == b.normal && a.color == b.color;
                    }
            require(shared == 2 && joined == (smooth ? 2u : 0u),
                    smooth ? "Smoothing left a lighting seam between materials"
                           : "Without smoothing the material seam must keep its own face normals");
        }
    }
}

void fence_batch_order() {
    Directory fixture;
    const auto data = fixture.root / "data";
    fs::create_directories(data / "general/day");
    std::ofstream(data / "general/system_classes.txt") << "resource_handler { object_default_x_angle=0; }";
    std::ofstream(data / "general/day/object_classes.txt");
    std::ofstream(data / "panel.txt") << "hx_file=\"data/plane.hx\"; hx_mesh_name_lod0=\"v\"; scale={1,1,1};"
                                       "lod_0_ambient_coeff=0; lod_0_base_color={1,0,0};";
    write_plane(data / "plane.hx");
    constexpr char pixel[] = "\0\0\2\0\0\0\0\0\0\0\0\0\1\0\1\0\x18\x20\xff\xff\xff";
    std::ofstream(data / "frame.tga", std::ios::binary).write(pixel, sizeof(pixel) - 1);

    constexpr std::array materials{
        "material_type=\"transparent\"; texture=\"data/frame.tga\";",
        "material_type=\"transparent\"; alpha_test=1; texture=\"data/frame.tga\";",
        "material_type=\"additive\"; additive_texture=\"data/frame.tga\";",
        "material_type=\"normal\"; texture=\"data/frame.tga\";",
    };
    {
        std::ofstream classes(data / "general/object_classes.txt");
        for (unsigned i = 0; i < materials.size(); ++i) {
            const auto file = "panel_" + std::to_string(i) + ".txt";
            std::ofstream(data / file) << "material { material_name=\"frame.tga\"; " << materials[i] << " }";
            classes << "fence_mesh { idx=" << i << "; trimesh_file=\"data/panel.txt\"; material_file=\"data/"
                    << file << "\"; gradient_blend_height=" << (i == 1 ? 50 : 0) << "; }\n";
        }
    }
    // The spline starts at X=6, not the first knot. Four 3.2-unit panels
    // consume the remaining 12 units; four 4-unit panels cannot fit here.
    std::ofstream(data / "object_data.txt") << R"(
        fence { control_points={{0,0,0},{6,0,0},{12,0,0},{18,0,0}}; width=.8; trimesh_idx_list="0,1,2,3"; }
    )";

    const Installation game(fixture.root);
    const HeightField grid{32, 32, 1, std::vector<float>(32 * 32)};
    SceneryUploads renderer;
    TextureLibrary textures(game, renderer);
    CourseSource source{game, grid, "data/", "", "day", {}, textures, renderer};
    CourseScene scene;
    scene.lighting.ambient = {.25f, .5f, .75f};
    scene.lighting.sun.color = {};
    scene.shadow_triangles.emplace();
    scene.shadow_radiance.emplace();
    build_scenery(source, scene);
    if (!scene.warnings.empty()) throw std::runtime_error("Fence fixture: " + *scene.warnings.begin());
    require(scene.shadow_triangles->size() == 3 && scene.shadow_radiance->size() == 1 &&
            scene.shadow_radiance->front() == 0x00bf7f3fu,
            "Translucent panels cast rays or the opaque panel lost its fitted light");

    using enum render::BlendMode;
    constexpr std::array expected{AlphaCoverage, Opaque, AlphaBlend, Sum};
    require(scene.instances.size() == 1 && scene.instances.front().count == expected.size(),
            "Fence fixture did not produce one level with four material batches");
    const auto first = scene.instances.front().first;
    for (unsigned i = 0; i < expected.size(); ++i) {
        const auto& draw = scene.objects[first + i].draw;
        require(draw.material.blend == expected[i] && draw.material.depthWrite == (i < 2),
                "Fence batches must submit depth writers first and preserve order within both groups");
        if (expected[i] == Sum) continue;
        const auto colors = std::span(renderer.mesh_colors.at(draw.mesh - 1)).subspan(draw.firstIndex, draw.indexCount);
        require(std::ranges::all_of(colors, [](std::uint32_t color) { return color == 0xffbf7f3fu; }),
                "Combined fence batches must use default level lighting instead of the panel's authored coefficients");
    }

    // Only panel 1 requests a gradient. The vertical opaque panel (3)
    // shares its group, so its base must pick up sunlight from the snow.
    CourseScene sunlit;
    sunlit.lighting.ambient = {};
    sunlit.lighting.sun.direction = {0, 1, 0};
    sunlit.lighting.sun.color = {1, 1, 1};
    std::set<std::string> warnings;
    source.ground_shadows = read_ground_shadows(game, grid, "data/clear.qua", warnings);
    build_scenery(source, sunlit);
    const auto& opaque = sunlit.objects.at(sunlit.instances.at(0).first + 1).draw;
    const auto colors = std::span(renderer.mesh_colors.at(opaque.mesh - 1)).subspan(opaque.firstIndex, opaque.indexCount);
    require(std::ranges::any_of(colors, [](auto c) { return c == 0xffffffffu; }) &&
            std::ranges::any_of(colors, [](auto c) { return (c & 255u) > 200 && (c & 255u) < 255; }),
            "A neighboring fence panel lost the group's ground lighting or its height falloff");
}

void fence_lamps() {
    Directory fixture;
    const auto data = fixture.root / "data";
    fs::create_directories(data / "general/day");
    std::ofstream(data / "general/system_classes.txt") << "resource_handler { object_default_x_angle=0; }";
    std::ofstream(data / "general/day/object_classes.txt");
    std::ofstream(data / "panel.txt") << "hx_file=\"data/plane.hx\"; hx_mesh_name_lod0=\"v\"; scale={1,1,1};";
    write_plane(data / "plane.hx");
    std::ofstream(data / "materials.txt") << "material { material_name=\"frame.tga\"; }";
    {
        std::ofstream classes(data / "general/object_classes.txt");
        for (const int id : {13, 21, 22})
            classes << "fence_mesh { idx=" << id
                    << "; trimesh_file=\"data/panel.txt\"; material_file=\"data/materials.txt\"; disable_melt=1; }\n";
        classes << R"(
            fence_light {
                idx=13; light_on=1; light_type="spot"; light_offset={-1,-3,1};
                light_intensity=25.75; light_attenuation_limit=.25; light_attenuation_qcoeff={3,8,13};
                light_angle={0,0,3}; light_hot_spot_angle=.2; light_spot_angle=.4;
                dazzle_offset={-1,-1,-1}; dazzle_scale_x=-1; dazzle_area_percent=0; dazzle_centre_area_percent=.4;
            }
            fence_light { idx=21; light_on=0; light_offset={-1,0,1}; }
            fence_light { idx=22; light_on=1; light_offset={-1,0,1}; dazzle_scale_y=0; }
        )";
    }
    {
        std::ofstream objects(data / "object_data.txt");
        for (const int id : {13, 21, 22})
            objects << "fence { control_points={{0,0,8},{6,0,8},{12,0,8},{18,0,8}}; width=10; height=2; depth=2;"
                    << " location_offset={2,1,3}; trimesh_idx_list=\"" << id << "\"; }\n";
        objects << R"(
            fence { safety_spline=1; control_points={{0,0,8},{6,0,8}}; trimesh_idx_list="13"; }
        )";
    }

    const Installation game(fixture.root);
    const HeightField grid{32, 32, 1, std::vector<float>(32 * 32, 8)};
    SceneryUploads renderer;
    TextureLibrary textures(game, renderer);
    std::array<std::uint8_t, 32 * 32> depth{};
    ShadowBake bake(grid, {0, -1, 0}, 32, 32, depth);
    CourseSource source{game, grid, "data/", "", "day", {}, textures, renderer};
    const auto close = [](vec3 a, vec3 b) { return glm::length(a - b) < .0001f; };
    for (auto* shadow : {static_cast<ShadowBake*>(nullptr), &bake}) {
        source.shadow_bake = shadow;
        CourseScene scene;
        build_scenery(source, scene);
        require(scene.lamps.size() == 2, "Safety fences, disabled slots, and shadow baking must not add lights");
        const auto& light = scene.lamps.front();
        require(close(light.light.position, {8,3,13}) && light.light.range == 10 && light.intensity == 25.75f,
                "Fence lights must fit the panel and use the point-light range without truncating emission");
        require(close(light.halo.position, {8,7,9}) && light.halo.glow.scale.x == -1 &&
                    light.halo.glow.area == 0 && light.halo.centre.area == .4f,
                "The dazzle must use a separate offset and retain its centre when the glow has zero area");
        require(close(scene.lamps.back().light.position, {8,9,13}) &&
                    scene.lamps.back().halo.glow.scale == glm::vec2(0),
                "A zero glow axis suppresses the dazzle, not its point light");
        const auto candidates = scene.lamp_grid.at(8, 13);
        require(candidates.size() == 2 && candidates[0] == 0 && candidates[1] == 1,
                "Fence lights did not reach terrain/mesh lighting in placement order");
        DazzleSelection dazzles;
        dazzles.load(1, scene.lamp_carriers.size());
        require(dazzles.select({{-16, -16, -16}, {32, 32, 32}}, scene.lamp_carriers, scene.lamps).empty(),
                "Fence bulbs must not take a dazzle slot even when their mesh is visible");
    }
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
                        << (state == 1 ? "normal_offset={-1,0,0};" : "")
                        << (group == "live" ? "texture_animation_file_list=\"data/frame.tga\";" : "") << "}\n";
                placements << name << " { loc={2,0,3}; uniform_scale=2; }\n";
            }
        }
        classes << "fitted_mesh { trimesh_file=\"data/model0.txt\"; material_file=\"data/material.txt\";"
                   "texture_animation_file_list=\"data/frame.tga\"; normal_offset={1,0,0}; }\n";
        placements << "fitted { loc={2,0,3}; quat={0,{0,1,0}}; uniform_scale=2; melt_height=1; }\n";
        for (const auto name : {"Truck", "Landcruiser", "Tree_Fir_1"}) {
            classes << name << "_Class { trimesh_file=\"data/model0.txt\"; material_file=\"data/material.txt\";"
                    << "location_offset={3,4,5}; ";
            if (std::string_view(name) != "Landcruiser") classes << "enable_melt = +0; ";
            if (std::string_view(name) == "Tree_Fir_1")
                classes << "trimesh_file_2=\"data/model0.txt\"; material_file_2=\"data/material.txt\"; enable_melt_2=1; ";
            classes << "}\n";
            placements << name << " { loc={+1,99,\t+4}; offset={+1,-.5,-1};"
                       << "quat={+.5,{+.5,0,0}}; uniform_scale=+2; melt_height=-1; }\n";
        }
        classes << "live0_light { light_offset={1,2,3}; dazzle_offset={3,0,1}; dazzle_scale_x=-2; dazzle_scale_y=3; }\n"
                << "live0_light { light_offset={0,1,0}; dazzle_scale_x=1; dazzle_scale_y=0; }\n";
        const auto fitted_lamp = [&](std::string_view type, bool enabled, float cutoff) {
            classes << "fitted_light { light_type=\"" << type << "\"; light_on=" << enabled
                    << "; light_offset={1,2,3}; dazzle_offset={3,1,-1}; dazzle_scale_x=2; dazzle_scale_y=3;"
                    << " light_color={.25,.5,.75}; light_intensity=25.75; light_attenuation_limit=" << cutoff << ";";
            if (type == "spot")
                classes << " light_angle={-1,2,3}; light_attenuation_qcoeff={6,8,10}; light_exponent=2;"
                        << " light_hot_spot_angle=.1; light_spot_angle=.25; light_static_light=0; light_no_specular=1;";
            classes << " }\n";
        };
        fitted_lamp("point", true, .25f);
        fitted_lamp("spot", true, .25f);
        fitted_lamp("spot", true, 1.f);
        fitted_lamp("spot", false, .25f);
    }
    const Installation game(fixture.root);
    const HeightField grid{4, 4, 1, std::vector<float>(16)};
    SceneryUploads renderer;
    TextureLibrary textures(game, renderer, {TextureResolution::medium, TextureDepth::high_color});
    require(textures.texture("DATA/GRAY.vSt") == 2, "Case-insensitive Targa alias did not reach the texture upload");
    const CourseSource source{game, grid, "data/", "", "day", {}, textures, renderer};
    CourseScene scene;
    scene.lamps_enabled = false;
    scene.lighting.ambient = {};
    scene.lighting.sun.direction = {1,0,0};
    scene.lighting.sun.color = vec3(1);
    build_scenery(source, scene);
    if (!scene.warnings.empty()) throw std::runtime_error("Scenery fixture: " + *scene.warnings.begin());
    require(scene.instances.size() == 14, "Fixture did not build all scenery placements");
    require(scene.lamps.size() == 5, "An enabled placement lamp must survive an authored spot type, but not light_on=0");
    require(scene.lamps[0].light.position == vec3(4,4,9) &&
            scene.lamps[0].halo.position == vec3(8,0,5) && scene.lamps[0].halo.glow.scale == glm::vec2(-2,3),
            "A mirrored dazzle must retain its signed size and its separate placement offset");
    require(scene.lamps[1].light.position == vec3(2,2,3) && scene.lamps[1].halo.glow.scale == glm::vec2(0),
            "A zero dazzle axis must suppress the halo without removing the point light");
    for (unsigned i = 2; i < 5; ++i) {
        const auto& lamp = scene.lamps[i];
        require(lamp.light.position == vec3(0,4,-3) && lamp.halo.position == vec3(-4,2,5) &&
                lamp.halo.glow.scale == glm::vec2(2,3),
                "Point and spot descriptors must attach the lamp and halo at separate rotated, scaled offsets");
        require(lamp.light.color == vec3(.25f,.5f,.75f) && lamp.intensity == 25.75f &&
                lamp.light.range == (i == 4 ? 5.f : 10.f),
                "Spot controls must not affect point emission; only the attenuation limit changes this range");
    }

    const glm::mat3 camera({0,0,-1}, {-.6f,.8f,0}, {.8f,.6f,0});
    const SceneryFacingAxes axes(glm::mat4(glm::transpose(glm::mat3(camera[0], -camera[1], -camera[2]))));
    const auto colors = [&](const render::DrawItem& draw) {
        return std::span(renderer.mesh_colors.at(draw.mesh - 1)).subspan(draw.firstIndex, draw.indexCount);
    };
    for (unsigned i = 0; i < 9; ++i) {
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
        const auto expected = i == 1 ? 0xffb4b4b4u : 0xff000000u;
        require(std::ranges::all_of(colors(part.draw), [&](auto color) { return color == expected; }),
                "The normal offset must shade regular live meshes, not baked or billboard meshes");
    }
    const auto& fitted = scene.objects.at(scene.instances[9].first).draw;
    require(std::ranges::count(colors(fitted), 0xffb4b4b4u) == 1,
            "The fitted mesh must offset its normals before applying the placement rotation and terrain contact light");
    const auto& truck = scene.objects.at(scene.instances[10].first);
    require(vec3(truck.draw.model[3]) == vec3(2,-.5f,3) &&
            vec3(truck.draw.model[1]) == vec3(0,1,1) &&
            truck.center == vec3(4,-.5f,3),
            "The disabled class fit must retain the grounded, pitched mesh without applying a child offset");
    const auto& landcruiser = scene.objects.at(scene.instances[11].first);
    require(landcruiser.center == vec3(4,-.75f,2.75f),
            "The default class fit must retain the signed melt height and clip the lower edge");
    const auto& later_part = scene.objects.at(scene.instances[13].first);
    require(vec3(later_part.draw.model[3]) == vec3(2,-.5f,3) && later_part.center == vec3(4,-.5f,3),
            "A later static class part cannot re-enable fit after an earlier part clears it");
}
}

int main() {
    try { scenery_paint_clock(); shadow_settings(); placement_settings(); installed_detail(); graphics_settings(); cells(); snow_clipping(); trimesh_slots(); baked_patches(); levels(); attachment_frames(); facing(); placed_alignment(); mesh_material_cutouts(); scenery_mips(); baked_level_lighting(); live_caster_faces(); hidden_marker_casters(); smooth_seams(); fence_batch_order(); fence_lamps(); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
