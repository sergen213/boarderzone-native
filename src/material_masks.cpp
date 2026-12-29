#include "material_masks.hpp"

#include "material_blend.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
constexpr unsigned tile_side = 16;
constexpr unsigned max_mask_pixels = 16 * 1024 * 1024;

struct MaskImage {
    unsigned width, height;
    std::vector<std::uint8_t> pixels;

    MaterialPlane exact_tile(unsigned x, unsigned z) const {
        MaterialPlane result;
        for (unsigned row = 0; row < tile_side; ++row)
            std::copy_n(pixels.data() + (z + row) * width + x, tile_side, result.data() + row * tile_side);
        return result;
    }
};

MaskImage read_mask(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    const auto fail = [&](const char* why) {
        throw std::runtime_error("Invalid material mask " + path.string() + ": " + why);
    };
    const auto read = [&](auto* bytes, unsigned size) {
        if (!input.read(reinterpret_cast<char*>(bytes), size)) fail("truncated TGA");
    };
    if (!input) fail("cannot open TGA");
    std::array<std::uint8_t, 18> header;
    read(header.data(), header.size());
    const bool rle = header[2] == 10;
    const unsigned bits = header[16], stride = bits / 8;
    if (header[1] || (header[2] != 2 && !rle) || !stride || stride > 4 || bits % 8)
        fail("expected a byte-aligned type 2 or 10 TGA without a color map");
    const unsigned width = header[12] | (header[13] << 8), height = header[14] | (header[15] << 8);
    const auto pixel_count = std::uint64_t{width} * height;
    if (!pixel_count || pixel_count > max_mask_pixels) fail("invalid TGA dimensions");
    if (input.ignore(header[0]).gcount() != header[0]) fail("truncated TGA image ID");
    MaskImage image{width, height, std::vector<std::uint8_t>(pixel_count)};
    std::array<std::uint8_t, 128 * 4> packet;
    unsigned remaining = 0;
    bool repeat = false;
    // US 101205c0 / EU 10120520: packets span stored rows; the sampler flips
    // those rows even when the descriptor says top-origin, and keeps byte zero.
    for (unsigned row = 0; row < height; ++row) {
        auto* out = image.pixels.data() + (height - 1 - row) * width;
        for (unsigned x = 0; x < width;) {
            if (!rle) {
                remaining = std::min(128u, width - x);
            } else if (!remaining) {
                std::uint8_t code;
                read(&code, 1);
                remaining = (code & 127u) + 1;
                if (remaining > pixel_count - (row * width + x)) fail("TGA packet exceeds image dimensions");
                repeat = (code & 128u) != 0;
                if (repeat) read(packet.data(), stride);
            }
            const unsigned length = std::min(remaining, width - x);
            if (repeat) {
                std::fill_n(out + x, length, packet[0]);
            } else {
                read(packet.data(), length * stride);
                for (unsigned i = 0; i < length; ++i) out[x + i] = packet[i * stride];
            }
            x += length;
            remaining -= length;
        }
    }
    return image;
}

// The importer recomputes each tile's start with one 16-sample advance, but
// advances one float step at a time within that tile (100c6700 / 100c68b0).
template<class Coordinate> auto sample_axis(unsigned size, float extent, Coordinate coordinate) {
    std::vector<decltype(coordinate(float{}, float{}))> axis;
    axis.reserve(size);
    const float step = extent / size;
    float tile_start = 0;
    for (unsigned tile = 0; tile < size; tile += tile_side) {
        float position = tile_start;
        for (unsigned i = 0; i < tile_side; ++i) {
            const float next = position + step;
            axis.push_back(coordinate(position, next));
            position = next;
        }
        tile_start += tile_side * step;
    }
    return axis;
}

struct Interpolation {
    unsigned low, high;
    float fraction;
};

std::vector<Interpolation> interpolation_axis(unsigned size, float extent, unsigned source, bool round_position) {
    const float inverse = 1.f / extent;
    return sample_axis(size, extent, [&](float position, float) {
        // 10121130 rounds normalized input on both axes, but only scaled Z.
        const float unit = position * inverse;
        const auto scaled = round_position ? double(unit * source) : double(unit) * source;
        const unsigned low = std::min(static_cast<unsigned>(scaled), source - 1);
        if (low == source - 1) return Interpolation{low, low, 0};
        return Interpolation{low, low + 1, float(scaled - low)};
    });
}

struct Span {
    unsigned begin, end;
};

std::vector<Span> averaging_axis(unsigned size, float extent, unsigned source) {
    return sample_axis(size, extent, [&](float start, float end) {
        const auto scaled = [&](float position) { return static_cast<long double>(position) / extent * source; };
        // US 10120d80 / EU 10120ce0: include floor(end) unless it is past the image.
        return Span{std::min(source - 1, static_cast<unsigned>(scaled(start))),
                    std::min(source, static_cast<unsigned>(scaled(end) + 1))};
    });
}

// The averaged branch can shrink one axis while enlarging the other. Sum each
// source pixel once rather than scanning the same long rectangle for many samples.
class MaskSums {
public:
    explicit MaskSums(const MaskImage& image) : stride_(image.width + 1), sums_(stride_ * (image.height + 1)) {
        for (unsigned row = 0; row < image.height; ++row) {
            const auto* source = image.pixels.data() + row * image.width;
            auto* above = sums_.data() + row * stride_ + 1;
            auto* out = above + stride_;
            std::uint32_t sum = 0;
            for (unsigned x = 0; x < image.width; ++x) out[x] = above[x] + (sum += source[x]);
        }
    }

