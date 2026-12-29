#include "surface.hpp"
#include "material_tile.hpp"
#include "material_mips.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <glm/geometric.hpp>
#include <spanstream>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
struct SplineAxis {
    std::array<unsigned, 4> indices;
    std::array<double, 4> weights, derivatives{};
};

SplineAxis spline_axis(double position, unsigned count, bool with_normal) {
    if (!std::isfinite(position)) throw std::runtime_error("Non-finite surface coordinate");
    const auto clamped = std::clamp(position, 0.0, double(count) + 1);
    const auto cell = static_cast<int>(clamped);
    const double fraction = clamped - cell;
    const double square = fraction * fraction;
    const double cube = square * fraction;
    const double remaining = 1 - fraction;
    SplineAxis axis;
    for (int tap = 0; tap < 4; ++tap)
        axis.indices[tap] = std::clamp(cell + tap - 2, 0, int(count) - 1);
    axis.weights = {remaining * remaining * remaining / 6, 2.0 / 3 - square + cube / 2,
                    1.0 / 6 + (fraction + square - cube) / 2, cube / 6};
    if (with_normal) {
        // G 100ca768 and 100ca990: derivatives with respect to the cell fraction.
        axis.derivatives = {-remaining * remaining / 2, 1.5 * square - 2 * fraction,
                            0.5 + fraction - 1.5 * square, square / 2};
    }
    return axis;
}

template<bool WithNormal>
auto sample_spline(const HeightField& grid, double world_x, double world_z) {
    const auto horizontal = spline_axis(world_x / grid.spacing, grid.columns, WithNormal);
    const auto downhill = spline_axis(world_z / grid.spacing, grid.rows, WithNormal);
    double height = 0, dx = 0, dz = 0;
    for (unsigned row = 0; row < 4; ++row) {
        const auto offset = downhill.indices[row] * grid.columns;
        double across = 0, slope = 0;
        for (unsigned column = 0; column < 4; ++column) {
            const double y = grid.heights[offset + horizontal.indices[column]];
            across += horizontal.weights[column] * y;
            if constexpr (WithNormal) slope += horizontal.derivatives[column] * y;
        }
        height += downhill.weights[row] * across;
        if constexpr (WithNormal) {
            dx += downhill.weights[row] * slope;
            dz += downhill.derivatives[row] * across;
        }
    }
    if constexpr (WithNormal) {
        // G 100cb640 uses (dy/dx, -1, dy/dz). Our controls already include spacing.
        return SurfacePoint{height, glm::normalize(glm::dvec3(dx, -grid.spacing, dz))};
    } else {
        return height;
    }
}

} // namespace

double surface_height(const HeightField& grid, double world_x, double world_z) {
    return sample_spline<false>(grid, world_x, world_z);
}

SurfacePoint surface_point(const HeightField& grid, double world_x, double world_z) {
    return sample_spline<true>(grid, world_x, world_z);
}

namespace {

MaterialSummary read_tiles(std::istream& input, auto&& visit) {
    auto word = [&]() {
        std::uint32_t value;
        if (!input.read(reinterpret_cast<char*>(&value), 4)) throw std::runtime_error("Short material map");
        if constexpr (std::endian::native == std::endian::big) value = std::byteswap(value);
        return value;
    };
    MaterialSummary result{word(), word()};
    const auto tiles = std::uint64_t(result.columns) * result.rows;
    if (tiles == 0 || tiles > 1024 * 1024) throw std::runtime_error("Invalid material map dimensions");
    const auto center = result.rows / 2 * result.columns + result.columns / 2;
    std::array<unsigned char, 512> payload;
    for (unsigned tile = 0; tile < tiles; ++tile) {
        const auto tag = word();
        if (tag >= material_tile_payload_sizes.size()) throw std::runtime_error("Unknown material map tile");
        ++result.tile_counts[tag];
        if (!input.read(reinterpret_cast<char*>(payload.data()), material_tile_payload_sizes[tag]))
            throw std::runtime_error("Truncated material map tile");
        visit(result, tile, tag, payload.data());
        if (tile == center) {
            const auto sample = (result.rows % 2) * 128 + (result.columns % 2) * 8;
            result.center = decode_material_tile_sample(tag, payload.data(), sample);
        }
    }
    if (input.peek() != EOF || input.bad()) throw std::runtime_error("Invalid material map end");
    return result;
}
} // namespace

