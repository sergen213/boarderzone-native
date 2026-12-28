#include "mesh_lighting.hpp"
#include "world.hpp"

#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
using glm::vec3;
using Path = MeshLighting::Path;
constexpr vec3 up{0,-1,0};
constexpr vec3 white{1};
constexpr vec3 black{};

void expect(vec3 actual, vec3 expected, const char* message) {
    if (!(glm::length(actual - expected) < .00001f)) throw std::runtime_error(message);
}

void levels() {
    const auto config = parse_settings("tricnf.txt", R"(
        lod_0_sun_coeff = 0.5;
        lod_2_face_to_sun = 1;
        lod_2_sun_coeff = 0.75;
        lod_2_ambient_coeff = 0.25;
        lod_2_base_color = {0,0.1,0.2};
    )");
    MeshLighting light;
    const vec3 ambient(.2f,.4f,.6f);
    light.reset(Path::Static, mesh_coefficients(config, 0), ambient, up, white, {}, 0);
    expect(light.sample({}, -up), ambient, "back faces cannot reverse the sun");
    expect(light.sample({}, up), ambient + .5f, "directional scale");
    light.reset(Path::Static, mesh_coefficients(config, 2), ambient, up, white, {}, 0);
    expect(light.sample({}, -up), {.8f,.95f,1.1f}, "sun-facing LOD must keep its own base color");
    if (vertex_color(light.sample({}, up)) != 0xfffff2ccu) throw std::runtime_error("packed RGB order or truncation");
    const vec3 sky(.3f,0,.4f);
    light.reset(Path::Static, {}, sky, up, black, {}, 0);
    expect(light.sample({}, up), sky, "static ambient with missing green");
    light.reset(Path::Moving, {}, sky, up, black, {}, 0);
    expect(light.sample({}, up), black, "moving model zero-channel branch");
}

void emissive_normals() {
    const glm::mat3 turn{{.6f,.8f,0}, {-.8f,.6f,0}, {0,0,1}};
    // The halfway X addition rounds to 1 before the reciprocal length.
    // The two affine dot products then round only after summing.
    const auto tilted = offset_emissive_normal({1,0,0}, {0x1p-24f,.125f,0}, turn);
    if (tilted != vec3(0x1.fc0bdap-2f, 0x1.bc8a5ep-1f, 0))
        throw std::runtime_error("emissive normal add, normalization or rotation rounded at the wrong stage");

    const glm::mat3 identity(1);
    const vec3 offset{1,0,0};
    const auto tiny = offset_emissive_normal({-1,-0x1p-76f,0}, offset, identity);
    if (tiny != up) throw std::runtime_error("emissive normalization rounded the squared length to zero");

    MeshLighting light;
    light.reset(Path::Moving, {.base = vec3(.125f)}, vec3(.25f), up, white, {}, 0);
    light.add_lamp(up, white, 1, .5f);
    expect(light.sample({}, offset_emissive_normal(-offset, offset, identity)), vec3(.375f),
           "a cancelled emissive normal must keep base and ambient but not directional or lamp light");
}

void terrain_contact() {
    MeshLighting light;
    light.reset(Path::Static, {}, black, up, black, {2,0,3}, 0);
    light.add_lamp({2,-2,3}, white, 3, 2);
    const auto ground = [&](vec3 p) { return light.sample(p, up); };
    expect(blend_mesh_ground(black, {2,-.5f,3}, 0, 1, ground), vec3(.25f), "lamp sampled above terrain");
    expect(blend_mesh_ground(black, {2,.5f,3}, 0, 1, ground), vec3(.25f), "lamp sampled below terrain");

    const auto blended = blend_mesh_ground({2,.25f,0x1.000002p0f}, {0,.75f,0}, 0, 1,
                                           [](vec3) { return vec3(-1,2,0x1.fffffep-2f); });
    expect(blended, {1.5f,.4375f,.875f}, "saturate ground only before blending");
    if (blended.b != .875f + 0x1p-24f) throw std::runtime_error("terrain blend rounded individual products");

    int samples = 0;
    const auto count_sample = [&](vec3) { ++samples; return white; };
    blend_mesh_ground(black, {}, 1, 1, count_sample);
    if (samples != 1) throw std::runtime_error("melt boundary dropped the terrain sample");
    blend_mesh_ground(black, up * 0x1p-25f, 1, 1, count_sample);
    if (samples != 1) throw std::runtime_error("rounded height admitted a sample outside the melt band");
}