    std::uint8_t mean(Span x, Span z) const {
        const auto* top = sums_.data() + z.begin * stride_;
        const auto* bottom = sums_.data() + z.end * stride_;
        const auto sum = (bottom[x.end] - bottom[x.begin]) - (top[x.end] - top[x.begin]);
        return static_cast<std::uint8_t>(sum / ((x.end - x.begin) * (z.end - z.begin)));
    }

private:
    unsigned stride_;
    std::vector<std::uint32_t> sums_;
};

MaterialPlane sample_tile(unsigned x, unsigned z, const auto& sample) {
    MaterialPlane result;
    for (unsigned row = 0; row < tile_side; ++row)
        for (unsigned column = 0; column < tile_side; ++column)
            result[row * tile_side + column] = sample(x + column, z + row);
    return result;
}

std::string map_header(unsigned columns, unsigned rows) {
    std::string bytes;
    for (const auto dimension : {columns, rows}) {
        for (unsigned shift = 0; shift < 32; shift += 8) bytes += static_cast<char>(dimension >> shift);
    }
    return bytes;
}

constexpr auto blank_tile = [] {
    MaterialTile tile;
    tile.fill(MaterialBlend{0, 0, 255, 0});
    return tile;
}();

void append_layer(std::string& bytes, unsigned columns, unsigned rows, const MaterialTiles* prior,
                  unsigned palette_size, unsigned id, const auto& weights) {
    for (unsigned row = 0, i = 0; row < rows; ++row) {
        MaterialTile left;
        for (unsigned column = 0; column < columns; ++column, ++i) {
            MaterialTile current;
            if (prior) current = decode_material_tile(prior->tile(i));
            const auto encoded = blend_material_tile(prior ? &current : &blank_tile, column ? &left : nullptr,
                                                     palette_size, id, weights(column * tile_side, row * tile_side));
            if (column + 1 < columns) left = decode_material_tile(encoded);
            bytes += encoded;
        }
    }
}
} // namespace

MaterialTiles import_material_masks(const Installation& game, const std::vector<std::string>& paths,
                                    unsigned tile_columns, unsigned tile_rows, const MaterialTiles* initial,
                                    float world_width, float world_height) {
    const auto count = std::uint64_t{tile_columns} * tile_rows;
    if (!count || count > max_material_tiles) throw std::runtime_error("Invalid material mask tile dimensions");
    if (paths.empty() || paths.size() > 16) throw std::runtime_error("Invalid material mask palette size");
    const unsigned width = tile_columns * tile_side, height = tile_rows * tile_side;
    if (initial && (initial->columns() != width || initial->rows() != height))
        throw std::runtime_error("Initial material map does not match the mask tile dimensions");
    if (!std::isfinite(world_width) || !std::isfinite(world_height) || world_width <= 0 || world_height <= 0)
        throw std::runtime_error("Invalid material mask world dimensions");

    const unsigned palette_size = paths.size();
    const MaterialTiles* prior = initial;
    std::optional<MaterialTiles> imported;
    bool reset = false;
    for (unsigned id = 0; id < palette_size; ++id) {
        if (paths[id].empty()) {
            imported.reset();
            prior = nullptr;
            reset = true;
            continue;
        }
        const auto mask = read_mask(game.require(paths[id]));
        auto bytes = map_header(tile_columns, tile_rows);
        if (!prior && !reset) {
            // A mask creates a solid requested ID on a null tile, even at weight zero.
            const auto solid = blend_material_tile(nullptr, nullptr, palette_size, id, MaterialPlane{});
            bytes.reserve(8 + count * solid.size());
            for (unsigned tile = 0; tile < count; ++tile) bytes += solid;
        } else {
            bytes.reserve(prior ? prior->bytes().size() : 8 + count * 4);
            const auto append = [&](const auto& weights) {
                append_layer(bytes, tile_columns, tile_rows, prior, palette_size, id, weights);
            };
            if (mask.width == width && mask.height == height) {
                append([&](unsigned x, unsigned z) { return mask.exact_tile(x, z); });
            } else if (mask.width < width && mask.height < height) {
                const auto x_axis = interpolation_axis(width, world_width, mask.width, false);
                const auto z_axis = interpolation_axis(height, world_height, mask.height, true);
                const auto sample = [&](unsigned x, unsigned z) {
                    const auto [left, right, fx] = x_axis[x];
                    const auto [top, bottom, fz] = z_axis[z];
                    const auto lerp_row = [&](unsigned row) {
                        const auto* source = mask.pixels.data() + row * mask.width;
                        return source[left] + (source[right] - source[left]) * double(fx);
                    };
                    const auto first = lerp_row(top);
                    return static_cast<std::uint8_t>(first + (lerp_row(bottom) - first) * fz);
                };
                append([&](unsigned x, unsigned z) { return sample_tile(x, z, sample); });
            } else {
                const auto x_axis = averaging_axis(width, world_width, mask.width);
                const auto z_axis = averaging_axis(height, world_height, mask.height);
                const MaskSums sums(mask);
                const auto sample = [&](unsigned x, unsigned z) { return sums.mean(x_axis[x], z_axis[z]); };
                append([&](unsigned x, unsigned z) { return sample_tile(x, z, sample); });
            }
        }
        imported.emplace(MaterialTiles::from_bytes(std::move(bytes), palette_size));
        prior = &*imported;
        reset = false;
    }
    if (imported) return std::move(*imported);
    auto bytes = map_header(tile_columns, tile_rows);
    bytes.resize(8 + count * 4, '\0'); // Tag zero is a solid material 0 tile.
    return MaterialTiles::from_bytes(std::move(bytes), palette_size);
}
} // namespace boarder
