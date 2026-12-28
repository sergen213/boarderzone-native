#include "dazzle.hpp"
#include "optics_capture.hpp"
#include "sun_flare.hpp"

#include <QTemporaryDir>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

bool near(float value, float expected) { return std::abs(value - expected) < .0001f; }

render::SceneParams camera(float horizontal = 1) {
    render::SceneParams result;
    result.cameraPosition = {20, -7, 30};
    result.view[3] = glm::vec4(-result.cameraPosition, 1);
    result.projection[0][0] = horizontal;
    result.projection[1][1] = 4.f / 3;
    result.projection[2] = {0, 0, -1.001f, -1};
    result.projection[3] = {0, 0, -.2f, 0};
    return result;
}

void start_probes(DazzleProbes& probes, LightOcclusion& depth, const render::SceneParams& view,
                  int width = 640, int height = 480) {
    depth.begin(view.cameraPosition, {0, 0, -1}, .1f);
    probes.begin(view, {0, 0, width, height}, depth);
}

unsigned visible_samples(const SunFlareOptics::Projection& sun, const DazzleProbes& probes) {
    unsigned visible = 0;
    for (std::size_t i = 0; i < 9; ++i) visible += probes.visible(sun.first_probe + i);
    return visible;
}

struct Panel {
    std::array<render::Vertex, 3> vertices;

    void block(LightOcclusion& depth, glm::vec3 center, float half_width) {
        vertices[0].position = center + glm::vec3(-half_width, -half_width, 0);
        vertices[1].position = center + glm::vec3(half_width, -half_width, 0);
        vertices[2].position = center + glm::vec3(0, half_width, 0);
        static constexpr std::array indices{0u, 1u, 2u};
        depth.submit_terrain(vertices, indices, center, 2 * half_width);
    }
};

void sky_perspective() {
    SkyPerspective sky;
    const glm::vec3 eye(4, 38, 19);
    sky.read(parse_settings("Environment_Cube", "persp_scale=.35;"));
    // The three coordinates separate the different float rounding points.
    require(sky.center(eye) == glm::vec3(131.40001f, 71.936005f, 52.97692f),
            "sky displacement rounded at the wrong stage");
    const glm::vec3 pivot(550, 1250, 650);
    require(sky.center(pivot) == pivot, "sky moved at the world reference point");

    sky.read(parse_settings("Environment_Cube", "persp_scale=1; persp_scale=-.25;"));
    require(sky.center({850, -1250, 1950}) == glm::vec3(900, -1300, 2000),
            "last signed perspective scale did not move the cube away from its reference");
    sky.read({});
    require(sky.center(eye) == eye, "omitted perspective scale retained another course's offset");
    sky.read(parse_settings("Environment_Cube", "persp_scale=0;"));
    require(sky.center(eye) == eye, "stock cube did not follow the camera");
}

