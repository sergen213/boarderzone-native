#include "material_tile.hpp"
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
constexpr unsigned tile_side = 16;
constexpr unsigned tile_area = tile_side * tile_side;
constexpr unsigned tag_size = 4;
constexpr unsigned max_palette_size = 16;
constexpr unsigned full_weight = 255;

enum TileTag : unsigned { empty, uniform, shared_pair, per_sample };

struct WeightSummary {
    unsigned first = 0;
    bool seen = false;
    bool varies = false;

    void observe(unsigned weight) {
        if (seen) varies |= first != weight;
        else {
            first = weight;
            seen = true;
        }
    }
};

unsigned active_layers(MaterialBlend sample) {
    if (sample.first == no_material_layer) return 0;
    return sample.second == no_material_layer ? 1 : 2;
}

MaterialBlend physical_slots(MaterialBlend sample) {
    if (sample.first == no_material_layer) sample.first = 0;
    if (sample.second == no_material_layer) sample.second = 0;
    return sample;
}

void swap_layers(MaterialBlend& sample) {
    std::swap(sample.first, sample.second);
    std::swap(sample.first_weight, sample.second_weight);
}

struct Alignment {
    unsigned first, second;

    void apply(MaterialBlend& sample, unsigned count) {
        if (first == 0) return;
        if (count < 2) {
            first = sample.first;
            second = no_material_layer;
        } else if (sample.second == first) {
            swap_layers(sample);
            first = sample.first;
            second = sample.second;
        } else if (sample.first == second) {
            swap_layers(sample);
            first = no_material_layer;
        } else {
            first = sample.first;
            second = sample.second;
        }
    }
};

std::string make_tile(TileTag tag) {
    std::string result(tag_size + material_tile_payload_sizes[tag], '\0');
    result[0] = static_cast<char>(tag);
    return result;
}

std::string pack_tile(const MaterialTile& samples, const MaterialTile* left, unsigned palette_size,
                      const MaterialPlane* counts) {
    if (!palette_size || palette_size > max_palette_size)
        throw std::runtime_error("Invalid material tile palette size");
    std::array<WeightSummary, max_palette_size> summaries{};
    for (unsigned i = 0; i < tile_area; ++i) {
        const auto sample = physical_slots(samples[i]);
        const auto count = counts ? (*counts)[i] : active_layers(samples[i]);
        if (sample.first >= palette_size || sample.second >= palette_size ||
            sample.first_weight > full_weight || sample.second_weight > full_weight || count > 2)
            throw std::runtime_error("Invalid material tile layer");
        // The original summary visits the physical slots, not a dense plane and
        // not just the active layers. Inactive entries can carry a prior ID at zero.
        summaries[sample.first].observe(sample.first_weight);
        if (sample.second != sample.first || (count == 2 && sample.first_weight && sample.second_weight))
            summaries[sample.second].observe(sample.second_weight);
    }
    unsigned ids = 0, first = 0, second = 0;
    for (unsigned id = 0; id < palette_size; ++id) {
        if (!summaries[id].first && !summaries[id].varies) continue;
        if (ids == 0) first = id;
        else if (ids == 1) second = id;
        ++ids;
    }
    if (ids == 0 || (ids == 1 && first == 0)) return make_tile(empty);
    if (ids == 1) {
        auto result = make_tile(uniform);
        result[4] = static_cast<char>(full_weight);
        result[6] = static_cast<char>(first);
        return result;
    }
    if (ids == 2 && left && left->front().first == second) std::swap(first, second);
    if (ids == 2 && !summaries[first].varies && !summaries[second].varies) {
        auto result = make_tile(uniform);
        result[4] = static_cast<char>(summaries[first].first);
        result[5] = static_cast<char>(summaries[second].first);
        result[6] = static_cast<char>(first);
        result[7] = static_cast<char>(second);
        return result;
    }

    const bool shared = ids == 2;
    auto result = make_tile(shared ? shared_pair : per_sample);
    if (shared) {
        result[4] = static_cast<char>(first);
        result[5] = static_cast<char>(second);
    }
    for (unsigned row = 0; row < tile_side; ++row) {
        const auto edge = left ? (*left)[row * tile_side + tile_side - 1] : MaterialBlend{};
        Alignment reference{edge.first, edge.second};
        for (unsigned col = 0; col < tile_side; ++col) {
            const unsigned i = row * tile_side + col;
            auto sample = physical_slots(samples[i]);
            const auto count = counts ? (*counts)[i] : active_layers(samples[i]);
            reference.apply(sample, count);
            if (shared) {
                const unsigned weight = count > 0 && sample.first == first ? sample.first_weight :
                                        count > 1 && sample.second == first ? sample.second_weight : 0;
                result[6 + i] = static_cast<char>(weight);
            } else {
                if (!sample.first_weight) {
                    swap_layers(sample);
                    sample.first_weight = full_weight;
                }
                result[4 + i] = static_cast<char>(sample.first_weight);
                result[4 + tile_area + i] = static_cast<char>(sample.first | (sample.second << 4));
            }
        }
    }
    return result;
}

} // namespace

std::string pack_material_tile(const MaterialTile& samples, const MaterialTile* left, unsigned palette_size) {
    return pack_tile(samples, left, palette_size, nullptr);
}

std::string pack_material_tile(const MaterialTile& samples, const MaterialTile* left, unsigned palette_size,
                               const MaterialPlane& layer_counts) {
    return pack_tile(samples, left, palette_size, &layer_counts);
}

MaterialTile decode_material_tile(std::string_view encoded) {
    if (encoded.size() < tag_size) throw std::runtime_error("Truncated material tile tag");
    const auto* data = reinterpret_cast<const unsigned char*>(encoded.data());
    const unsigned tag = data[0];
    if (tag >= material_tile_payload_sizes.size() || data[1] || data[2] || data[3])
        throw std::runtime_error("Unknown material tile tag");
    if (encoded.size() != tag_size + material_tile_payload_sizes[tag])
        throw std::runtime_error("Invalid material tile length");
    MaterialTile samples;
    if (tag <= uniform) samples.fill(decode_material_tile_sample(tag, data + tag_size, 0));
    else {
        for (unsigned i = 0; i < tile_area; ++i)
            samples[i] = decode_material_tile_sample(tag, data + tag_size, i);
    }
    return samples;
}
} // namespace boarder