void fitted_live_contact() {
    const auto contact = [](vec3 p) {
        if (p != vec3(2, 1, 3)) throw std::runtime_error("live lamp sampled off the terrain surface");
        return vec3(2, .5f, -1);
    };
    if (fitted_live_color(black, {2, 3, 3}, 1, contact) != 0xff0080ffu)
        throw std::runtime_error("submerged live vertex did not take the saturated ground light");

    const vec3 mesh(.4999f, .375f, 1);
    if (fitted_live_color(mesh, {2, .25f, 3}, 1, [](vec3) { return black; }) != 0xffbf475fu)
        throw std::runtime_error("live blend did not use packed mesh bytes and nearest rounding");

    int samples = 0;
    const auto ground = [&](vec3 p) { ++samples; return contact(p); };
    if (fitted_live_color(mesh, {2, 0, 3}, 1, ground) != vertex_color(mesh) || samples != 1)
        throw std::runtime_error("one-unit live contact lost its mesh color or skipped the sample");
    if (fitted_live_color(mesh, {2, -0x1p-23f, 3}, 1, ground) != vertex_color(mesh) || samples != 1)
        throw std::runtime_error("live contact sampled beyond the one-unit band");
}

void fitted_point_lamp() {
    // Village night Lamp: sqrt(50 / .04f), tinted warm. At exact tangency
    // the stored distance square rounds up to 1250, above the wide range square.
    constexpr float range = 0x1.1ad7bcp+5f;
    constexpr std::uint32_t unlit = 0xff333333u;
    CourseScene scene;
    scene.lighting.sun.color = black;
    scene.lamp_grid = LampGrid(std::array{LampGrid::Lamp{2, 3, range}});
    auto& lamp = scene.lamps.emplace_back(CourseLamp{{{2, -range, 3}, {1, .5f, .2f}, range}, 50});
    const auto color = [&](vec3 normal) {
        return fitted_live_color(black, {2, .25f, 3}, 0, [&](vec3 contact) {
            return ground_light(contact, normal, scene, vec3(.2f), 1.f);
        });
    };

    if (color(up) != unlit) throw std::runtime_error("Rounded lamp range admitted a fitted contact outside the cutoff");
    lamp.light.position.y = std::nextafter(-range, 0.f);
    if (color(up) != 0xff35383du) throw std::runtime_error("Fitted contact just inside the lamp cutoff lost its tint");
    if (color(-up) != unlit) throw std::runtime_error("A back-facing fitted contact received diffuse lamp light");

    lamp.light.position.y = -.01f;
    lamp.intensity = .0004f;
    if (color(up) != 0xff476699u) throw std::runtime_error("Fitted contact used the attenuation floor to normalize the lamp");
    lamp.intensity = -lamp.intensity;
    if (color(up) != unlit) throw std::runtime_error("A negative diffuse lamp subtracted after its channel clamp");
    lamp.intensity = -lamp.intensity;
    scene.lamp_grid = {};
    if (color(up) != unlit) throw std::runtime_error("A disabled lamp still illuminated the fitted contact");
}

void lamp_precision() {
    MeshLighting light;
    light.reset(Path::Moving, {}, black, up, black, {}, 0);
    light.add_lamp({1, -0x1p-13f, 0}, white, 1, 1);
    expect(light.sample({}, {1,0,0}), black, "rounding the sphere distance admitted a lamp outside its reach");
    light.add_lamp({.4f, -.1f, 0}, white, .41231057f, 1);
    expect(light.sample({}, up), white, "rounding the sphere distance discarded a lamp inside its reach");

    light.reset(Path::Rider, {}, black, up, black, {}, 0);
    light.add_lamp({.3f, -.4f, 0}, white, 1, .25f);
    if (vertex_color(light.sample({}, up)) != 0xffcbcbcbu)
        throw std::runtime_error("rider attenuation used a rounded squared distance");

    light.reset(Path::Static, {}, vec3(.1f), up, black, {}, 0);
    light.add_lamp({.7f, -2.2f, .5f}, white, 3, 4.1f);
    if (vertex_color(light.sample({}, up)) != 0xffc7c7c7u)
        throw std::runtime_error("vertex attenuation lost the independent normalization step");

    light.reset(Path::Static, {}, vec3(.1f), up, black, {}, 0);
    light.add_lamp(up, white, 1, .9f);
    constexpr float incidence = 115.f / 255.f;
    const vec3 normal(std::sqrt(1 - incidence * incidence), -incidence, 0);
    if (vertex_color(light.sample({}, normal)) != 0xff808080u)
        throw std::runtime_error("lamp contribution rounded before adding ambient");

    light.reset(Path::Static, {}, black, up, black, {}, 0);
    light.add_lamp({}, white, 1, .5f);
    // The displacement is nonzero, but its square rounds to zero in the attenuation buffer.
    const auto near_lamp = -up * 0x1p-76f;
    if (vertex_color(light.sample(near_lamp, up)) != 0xff7f7f7fu ||
        vertex_color(light.sample(near_lamp, -up)) != 0xff000000u ||
        vertex_color(light.sample(near_lamp, {1,0,0})) != 0xff000000u)
        throw std::runtime_error("lamp did not saturate the quotient of an underflowed squared distance");
}

