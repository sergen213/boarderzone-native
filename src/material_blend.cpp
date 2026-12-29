#include "material_blend.hpp"
#include <algorithm>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
constexpr unsigned full_weight = 255;

struct Contribution {
    unsigned id, weight;
};

struct RebuiltSample {
    MaterialBlend blend;
    std::uint8_t count;
};

RebuiltSample replace_weight(MaterialBlend input, unsigned id, unsigned weight) {
    std::array<Contribution, 3> channels{};
    unsigned count = 0;
    if (input.first_weight != 0)
        channels[count++] = {input.first, input.first_weight};
    if (input.second_weight != 0) {
        if (count != 0 && input.first == input.second)
            channels[0].weight = std::min(full_weight, input.first_weight + input.second_weight);
        else
            channels[count++] = {input.second, input.second_weight};
    }

    unsigned selected = 0;
    while (selected < count && channels[selected].id != id) ++selected;
    const bool absent = selected == count;
    if (absent ? weight != 0 : count != 1) {
        count += absent;
        channels[selected] = {id, weight};
        if (count == 1) {
            channels[0].weight = full_weight;
        } else {
            // 100c15c0: selection swaps can displace an earlier tied channel.
            for (unsigned slot = 0; slot < 2; ++slot) {
                unsigned strongest = slot;
                for (unsigned candidate = slot + 1; candidate < count; ++candidate)
                    if (channels[candidate].weight > channels[strongest].weight) strongest = candidate;
                if (strongest != slot) std::swap(channels[slot], channels[strongest]);
            }

            auto& first = channels[0];
            auto& second = channels[1];
            if (first.id == id) {
                second.weight = full_weight - first.weight;
            } else if (second.id == id) {
                first.weight = full_weight - second.weight;
            } else {
                // 100c1552 divides 255 by the sum before multiplying by the leading weight.
                const double scale = double(full_weight) / (first.weight + second.weight);
                first.weight = static_cast<unsigned>(scale * first.weight);
                second.weight = full_weight - first.weight;
            }
            if (first.weight == 0) std::swap(first, second);
            count = second.weight != 0 ? 2 : 1;
        }
    }

    // The packer's summary observes both physical slots, even if one was pruned.
    return {{channels[0].id, channels[1].id, channels[0].weight, channels[1].weight},
            static_cast<std::uint8_t>(count)};
}
} // namespace

std::string blend_material_tile(const MaterialTile* current, const MaterialTile* left,
                                unsigned palette_size, unsigned id, const MaterialPlane& weights) {
    if (id >= palette_size) throw std::runtime_error("Invalid material layer for tile blend");
    MaterialTile output;
    if (!current) {
        output.fill({id, no_material_layer, full_weight, 0});
        return pack_material_tile(output, nullptr, palette_size);
    }
    MaterialPlane layer_counts;
    for (std::size_t sample = 0; sample < output.size(); ++sample) {
        const auto [blend, count] = replace_weight((*current)[sample], id, weights[sample]);
        output[sample] = blend;
        layer_counts[sample] = count;
    }
    return pack_material_tile(output, left, palette_size, layer_counts);
}
} // namespace boarder
