#include "fence_layout.hpp"
#include "installation.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void check(bool condition, const char* reason) {
    if (!condition) throw std::logic_error(reason);
}

void translated_knots() {
    HeightField terrain{32, 32, 1, std::vector<float>(32 * 32)};
    for (unsigned z = 8; z < 24; ++z)
        for (unsigned x = 6; x < 24; ++x) terrain.heights[z * 32 + x] = 7;

    const glm::vec3 shift{4, 0, 12};
    const auto empty = parse_settings("fence", "control_points={};");
    check(!FenceLayout({}, terrain, shift).more() && !FenceLayout(empty, terrain, shift).more(),
          "An absent or empty knot list must not generate a panel");

    const auto straight = parse_settings("fence", R"(
        control_points={{0,0,0},{6,0,0},{12,0,0},{18,0,0}};
        location_offset={2,3,-9};
    )");
    const auto bend = parse_settings("fence", R"(
        control_points={{0,0,0},{6,0,0},{10,0,4},{10,0,10},{10,0,16}};
        location_offset={2,3,-9};
    )");
    for (bool rigid : {false, true}) {
        for (bool curved : {false, true}) {
            FenceLayout layout(curved ? bend : straight, terrain, shift);
            std::uint32_t random = 1;
            check(layout.more() && layout.place({0, 1, 0, rigid}, random), "Translated panel did not advance");
            // Only the translated curve lies on the raised patch. The panel
            // offset moves the finished mesh back off the patch.
            const auto anchor = layout.transform({0, 0, 0});
            check(std::abs(anchor.x - (curved ? 35.f / 3 : 12.f)) < .00001f &&
                  std::abs(anchor.z - (curved ? 11.f / 3 : 3.f)) < .00001f &&
                  std::abs(anchor.y - 10) < .00001f,
                  "Global fence translation and local panel offset were applied at the same stage");
            const auto edge = layout.transform({0, 1, 1});
            check((curved ? edge.x < anchor.x - .3f : edge.x == anchor.x) &&
                  edge.z > anchor.z + .8f && std::abs(edge.y - 11) < .00001f,
                  "Fence depth lost the translated curve normal or sampled the wrong terrain");
        }
    }
}

bool rejects_fence_definition(FenceCatalog& catalog, const Settings& definition) {
    try {
        catalog.add(definition);
    } catch (const std::runtime_error&) {
        return true;
    }
    return false;
}

void fence_registration() {
    const auto default_model = parse_settings("mesh", R"(trimesh_file="panel"; material_file="wood";)");
    const auto duplicate = parse_settings("mesh", R"(
        idx=0; trimesh_file="replacement"; material_file="stone"; disable_melt=1; spline_length_offset=-.5;
    )");
    const auto below_range = parse_settings("mesh", R"(idx=-1; trimesh_file="panel"; material_file="wood";)");
    const auto above_range = parse_settings("mesh", R"(idx=256; trimesh_file="panel"; material_file="wood";)");
    const auto last_model = parse_settings("mesh", R"(
        idx=255; trimesh_file="panel"; material_file="wood"; disable_melt=1; spline_length_offset=-.5;
    )");
    FenceCatalog catalog;
    catalog.add(default_model);
    check(rejects_fence_definition(catalog, duplicate), "A repeated ID was accepted before the first placement");
    check(rejects_fence_definition(catalog, below_range) && rejects_fence_definition(catalog, above_range),
          "Registration must reject IDs outside the slot range rather than wrap like placement");
    catalog.add(last_model);

    const glm::vec3 visual[]{{0, 0, 0}, {1, 1, 0}};
    const auto first = catalog.resolve(0);
    check(first == 0 && rejects_fence_definition(catalog, duplicate), "Loading a panel allowed its ID to be reused");
    const auto defaults = fence_panel(catalog.model(*first), visual);
    check(!defaults.rigid && defaults.spacing == 0, "The repeated definition changed the model's placement");
    const auto last = catalog.resolve(255);
    check(last == 255, "The last fence slot could not be placed");
    const auto placed = fence_panel(catalog.model(*last), visual);
    check(placed.rigid && placed.spacing == -.5f, "The last slot lost its deformation flag or signed spacing");
}

