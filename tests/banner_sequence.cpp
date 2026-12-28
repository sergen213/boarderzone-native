#include "banner_sequence.hpp"
#include "surrender/hx.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace {
using namespace boarder;

void expect(bool condition, const char* reason) {
    if (!condition) throw std::logic_error(reason);
}

void rejects(auto operation) {
    try { operation(); }
    catch (const std::runtime_error&) { return; }
    throw std::logic_error("Invalid banner accepted");
}

surrender::Mesh frame(std::string name, float translation) {
    surrender::Mesh m{};
    m.name = name;
    m.positions = {{0, 0, 0}, {1, 0, 0}, {0, 2, 0}, {0, 0, 4}};
    m.triangles = {{0, 1, 2}, {0, 3, 1}};
    m.texture_coordinates = {{0, 0, 1, 0, 0, 1}, {0, 0, 1, 1, 1, .5f}};
    m.transform = {2, 0, 0, translation, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    return m;
}

void banner_textures() {
    BannerTextures textures;
    const auto define = [&](std::string_view fields) { textures.define(parse_settings("definition", fields)); };
    const auto select = [&](std::string_view fields) { return textures.lookup(parse_settings("placement", fields)); };

    define(R"(filename="zero";)");
    define("idx=99;");
    define(R"(idx=4; idx=+99; filename="old"; filename="last";)");
    expect(select("") == "zero", "Missing banner number did not select the default slot");
    expect(select("animated_mesh_texture_id=4;").empty(), "An unreserved slot fell back to zero");
    expect(select("animated_mesh_texture_id=1; animated_mesh_texture_id=99; Animated_Mesh_Texture_Id=0;") == "last",
           "The last exact banner assignment must select slot 99");
    expect(select("animated_mesh_texture_id=-1;").empty() && select("animated_mesh_texture_id=100;").empty(),
           "Out-of-range placements must leave the base texture unbound");

    rejects([&] { define(R"(idx=99; filename="other";)"); });
    expect(select("animated_mesh_texture_id=99;") == "last", "A duplicate overwrote the reserved texture");
    rejects([&] { define("idx=-1;"); });
    rejects([&] { define("idx=100;"); });
    rejects([&] { select("animated_mesh_texture_id=1.5;"); });
}

void banners() {
    const auto spec = parse_settings("spec", R"(
        object_name = "cloth"; sequence_name = "wave"; scale = 0.5; speed = 0.125;
    )");
    auto morph = parse_settings("morph", R"(
        settings { cloth { mesh { default_mesh_name = "base"; scale = {9,9,9}; }; }; };
        sequence { settings { name = "Wave"; }; };
        sequence {
            settings { name = "wave"; };
            frame { cloth { mesh_name = "a"; }; general { weight = 1; }; };
            frame { cloth { mesh_name = "b"; }; general { weight = 3; }; };
            frame { cloth { mesh_name = "c"; }; general { weight = 100; }; };
        };
    )");
    surrender::Database defaults{}, frames{};
    auto& base = defaults.meshes.emplace_back(frame("Base", -1000));
    frames.meshes = {frame("C", 20), frame("A", 0), frame("B", 4)};
    auto& second = frames.meshes.back();
    std::swap(second.positions[0], second.positions[1]);
    second.triangles = {{1, 0, 2}, {1, 3, 0}};
    const BannerSequence banner(spec, morph, defaults, frames);
    expect(banner.advance(.75f, 2) == 1 && banner.advance(1, 2) == .25f, "Strict paint wrap");
    expect(banner.advance(.75f, 2.00000001) == 1, "Paint cycles must round before the wrap comparison");
    expect(banner.advance(.75f, 2, 0x1.000002p0f) == 0x1p-25f, "Rounded the signed advance before wrapping");
    expect(banner.advance(.25f, 7, 2) == .25f && banner.advance(.125f, 2, -1) == .875f, "Paint cap and reverse");
    const float reverse = banner.advance(.125f, 20, -1);
    const float held = banner.advance(reverse, 20, 0);
    expect(reverse == -1.375f && held == -.375f && banner.advance(held, 0, -1) == .625f &&
           banner.advance(.625f, 20, 0) == .625f, "Signed paints must keep a deep reverse overshoot after one wrap");
    expect(banner.phase_at(0) == 0 && banner.phase_at(16) == 1 && banner.phase_at(21) == .625f,
           "Seek must not apply paint cap");
    expect(banner.indices == std::vector<std::uint32_t>{0, 1, 2, 0, 3, 4} &&
           banner.uv.size() == 5 && banner.uv[4] == glm::vec2(1, -.5f), "Default mesh UV seam");

    std::vector<glm::vec3> p(5), n(5);
    banner.sample(held, p, n);
    expect(p[0].x == -3, "A still-negative phase must extrapolate the first morph pair");
    const auto minimal = parse_settings("spec", R"(object_name = "cloth"; sequence_name = "wave";)");
    const BannerSequence implicit(minimal, morph, defaults, frames);
    implicit.sample(implicit.advance(0, 25), p, n);
    expect(p[0].x == .04f && p[2].z == .02f, "Omitted banner speed or scale changed the second key");
    for (const auto& [tick, x] : {std::pair{0, 0}, {1, 1}, {2, 2}, {21, 6}, {16, 10}}) {
        banner.sample(banner.phase_at(tick), p, n);
        expect(p[0].x == x && p[1].x == x + 1 && p[4] == p[1], "Frame selection and HX transform");
        expect(p[2].z == 1 && p[3].y == -2, "Resource axes and scale");
        expect(glm::length(n[0] - glm::normalize(glm::vec3(0, -1, 2))) < 1e-6f,
               "Normals must be area weighted");
        expect(n[1].y < -.999f && n[4].z > .999f, "UV seam must split normals");
    }
    expect(glm::length(banner.center - glm::vec3(-499.5f, -1, .5f)) < 1e-6f &&
           std::abs(banner.radius - std::sqrt(1.5f) * 1.00001f) < 1e-6f, "Default model visibility sphere");

    const auto cut = parse_settings("cut", R"(
        settings { cloth { mesh { default_mesh_name = "base"; }; }; };
        sequence {
            settings { name = "wave"; };
            frame { cloth { mesh_name = "a"; }; general { weight = 0; }; };
            frame { cloth { mesh_name = "b"; }; general { weight = 1; }; };
            frame { cloth { mesh_name = "c"; }; };
        };
    )");
    const BannerSequence instant(spec, cut, defaults, frames);
    instant.sample(0, p, n);
    expect(p[0].x == 2, "An instantaneous first key must select the following frame");

    const auto ordered = parse_settings("ordered", R"(
        settings { cloth { mesh { default_mesh_name = "base"; }; }; };
        sequence {
            settings { name = "other"; name = "wave"; };
            Frame { cloth { mesh_name = "missing"; }; };
            frame { cloth { mesh_name = "a"; }; };
            frame {
                general { weight = 9; };
                cloth { mesh_name = "unused"; };
                general { weight = 2; weight = 3; Weight = 12; };
                Cloth { mesh_name = "wrong"; };
                cloth { mesh_name = "b"; };
            };
            frame { cloth { mesh_name = "c"; }; };
        };
    )");
    const BannerSequence weighted(spec, ordered, defaults, frames);
    weighted.sample(.125f, p, n);
    expect(p[0].x == 1, "Missing weight must start a unit interval");
    weighted.sample(.625f, p, n);
    expect(p[0].x == 6, "Repeated segment assignments lost file order or exact spelling");

    const auto misplaced = parse_settings("misplaced", R"(
        settings { cloth { mesh { default_mesh_name = "base"; }; }; };
        sequence {
            frame { cloth { mesh_name = "a"; }; general { weight = 1; }; };
            settings { name = "wave"; };
            frame { cloth { mesh_name = "b"; }; };
        };
    )");
    rejects([&] { BannerSequence invalid(spec, misplaced, defaults, frames); });

    frames.meshes[1].positions[3][2] = 32;
    BannerSequence(spec, morph, defaults, frames).sample(0, p, n);
    expect(std::abs(n[0].z - .998046875f) < 1e-7f, "Normal refinement near a reciprocal-root bin edge");

    base.smoothing_masks = {1, 2};
    for (auto& key : frames.meshes) key.smoothing_masks = base.smoothing_masks;
    const BannerSequence split(spec, morph, defaults, frames);
    p.resize(6);
    n.resize(6);
    split.sample(0, p, n);
    expect(p[0] == p[3] && n[0].y < -.999f && n[3].z > .999f, "Disjoint masks must split normals at a shared UV");
    frames.meshes.back().positions.pop_back();
    rejects([&] { BannerSequence invalid(spec, morph, defaults, frames); });
    frames.meshes.back() = frame("B", 4);
    frames.meshes.back().smoothing_masks = base.smoothing_masks;
    morph.back().children.erase(morph.back().children.begin() + 2, morph.back().children.end());
    rejects([&] { BannerSequence invalid(spec, morph, defaults, frames); });
}
} // namespace

int main() {
    try {
        banner_textures();
        banners();
    }
    catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