void signed_lamps() {
    const auto negative = lamp_emission(parse_settings("light", "light_intensity=-2.75; light_attenuation_limit=.5;"));
    if (!negative || negative->range != 2) throw std::runtime_error("negative intensity changed the lamp radius");
    MeshLighting light;
    light.reset(Path::Moving, {}, white, up, black, {}, 0);
    light.add_lamp(up * 2.f, white, negative->range, negative->intensity);
    expect(light.sample({}, up), vec3(.3125f), "signed lamp contribution was truncated or clamped before addition");

    const auto dim = lamp_emission(parse_settings("light", "light_intensity=0.5;"));
    const auto dark = lamp_emission(parse_settings("light", "light_intensity=0;"));
    if (!dim || !dark || dim->range != 0 || dark->range != 0 || dark->intensity != 0)
        throw std::runtime_error("zero-range lamp lost its attachment");
    light.reset(Path::Moving, {}, black, up, black, {}, 1);
    light.add_lamp(up, white, dim->range, dim->intensity);
    expect(light.sample({}, up), vec3(.5f), "fractional intensity lost at zero-range sphere contact");
    if (lamp_emission(parse_settings("light", "light_attenuation_limit=0;")))
        throw std::runtime_error("zero attenuation cutoff admitted an unbounded lamp");
}

void lamps() {
    MeshLighting light;
    light.reset(Path::Static, {}, black, up, black, {}, 1);
    light.add_lamp(up * 3.01f, white, 2, 10);
    expect(light.sample(up, up), black, "lamp outside model sphere");
    light.add_lamp(up * 3.f, white, 2, .5f);
    expect(light.sample(up, up), vec3(.125f), "sphere contact is inclusive");
    expect(light.sample(-up, up), vec3(.03125f), "range was retested per vertex");
    expect(light.sample(up, -up), black, "negative cosine subtracted light");
    light.reset(Path::Static, {}, black, up, black, {}, 0);
    for (int i = 0; i < 10; ++i) light.add_lamp(up * .5f, white, 1, .0625f);
    expect(light.sample({}, up), vec3(.625f), "clamp scalar before intensity; do not stop at eight lamps");
    expect(light.sample(up * .5f, up), black, "zero length light direction");
    light.reset(Path::Rider, {}, black, up, black, {}, 0);
    light.add_lamp(up * .5f, white, 1, .125f);
    expect(light.sample(up, up), vec3(.5f), "rider light must use the origin, not the evaluated vertex");
    light.reset(Path::Rider, {.base = vec3(.125f)}, vec3(.25f), up, vec3(.375f), {}, 0);
    light.add_lamp(up, white, 1, .125f);
    expect(light.sample({}, up, .5f), vec3(.625f), "volume should attenuate base and sun only");
    expect(light.sample({}, up, 0), vec3(.375f), "ambient and lamps should reach a shadowed rider");
    light.reset(Path::Rider, {}, black, up, black, up, 0);
    expect(light.sample({}, up), black, "stale lamps after moving to a different mesh");
}
} // namespace

int main() {
    try {
        levels(); lamps(); lamp_precision(); emissive_normals(); terrain_contact(); fitted_live_contact();
        fitted_point_lamp(); signed_lamps();
    }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