void empty_fence_resources() {
    const auto no_mesh = parse_settings("mesh", R"(idx=7; trimesh_file=""; material_file="wood";)");
    const auto no_material = parse_settings("mesh", R"(idx=8; trimesh_file="panel"; material_file="";)");
    const auto mesh = parse_settings("mesh", R"(idx=7; trimesh_file="panel"; material_file="wood";)");
    const auto material = parse_settings("mesh", R"(idx=8; trimesh_file="panel"; material_file="wood";)");
    FenceCatalog catalog;
    catalog.add(no_mesh);
    catalog.add(no_material);
    check(!catalog.resolve(7) && !catalog.resolve(8), "Empty resource names were treated as loadable panels");
    check(rejects_fence_definition(catalog, material), "A named triangle mesh did not reserve its ID");
    catalog.add(mesh);
    check(catalog.resolve(7) == 7 && catalog.resolve(8) == 7,
          "A blank triangle name reserved its ID or an unavailable panel bypassed loaded fallback");
}

void panel_extent() {
    const HeightField flat{32, 32, 1, std::vector<float>(32 * 32)};
    const auto placement = parse_settings("fence", R"(
        control_points={{0,0,0},{6,0,0},{12,0,0},{18,0,0}};
        width=2;
    )");
    const glm::vec3 visual[]{{.5f, 2, 0}, {-1, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    const auto panel = fence_panel(parse_settings("mesh", "spline_length_offset=-.5;"), visual);
    FenceLayout layout(placement, flat, glm::vec3(0));
    std::uint32_t random = 1;
    check(layout.place(panel, random), "First overlapping panel did not advance");
    // Four world units take 134 steps of .03. Protruding space vertices
    // extrapolate beyond the visual extent; they do not change that span.
    const auto edge = layout.transform({1.5f, 0, 0});
    check(std::abs(edge.x - 11.025f) < .0001f, "Space edge was clipped to the visual span");
    const auto first_pose = layout.pose();
    check(layout.place(panel, random), "Second overlapping panel did not advance");
    check(layout.transform({1.5f, 0, 0}, first_pose) == edge,
          "Replaying a saved panel changed after placing its successor");
    // The scaled negative gap walks 34 steps back from the right edge.
    check(std::abs(layout.transform(visual[1]).x - 9.f) < .0001f,
          "Fence placement did not walk the scaled gap separately from the visual width");
}

void border_height() {
    HeightField terrain{32, 32, 1, std::vector<float>(32 * 32)};
    for (unsigned i = 0; i < 32; ++i) {
        terrain.heights[31 * 32 + i] = 12;
        terrain.heights[i * 32 + 31] = 12;
    }
    const auto along_x = parse_settings("fence", R"(
        control_points={{0,0,0},{6,0,0},{12,0,0},{18,0,0}};
        location_offset={0,1,8}; height=2;
    )");
    const auto along_z = parse_settings("fence", R"(
        control_points={{0,0,0},{0,0,6},{0,0,12},{0,0,18}};
        location_offset={8,1,0}; height=2;
    )");
    for (bool rigid : {false, true}) {
        for (bool horizontal : {false, true}) {
            FenceLayout layout(horizontal ? along_x : along_z, terrain, glm::vec3(0));
            std::uint32_t random = 1;
            check(layout.place({0, 1, 0, rigid}, random), "Border panel did not advance");
            // At coordinate zero the two negative taps carry 5/6 of the
            // weight. Apply the world offset only after sampling the terrain.
            const auto edge = layout.transform({0, 1, 0});
            check(std::abs(edge.y - 13) < .00001f, "Fence lost the far-edge contribution before offset");
            const glm::vec3 local{1, 1, horizontal ? 3.f : -3.f};
            const auto inner = layout.transform(local);
            check(std::abs(inner.y - (rigid ? 13 : 3)) < .00001f,
                  "Only rigid panels should reuse the center height across their depth");
            const auto attachment = layout.attachment_position(local);
            check(attachment && attachment->x == inner.x && attachment->z == inner.z &&
                      std::abs(attachment->y - 3) < .00001f,
                  "A fence lamp must sample below its own position, even on a rigid panel");
        }
    }
}

void panel_elevation_rounding() {
    const HeightField flat{32, 32, 1, std::vector<float>(32 * 32, 1)};
    const auto placement = parse_settings("fence", R"(
        control_points={{0,0,0},{6,0,0},{12,0,0},{18,0,0}};
    )");
    for (bool rigid : {false, true}) {
        FenceLayout layout(placement, flat, glm::vec3(0));
        std::uint32_t random = 1;
        check(layout.place({0, 1, 0, rigid}, random), "Flat panel did not advance");
        // At z=0 the three nonzero float weights sum to 1 + 2^-25.
        // G 1001f9b0 stores the rigid height first; 1001fae0 adds the
        // vertex height before rounding, so the melted panel keeps the tail.
        check(layout.transform({0, -1, 0}).y == (rigid ? 0.f : 0x1p-25f),
              "Rigid and melted fence vertices rounded their elevation at the same stage");
    }
}

void panel_depth_rounding() {
    const HeightField flat{32, 32, 1, std::vector<float>(32 * 32)};
    const auto unit_depth = parse_settings("fence", R"(
        control_points={{0,0,-1},{6,0,-1},{12,0,-1},{18,0,-1}};
    )");
    const auto scaled_depth = parse_settings("fence", R"(
        control_points={{0,0,-1},{6,0,-1},{12,0,-1},{18,0,-1}};
        depth=1.00000011920928955078125;
    )");
    for (bool rigid : {false, true}) {
        FenceLayout unit(unit_depth, flat, glm::vec3(0));
        FenceLayout scaled(scaled_depth, flat, glm::vec3(0));
        std::uint32_t random = 1;
        check(unit.place({0, 1, 0, rigid}, random) && scaled.place({0, 1, 0, rigid}, random),
              "Depth test panels did not advance");
        // (1 - 2^-23) * (1 + 2^-23) rounds to 1 before displacing the
        // spline; cancellation at z=-1 exposes the lost product bit.
        const glm::vec3 reference{0, 0, 1}, narrowed{0, 0, 1 - 0x1p-23f};
        check(scaled.transform(narrowed).z == unit.transform(reference).z,
              "Fence vertices did not round scaled depth before lateral displacement");
        check(scaled.attachment_position(narrowed)->z == unit.attachment_position(reference)->z,
              "Fence attachments did not round scaled depth before lateral displacement");
    }
}

void group_rounding() {
    FenceGroupBounds group;
    const SceneryBounds visual{{120, 0, 0}, {128, 0, 0}};
    const SceneryBounds space{{1 - 0x1p-19f, 0, 0}, {21, 0, 0}};
    // G 1001f380 / 1001ae3e: the low endpoint rounds to -63.5 in
    // panel space, then back to 1 in the group. Its raw radius exceeds ten.
    const auto center = group.append(visual, space, 1);
    check(center.x == 64.5f && group.bounds.low.x == 1 && !group.full(),
          "A space vertex skipped its panel-local round trip before grouping");

    // G 1001b2aa..1001b2d4: the rounded midpoint, not half the extent,
    // is subtracted from the high corner. Move the same width by one ULP.
    constexpr float step = 0x1p-16f;
    for (int shift : {0, 1}) {
        group = {};
        const SceneryBounds box{{128 + shift * step, 0, 0}, {148 + (shift + 1) * step, 0, 0}};
        group.append(box, box, 1);
        check(group.full() == (shift == 0), "Fence split ignored high-corner midpoint rounding");
    }
}

void random_dimensions() {
    const HeightField flat{32, 32, 1, std::vector<float>(32 * 32)};
    const auto placement = parse_settings("fence", R"(
        control_points={{0,0,0},{6,0,0},{12,0,0},{18,0,0}};
        width=8; height=4; depth=3;
        width_random_multiplier=8; height_random_multiplier=4; depth_random_multiplier=2;
    )");
    FenceLayout layout(placement, flat, glm::vec3(0));
    std::uint32_t random = 1;
    check(layout.place({0, 1, 0, false}, random), "Random panel did not advance");
    const auto end = layout.transform({1, 1, 1});
    // Draws 41, 18467, 6334. The first width passes its target on the
    // 134th spline step (0.03 world units per step on this straight line).
    check(std::abs(end.x - 10.02f) < .0001f && end.y == 2 + 18467.f / 16384 &&
          std::abs(end.z - (2 + 6334.f / 32768)) < .001f,
          "Panel dimensions must consume width, height and depth draws in that order");
}
} // namespace

int main() try {
    translated_knots();
    fence_registration();
    empty_fence_resources();
    panel_extent();
    border_height();
    panel_elevation_rounding();
    panel_depth_rounding();
    group_rounding();
    random_dimensions();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