MaterialSummary inspect_material_map(const fs::path& file) {
    std::ifstream input(file, std::ios::binary);
    return read_tiles(input, [](const MaterialSummary&, unsigned, unsigned, const unsigned char*) {});
}

MaterialTiles::MaterialTiles(const fs::path& file, unsigned palette_size) {
    const auto size = fs::file_size(file);
    if (size > 8 + max_material_tiles * (4 + material_tile_payload_sizes.back()))
        throw std::runtime_error("Material map too large to edit");
    bytes_.resize(size);
    std::ifstream source(file, std::ios::binary);
    if (!source.read(bytes_.data(), size) || source.peek() != EOF || source.bad())
        throw std::runtime_error("Cannot read material map: " + file.string());
    decode(palette_size);
}

MaterialTiles MaterialTiles::from_bytes(std::string bytes, unsigned palette_size) {
    MaterialTiles result;
    result.bytes_ = std::move(bytes);
    result.decode(palette_size);
    return result;
}

std::string MaterialTiles::bytes() && {
    return std::move(bytes_);
}

void MaterialTiles::decode(unsigned palette_size) {
    std::ispanstream input{std::string_view(bytes_)};
    std::uint32_t offset = 8;
    const auto map = read_tiles(input, [&](const MaterialSummary& header, unsigned tile, unsigned tag,
                                           const unsigned char* bytes) {
        if (!tile) {
            const auto count = header.columns * header.rows;
            if (count > max_material_tiles) throw std::runtime_error("Material map too large to edit");
            offsets_.reserve(count);
        }
        offsets_.push_back(offset);
        offset += 4 + material_tile_payload_sizes[tag];
        // Both IDs feed the surface code, even with zero weight. Only tag 3
        // can vary the pair within a tile.
        for (unsigned i = 0; i < (tag == 3 ? 256u : 1u); ++i) {
            const auto blend = decode_material_tile_sample(tag, bytes, i);
            if (blend.first >= palette_size || blend.second >= palette_size)
                throw std::runtime_error("Material map references an unknown palette entry");
        }
    });
    columns_ = map.columns * 16;
    rows_ = map.rows * 16;
}

std::string_view MaterialTiles::tile(unsigned number) const {
    const auto start = offsets_.at(number);
    const auto tag = static_cast<unsigned char>(bytes_[start]);
    return std::string_view(bytes_).substr(start, 4 + material_tile_payload_sizes[tag]);
}

MaterialBlend MaterialTiles::sample(unsigned index) const {
    const auto* data = reinterpret_cast<const unsigned char*>(bytes_.data() + offsets_.at(index / 256));
    return decode_material_tile_sample(data[0], data + 4, index % 256);
}

MaterialMap::MaterialMap(const fs::path& file) {
    std::ifstream input(file, std::ios::binary);
    decode(input);
}

MaterialMap::MaterialMap(const MaterialTiles& tiles) {
    std::ispanstream input{std::string_view(tiles.bytes())};
    decode(input);
}

MaterialMap MaterialMap::from_masks(const MaterialTiles& base, unsigned palette_size) {
    MaterialMap map(base);
    map.generated_.emplace(build_material_mips(base, palette_size));
    return map;
}

const MaterialTiles* MaterialMap::generated_level(unsigned level) const {
    return generated_ ? &generated_->at(level - 1) : nullptr;
}

void MaterialMap::decode(std::istream& input) {
    read_tiles(input, [&](const MaterialSummary& map, unsigned tile, unsigned tag, const unsigned char* bytes) {
        if (!tile) {
            const auto count = map.columns * map.rows * 256;
            if (count > max_material_tiles * 256) throw std::runtime_error("Material map too large to render");
            columns_ = map.columns * 16;
            rows_ = map.rows * 16;
            samples_.resize(count);
        }
        const unsigned x = tile % map.columns * 16, z = tile / map.columns * 16;
        for (unsigned k = 0; k < 256; ++k) {
            const auto blend = decode_material_tile_sample(tag, bytes, k);
            samples_[(z + k / 16) * columns_ + x + k % 16] = {
                std::uint8_t(blend.first), std::uint8_t(blend.second),
                std::uint8_t(blend.first_weight), std::uint8_t(blend.second_weight)};
        }
    });
}

MaterialBlend MaterialMap::sample(unsigned column, unsigned row) const {
    if (column >= columns_ || row >= rows_) throw std::out_of_range("Material sample outside map");
    const auto& pixel = samples_[row * columns_ + column];
    return {pixel[0], pixel[1], pixel[2], pixel[3]};
}
} // namespace boarder