void images() {
    SunFlareOptics optics;
    optics.read(parse_settings("light", R"(
        sun_flare_count = 3;
        sun_flare_direction = {3,0,-4}; sun_flare_sample_area = 10;
        sun_flare_white_out = 0.75; sun_flare_white_out_size = 2;
        sun_flare_size_0 = 64; sun_flare_gradient_0 = {0.8,0.4,0.2};
        sun_flare_size_1 = 64; sun_flare_gradient_1 = {0.4,0.8,1};
        sun_flare_size_2 = 64; sun_flare_location_2 = 1.5;
    )"));
    DazzleProbes probes;
    LightOcclusion depth;
    for (int width : {640, 1280}) {
        const auto view = camera(640.f / width);
        start_probes(probes, depth, view, width);
        const auto sun = optics.project(view, width, 480, 100, probes);
        require(visible_samples(sun, probes) == 9 && near(sun.depth, 72), "wrong direction normalization or cube range");
        const auto primary = optics.sprite(sun, 0, .25f);
        const auto glow = optics.sprite(sun, 1, .25f);
        const auto ghost = optics.sprite(sun, 2, .25f);
        require(near(primary.model[3].x, 74) && near(ghost.model[3].x, -7) && near(ghost.model[3].z, -42),
                "ghost did not cross the optical axis at constant depth");
        require(primary.material.depthTest && !primary.material.depthWrite && !glow.material.depthTest &&
                primary.material.blend == render::BlendMode::Sum && glow.material.blend == render::BlendMode::Sum,
                "wrong primary or ghost occlusion and blending");
        require(primary.material.color == glm::vec4(.8f, .4f, .2f, 1) &&
                glow.material.color == glm::vec4(.1f, .2f, .25f, 1), "visibility scaled the wrong layer or channel");
        const float horizontal = width * view.projection[0][0] / sun.depth;
        const float vertical = 480 * view.projection[1][1] / sun.depth;
        require(near(primary.model[0].x * horizontal, 64) && near(primary.model[1].y * vertical, 64) &&
                near(glow.model[0].x * horizontal, 96) && near(ghost.model[0].x * horizontal, 64),
                "non-square sprite or wrong white-out size");
    }
}

void probe_layout() {
    SunFlareOptics optics;
    optics.read(parse_settings("light", "sun_flare_count=1; sun_flare_direction={3,0,-4}; sun_flare_sample_area=10;"));
    const auto view = camera();
    DazzleProbes probes;
    LightOcclusion depth;
    depth.enabled = true;
    Panel panel;
    // Visibility is sampled at these pixel centres, not at the unshifted
    // anchors. Check the centre, both X cardinals and the first diagonal.
    struct Pixel { std::size_t probe; int x, y; };
    constexpr Pixel pixels[] = {{0, 561, 241}, {1, 538, 241}, {2, 583, 241}, {5, 576, 225}};
    for (const auto pixel : pixels) {
        // Clip-space bias changes the 72-unit ray to 28.8 units.
        for (const float distance : {28.7f, 28.9f}) {
            start_probes(probes, depth, view);
            const float x = (2.f * pixel.x + 1) / 640 - 1;
            const float y = (1 - (2.f * pixel.y + 1) / 480) / view.projection[1][1];
            panel.block(depth, view.cameraPosition + distance * glm::vec3(x, y, -1), .02f);
            const auto sun = optics.project(view, 640, 480, 100, probes);
            require(probes.visible(sun.first_probe + pixel.probe) == (distance > 28.8f) &&
                    visible_samples(sun, probes) == (distance > 28.8f ? 9u : 8u),
                    "Wrong biased sun depth, read pixel or probe order");
        }
    }
}

void projection_boundaries() {
    SunFlareOptics optics;
    DazzleProbes probes;
    LightOcclusion depth;
    const auto project = [&](const render::SceneParams& view) {
        start_probes(probes, depth, view);
        return optics.project(view, 640, 480, 100, probes);
    };
    optics.read(parse_settings("light", "sun_flare_count=1; sun_flare_direction={0,0,-1};"
                                       "sun_flare_sample_area=180;"));
    auto rotated = camera();
    rotated.cameraPosition = {10000, 0, 0};
    rotated.view[0] = {.8f, .6f, 0, 0};
    rotated.view[1] = {-.6f, .8f, 0, 0};
    rotated.view[3] = {-8000, -6000, 0, 1};
    // The residual of 10000 * float(0.8) - 8000 admits the left marker.
    // Six markers pack, so the set bits at source rows 0, 1 and 5 can read.
    require(visible_samples(project(rotated), probes) == 3,
            "view translation rounded away the inward probe");

    auto distant = camera();
    distant.projection[2][2] = -1.00000011920928955078125f;
    distant.projection[3][2] = -.000012f;
    // The full Z row rounds to 90, exactly W. Rounding its product first
    // leaves Z one float below W and admits false visibility.
    require(visible_samples(project(distant), probes) == 0,
            "marker projection rounded before adding the depth translation");

    optics.read(parse_settings("light", "sun_flare_count=2; sun_flare_direction={3,0,-4};"
                                       "sun_flare_size_1=64; sun_flare_white_out=0.111111119389534;"
                                       "sun_flare_white_out_size=1024;"));
    // NDC X is float(1/3). Its exact square is just below the threshold;
    // rounding it to float first would make the two compare equal.
    const auto sun = project(camera(4.f / 9));
    const auto glow = optics.sprite(sun, 1, 1);
    require(near(glow.model[0].x * 640 / sun.depth, 64.0009765625f),
            "white-out dropped the sub-float radius difference");
}

void visibility() {
    SunFlareOptics optics;
    DazzleProbes probes;
    LightOcclusion depth;
    const auto project = [&](const render::SceneParams& view, float distance = 100, int width = 640, int height = 480) {
        start_probes(probes, depth, view, width, height);
        return optics.project(view, width, height, distance, probes);
    };
    const auto edge_settings = parse_settings("light", "sun_flare_count=1; sun_flare_direction={1,0,-1};"
                                                       "sun_flare_sample_area=10; sun_flare_filter=2;");
    optics.read(edge_settings);
    const auto edge = project(camera());
    // Three inward probes pack, but only the left probe has a set mask
    // in the first three source rows.
    require(visible_samples(edge, probes) == 1 && near(optics.exposure(edge, probes), 1.f / 18),
            "Wrong sparse edge visibility or first-frame exposure");
    require(near(optics.exposure(project(camera(.5f)), probes), 5.f / 9) &&
            near(optics.exposure(project(camera(2)), probes), .5f) &&
            optics.exposure(project(camera(2)), probes) == 0, "Exposure did not expire on offscreen views");
    optics.exposure(project(camera(.5f)), probes);
    optics.read(edge_settings);
    require(optics.exposure(project(camera(2)), probes) == 0, "Old course leaked into a new exposure");

    // Eye X = -81, depth = 108. The left probe at -84 projects exactly
    // onto -W; projecting -81 and -3 separately rounds just inside.
    optics.read(parse_settings("light", "sun_flare_count=1; sun_flare_direction={-3,0,-4};"
                                       "sun_flare_sample_area=6; sun_flare_filter=1;"));
    const auto grazing = project(camera(9.f / 7), 150);
    require(visible_samples(grazing, probes) == 7 && near(optics.exposure(grazing, probes), 7.f / 9),
            "left clip-plane probe leaked into sun exposure");

    // 0.7 * 36 projects to exactly 90 here. A float coefficient would
    // pull the two left diagonals inside; only the vertical column survives.
    optics.read(parse_settings("light", "sun_flare_count=1; sun_flare_direction={0,0,-1};"
                                       "sun_flare_sample_area=72;"));
    require(visible_samples(project(camera(25.f / 7)), probes) == 1,
            "sun diagonals lost their clip-plane equality");

    optics.read(parse_settings("light", "sun_flare_count=1; sun_flare_direction={0,0,-1};"));
    require(visible_samples(project(camera(), 100, 2, 4), probes) == 0 &&
            visible_samples(project(camera(), 100, 3, 4), probes) == 9, "marker readback crossed the right edge");
    require(visible_samples(project(camera(), 300), probes) == 0, "far-plane probes survived");
    optics.read(parse_settings("light", "sun_flare_count=1; sun_flare_direction={0,0,1};"));
    require(visible_samples(project(camera()), probes) == 0, "sun behind camera was visible");
}

void lamp_prefix() {
    SunFlareOptics optics;
    optics.read(parse_settings("light", "sun_flare_count=1; sun_flare_direction={0,0,-1};"
                                       "sun_flare_sample_area=10; sun_flare_filter=1;"));
    const auto view = camera();
    DazzleProbes probes;
    LightOcclusion depth;
    depth.enabled = true;
    Panel panel;
    for (bool clipped_lamp : {false, true}) {
        start_probes(probes, depth, view);
        panel.block(depth, view.cameraPosition + glm::vec3(-.5f, 0, -1), .05f);
        if (clipped_lamp) probes.append({1, 0, 0, 1}, .3f);
        const auto row = probes.size();
        probes.append(view.projection * glm::vec4(-2, 0, -4, 1), .3f);
        const auto sun = optics.project(view, 640, 480, 100, probes);
        // A clipped preceding source moves the first clear sun marker into
        // the blocked lamp's packed slot, leaving the final sun slot unwritten.
        require(probes.visible(row) == clipped_lamp &&
                near(optics.exposure(sun, probes), clipped_lamp ? 8.f / 9 : 1),
                "Lamp and sun visibility did not share the same packed slots");
    }
}

void draw_history() {
    QTemporaryDir root;
    require(root.isValid(), "Cannot create flare fixture");
    Installation game{fs::path(root.path().toStdString())};
    HeightField terrain{2, 2, 1, std::vector<float>(4)};
    OpticsCapture capture;
    TextureLibrary textures(game, capture);
    CourseScene scene;
    scene.lighting = camera();
    scene.occlusion.enabled = true;
    const CourseSource level{game, terrain, {}, {}, "day", parse_settings("level", R"(
        Light_Class {
            sun_flare_count=2; sun_flare_direction={0,0,-1}; sun_flare_filter=4;
            sun_flare_size_0=64; sun_flare_size_1=32;
            sun_flare_gradient_0={.8,.4,.2}; sun_flare_gradient_1={.25,.5,1};
        }
    )"), textures, capture, ModelAxes(Settings{})};
    const CourseSource disabled{game, terrain, {}, {}, "night",
                                parse_settings("level", "Light_Class { sun_flare_count=0; };"),
                                textures, capture, ModelAxes(Settings{})};
    SunFlare warm, direct;
    warm.load(level, scene);
    DazzleProbes probes;
    Panel panel;
    const auto paint = [&](SunFlare& flare, bool blocked, float expected) {
        capture.draws.clear();
        start_probes(probes, scene.occlusion, scene.lighting);
        if (blocked) panel.block(scene.occlusion, scene.lighting.cameraPosition + glm::vec3(0, 0, -10), 2);
        const auto sun = flare.project(scene, 640, 480, 100, probes);
        flare.draw(capture, scene, sun, probes);
        if (!expected) {
            require(capture.draws.empty(), "Zero exposure submitted a primary or secondary flare");
        } else {
            require(capture.draws.size() == 2, "Visible glare did not submit both images");
            const auto& primary = capture.draws[0].material;
            const auto& secondary = capture.draws[1].material;
            require(primary.color == glm::vec4(.8f, .4f, .2f, 1) && primary.depthTest &&
                    secondary.color == glm::vec4(.25f * expected, .5f * expected, expected, 1) && !secondary.depthTest,
                    "The frame filter changed the primary or failed to attenuate the secondary");
        }
    };
    paint(warm, false, .25f);
    paint(warm, false, .5f);
    scene.lighting.cameraPosition.x += 15;
    scene.lighting.view[3] = glm::vec4(-scene.lighting.cameraPosition, 1);
    direct.load(level, scene);
    paint(direct, false, .25f); // A new direct view has no exposure from earlier positions.
    paint(warm, false, .75f);   // A jump in a living view advances, but does not clear, the filter.
    paint(warm, false, 1);
    for (float expected : {.75f, .5f, .25f, 0.f}) paint(warm, true, expected);
    paint(warm, false, .25f);
    warm.load(disabled, scene);
    capture.draws.clear();
    start_probes(probes, scene.occlusion, scene.lighting);
    probes.append({1, 0, 0, 1}, .3f);
    probes.append(scene.lighting.projection * glm::vec4(0, 0, -4, 1), .3f);
    const auto inactive = warm.project(scene, 640, 480, 100, probes);
    warm.draw(capture, scene, inactive, probes);
    require(capture.draws.empty() && !probes.visible(1), "Disabled sun affected drawing or a sparse lamp mask");
}

void invalid_settings() {
    for (const auto* source : {"sun_flare_count=8;", "sun_flare_count=1.5;",
                               "sun_flare_count=1; sun_flare_filter=0;"}) {
        SunFlareOptics optics;
        try { optics.read(parse_settings("light", source)); }
        catch (const std::runtime_error&) { continue; }
        throw std::runtime_error("invalid sun flare settings accepted");
    }
}
} // namespace

int main() {
    try {
        sky_perspective(); images(); probe_layout(); projection_boundaries(); visibility();
        lamp_prefix(); draw_history(); invalid_settings();
    }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
