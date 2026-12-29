#include "material_blend.hpp"
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

MaterialTile tile_of(MaterialBlend sample) {
    MaterialTile tile;
    tile.fill(sample);
    return tile;
}

MaterialPlane plane_of(std::uint8_t weight) {
    MaterialPlane plane;
    plane.fill(weight);
    return plane;
}

void expect(bool ok, const char* message) {
    if (!ok) throw std::logic_error(message);
}

unsigned weight_of(MaterialBlend sample, unsigned id) {
    return (sample.first == id ? sample.first_weight : 0) +
           (sample.second == id ? sample.second_weight : 0);
}

void initialization_and_sole_layer() {
    constexpr unsigned palette_size = 4;
    auto weights = plane_of(0);
    weights.back() = 200;
    const auto initialized = decode_material_tile(blend_material_tile(nullptr, nullptr, palette_size, 1, weights));
    for (auto sample : initialized)
        expect(weight_of(sample, 1) == 255, "Null tile followed the incoming plane instead of starting solid");

    const auto unchanged = decode_material_tile(blend_material_tile(&initialized, nullptr, palette_size, 1, weights));
    for (auto sample : unchanged)
        expect(weight_of(sample, 1) == 255, "An edit weakened the sole existing material");

    const auto added = decode_material_tile(blend_material_tile(&initialized, nullptr, palette_size, 2, plane_of(64)));
    for (auto sample : added)
        expect(weight_of(sample, 1) == 191 && weight_of(sample, 2) == 64,
               "Absent material did not replace the other material's complement");
}

void independent_weights_and_ties() {
    constexpr unsigned palette_size = 4;
    const auto input = tile_of({1, 2, 100, 100});
    auto edit = [&](std::uint8_t weight) {
        return decode_material_tile(blend_material_tile(&input, nullptr, palette_size, 3, plane_of(weight))).front();
    };
    const auto skipped = edit(0);
    expect(weight_of(skipped, 1) == 100 && weight_of(skipped, 2) == 100,
           "Absent zero edit normalized independent weights");
    const auto tied = edit(100);
    expect(weight_of(tied, 1) == 127 && weight_of(tied, 2) == 128 && weight_of(tied, 3) == 0,
           "An appended tie displaced an earlier contribution");
    const auto strongest = edit(155);
    expect(weight_of(strongest, 1) == 0 && weight_of(strongest, 2) == 100 && weight_of(strongest, 3) == 155,
           "Strongest selection preserved the wrong member of a displaced tie");

    // Scaling with 255 / 105 before multiplying by 77 truncates to 186.
    // Both an integer ratio and calculating 77 / 105 first instead give 187.
    const auto fractional = tile_of({1, 2, 77, 28});
    const auto discarded = decode_material_tile(
        blend_material_tile(&fractional, nullptr, palette_size, 3, plane_of(1))).front();
    expect(weight_of(discarded, 1) == 186 && weight_of(discarded, 2) == 69 && weight_of(discarded, 3) == 0,
           "Losing the edited material changed the order or precision of proportional normalization");

    const auto erased = decode_material_tile(blend_material_tile(&input, nullptr, palette_size, 1, plane_of(0)));
    for (auto sample : erased)
        expect(weight_of(sample, 2) == 255 && weight_of(sample, 1) == 0, "Zero edit did not promote the survivor");
}

void discarded_channel_still_marks_variation() {
    constexpr unsigned palette_size = 4;
    const auto base = tile_of({1, 0, 255, 0});
    MaterialPlane weight{};
    weight.front() = 255;
    const auto blended = decode_material_tile(blend_material_tile(&base, nullptr, palette_size, 2, weight));
    expect(weight_of(blended.front(), 2) == 255 && weight_of(blended.front(), 1) == 0 &&
           weight_of(blended[1], 1) == 255 && weight_of(blended[1], 2) == 0,
           "Discarded physical layer did not mark variation and the isolated full-weight edit spread");
}

void duplicate_contributions() {
    constexpr unsigned palette_size = 4;
    auto input = tile_of({1, 1, 200, 100});
    input.back() = {2, 2, 20, 40};
    const auto blended = decode_material_tile(blend_material_tile(&input, nullptr, palette_size, 3, plane_of(0)));
    // Both materials are invariant summaries: the packed constant pair exposes the
    // exact gathered bytes, including the saturated sum and unsaturated control.
    expect(weight_of(blended.front(), 1) == 255 && weight_of(blended.front(), 2) == 60,
           "Duplicate IDs did not sum and saturate before packing a no-op edit");
    const auto sole = tile_of({1, 1, 200, 100});
    const auto edited = decode_material_tile(blend_material_tile(&sole, nullptr, palette_size, 1, plane_of(10)));
    expect(weight_of(edited.front(), 1) == 255, "Duplicate IDs were treated as two independently editable layers");
}

void overlap_and_edges() {
    constexpr unsigned palette_size = 4;
    const auto base = tile_of({1, 0, 255, 0});
    MaterialPlane left_weights{};
    left_weights[15] = 32;
    left_weights[16] = 45;
    const auto left_bytes = blend_material_tile(&base, nullptr, palette_size, 2, left_weights);
    const auto left = decode_material_tile(left_bytes);
    expect(weight_of(left[15], 2) == 32 && weight_of(left[16], 2) == 45,
           "Mask weights crossed a tile-local row boundary");

    MaterialPlane right_weights{};
    right_weights.front() = 64;
    right_weights.back() = 200;
    const auto right = decode_material_tile(blend_material_tile(&base, &left, palette_size, 2, right_weights));
    MaterialPlane overlap{};
    overlap.front() = 160;
    overlap.back() = 128;
    const auto mixed = decode_material_tile(blend_material_tile(&right, &left, palette_size, 3, overlap));
    expect(weight_of(mixed.front(), 1) == 95 && weight_of(mixed.front(), 3) == 160 && weight_of(mixed.front(), 2) == 0,
           "Overlap at the left tile edge selected the wrong surviving material");
    expect(weight_of(mixed.back(), 2) == 127 && weight_of(mixed.back(), 3) == 128 && weight_of(mixed.back(), 1) == 0,
           "Overlap at the far corner clipped or lost a previous mask");
    for (unsigned i = 1; i + 1 < mixed.size(); ++i)
        expect(weight_of(mixed[i], 1) == 255, "Sparse overlap modified an unpainted sample");
    expect(weight_of(left[15], 2) == 32 && weight_of(right.front(), 2) == 64,
           "Repacking modified an input or its left neighbor");

    const auto preferred_left = tile_of({2, 0, 255, 0});
    const auto oriented = decode_material_tile(blend_material_tile(&base, &preferred_left, palette_size, 2, plane_of(64)));
    expect(oriented.front().first == 2 && oriented.front().first_weight == 64,
           "Blend did not pass left-neighbor orientation into packing");
}
} // namespace

int main() try {
    initialization_and_sole_layer();
    independent_weights_and_ties();
    discarded_channel_still_marks_variation();
    duplicate_contributions();
    overlap_and_edges();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
