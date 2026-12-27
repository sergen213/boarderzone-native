#include "installation.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>
#include <stdexcept>

namespace boarder {
namespace {

static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);

[[noreturn]] void invalid(const fs::path& path, std::string_view reason) {
    throw std::runtime_error(path.string() + ": " + std::string(reason));
}

struct Input {
    const fs::path& path;
    std::ifstream stream;

    explicit Input(const fs::path& file) : path(file), stream(file, std::ios::binary) {
        if (!stream) invalid(path, "cannot open terrain resource");
    }

    void read(void* destination, std::size_t bytes) {
        if (!stream.read(static_cast<char*>(destination), static_cast<std::streamsize>(bytes)))
            invalid(path, "short read in terrain resource");
    }
};

std::string_view trim(std::string_view text) {
    constexpr auto whitespace = " \t\r\n";
    const auto start = text.find_first_not_of(whitespace);
    if (start == text.npos) return {};
    return text.substr(start, text.find_last_not_of(whitespace) - start + 1);
}

struct Range {
    float black, scale;

    // Both image passes store the scaled difference once, before sampling.
    Range(float low, float high) : black(low), scale(float((double(high) - low) * (1.f / 255.f))) {}
};

class TerrainConfig {
    const fs::path& path_;
    std::string text_;
    std::map<std::string_view, std::string_view> values_;

    float number(std::string_view text, std::string_view key) const {
        if (text.empty()) invalid(path_, "missing number in " + std::string(key));
        float result;
        const auto end = text.data() + text.size();
        const auto conversion = std::from_chars(text.data(), end, result);
        if (conversion.ec != std::errc{} || conversion.ptr != end || !std::isfinite(result))
            invalid(path_, "invalid number in " + std::string(key));
        return result;
    }

public:
    explicit TerrainConfig(const fs::path& path) : path_(path) {
        Input input(path);
        const auto size = fs::file_size(path);
        if (size > 1024 * 1024) invalid(path, "terrain configuration exceeds 1 MiB");
        text_.resize(static_cast<std::size_t>(size));
        input.read(text_.data(), text_.size());
        auto rest = trim(text_);
        while (!rest.empty()) {
            if (rest.starts_with("//")) {
                const auto newline = rest.find('\n');
                if (newline == rest.npos) break;
                rest = trim(rest.substr(newline + 1));
                continue;
            }
            const auto end = rest.find(';');
            const auto equals = rest.find('=');
            if (end == rest.npos || equals >= end) invalid(path, "expected key = value;");
            const auto key = trim(rest.substr(0, equals));
            const auto setting = trim(rest.substr(equals + 1, end - equals - 1));
            if (key.empty() || setting.empty()) invalid(path, "empty terrain key or value");
            if (!values_.emplace(key, setting).second) invalid(path, "duplicate " + std::string(key));
            rest = trim(rest.substr(end + 1));
        }
    }

    std::string_view filename(std::string_view key) const {
        const auto entry = values_.find(key);
        if (entry == values_.end()) invalid(path_, "missing " + std::string(key));
        const auto text = entry->second;
        if (text.size() < 2 || text.front() != '"' || text.back() != '"')
            invalid(path_, "expected quoted filename for " + std::string(key));
        return text.substr(1, text.size() - 2);
    }

    float scalar(std::string_view key, float fallback) const {
        const auto entry = values_.find(key);
        return entry == values_.end() ? fallback : number(entry->second, key);
    }

    Range range(std::string_view key, float default_white) const {
        const auto entry = values_.find(key);
        if (entry == values_.end()) return {0, default_white};
        auto text = entry->second;
        if (text.front() != '{' || text.back() != '}') invalid(path_, "expected a range for " + std::string(key));
        text = text.substr(1, text.size() - 2);
        const auto first = text.find(',');
        const auto last = text.rfind(',');
        if (first == last) invalid(path_, "expected three values for " + std::string(key));
        const float black = number(trim(text.substr(0, first)), key);
        const float white = number(trim(text.substr(first + 1, last - first - 1)), key);
        number(trim(text.substr(last + 1)), key);
        return {black, white};
    }
};

std::size_t sample_count(const fs::path& path, std::uint32_t columns, std::uint32_t rows) {
    const auto count = std::uint64_t{columns} * rows;
    if (!count || count > 16 * 1024 * 1024) invalid(path, "empty or oversized terrain grid");
    return static_cast<std::size_t>(count);
}

struct BinaryMap {
    Input input;
    std::uint32_t columns, rows;
    std::size_t count;

    explicit BinaryMap(const fs::path& path) : input(path) {
        std::uint32_t header[2];
        input.read(header, sizeof(header));
        if constexpr (std::endian::native == std::endian::big) {
            for (auto& dimension : header) dimension = std::byteswap(dimension);
        }
        columns = header[0];
        rows = header[1];
        count = sample_count(path, columns, rows);
        if (fs::file_size(path) != sizeof(header) + count * sizeof(float))
            invalid(path, "binary height map size does not match its dimensions");
    }

    void read(float* samples, std::size_t length) {
        input.read(samples, length * sizeof(float));
        if constexpr (std::endian::native == std::endian::big) {
            for (std::size_t i = 0; i < length; ++i) {
                const auto bits = std::bit_cast<std::uint32_t>(samples[i]);
                samples[i] = std::bit_cast<float>(std::byteswap(bits));
            }
        }
    }
};

struct Image {
    std::uint32_t columns, rows;
    std::vector<std::uint8_t> intensity;
};

Image read_image(const fs::path& path) {
    Input input(path);
    std::uint8_t header[18];
    input.read(header, sizeof(header));
    const bool rle = header[2] == 10;
    if (header[1] != 0 || (header[2] != 2 && !rle) || header[16] != 24 || (header[17] & ~0x20) != 0)
        invalid(path, "expected a left-origin, type 2 or 10 24-bit terrain TGA");
    const auto columns = std::uint32_t(header[12] | (header[13] << 8));
    const auto rows = std::uint32_t(header[14] | (header[15] << 8));
    const auto count = sample_count(path, columns, rows);
    const auto minimum_bytes = rle ? ((count + 127) / 128) * 4 : count * 3;
    if (fs::file_size(path) < sizeof(header) + header[0] + minimum_bytes) invalid(path, "truncated terrain TGA");
    input.stream.ignore(header[0]);
    Image image{columns, rows, std::vector<std::uint8_t>(count)};
    std::vector<std::uint8_t> pixels((rle ? std::min(columns, 128u) : columns) * 3);
    // G 101205c0 / EU 10120520 counts packets over the whole image, not per row.
    std::uint32_t remaining = 0;
    bool repeat = false;
    for (std::uint32_t row = 0; row < rows; ++row) {
        const auto destination = (header[17] & 0x20) ? row : rows - 1 - row;
        auto* output = image.intensity.data() + destination * columns;
        for (std::uint32_t column = 0; column < columns;) {
            if (!rle) {
                remaining = columns;
            } else if (!remaining) {
                std::uint8_t packet;
                input.read(&packet, 1);
                remaining = (packet & 127u) + 1;
                if (remaining > count - (row * columns + column))
                    invalid(path, "terrain TGA packet exceeds image dimensions");
                repeat = (packet & 128u) != 0;
                if (repeat) input.read(pixels.data(), 3);
            }
            const auto length = std::min(remaining, columns - column);
            if (repeat) {
                std::fill_n(output + column, length, pixels[0]);
            } else {
                input.read(pixels.data(), length * 3);
                for (std::uint32_t i = 0; i < length; ++i) output[column + i] = pixels[i * 3];
            }
            column += length;
            remaining -= length;
        }
    }
    return image;
}

// Original profile lookup scales by the full dimensions, not by (size - 1).
struct ProfileAxis {
    std::uint32_t low, high;
    float fraction;

    ProfileAxis(double position, std::uint32_t size) {
        low = static_cast<std::uint32_t>(position);
        if (low == size - 1) {
            high = low;
            if (low != 0) --low;
            fraction = 1;
        } else {
            high = low + 1;
            fraction = float(position - low);
        }
    }
};

void read_images(HeightField& field, const Installation& installation, const TerrainConfig& config) {
    // G 100bbdd0 registers independent profile and detail ranges.
    const auto profile_range = config.range("profile_map_range", -500);
    const auto detail_range = config.range("height_map_range", -50);
    const auto profile = read_image(installation.require(config.filename("profile_map_file")));
    const auto& detail_path = installation.require(config.filename("height_map_file"));
    const auto detail = read_image(detail_path);
    field.columns = detail.columns;
    field.rows = detail.rows;
    field.heights.resize(detail.intensity.size());
    const float inverse_width = 1.f / detail.columns;
    const float inverse_height = 1.f / detail.rows;
    // G 100bfa00 stores both normalized coordinates. In 10121130 only
    // the scaled Y is stored before truncation; X retains its low bits.
    for (std::uint32_t row = 0; row < detail.rows; ++row) {
        const ProfileAxis y(row * inverse_height * profile.rows, profile.rows);
        for (std::uint32_t column = 0; column < detail.columns; ++column) {
            const ProfileAxis x(double(column * inverse_width) * profile.columns, profile.columns);
            const auto across = [&](std::uint32_t profile_row) {
                const auto start = profile_row * profile.columns;
                const double left = profile.intensity[start + x.low];
                return (profile.intensity[start + x.high] - left) * x.fraction + left;
            };
            const double top = across(y.low);
            const double intensity = (across(y.high) - top) * y.fraction + top;
            // The profile pass stores its control before 100bfb30 adds
            // the scaled detail byte and finally the detail black level.
            const float base = float(intensity * profile_range.scale + profile_range.black);
            const auto index = row * detail.columns + column;
            field.heights[index] = float(double(detail.intensity[index]) * detail_range.scale
                                         + base + detail_range.black);
            if (!std::isfinite(field.heights[index])) invalid(detail_path, "non-finite base terrain height");
        }
    }
}

void apply_delta(HeightField& field, const fs::path& path) {
    BinaryMap delta(path);
    if (delta.columns != field.columns || delta.rows != field.rows)
        invalid(path, "terrain delta and base dimensions differ");
    float samples[4096];
    for (std::size_t offset = 0; offset < delta.count;) {
        const auto length = std::min(std::size(samples), delta.count - offset);
        delta.read(samples, length);
        for (std::size_t i = 0; i < length; ++i) {
            auto& height = field.heights[offset + i];
            height = (height - samples[i]) * field.spacing;
            if (!std::isfinite(height)) invalid(path, "non-finite combined terrain height");
        }
        offset += length;
    }
}

HeightField read_terrain_base(const Installation& installation, const TerrainConfig& config, const fs::path& path) {
    HeightField field{};
    field.spacing = config.scalar("height_map_pixel_size", 4);
    if (field.spacing <= 0) invalid(path, "height_map_pixel_size must be positive");
    const auto binary = config.filename("binary_map_file");
    if (binary.empty()) {
        read_images(field, installation, config);
    } else {
        const auto scale = config.scalar("binary_map_scale", 1);
        BinaryMap base(installation.require(binary));
        field.columns = base.columns;
        field.rows = base.rows;
        field.heights.resize(base.count);
        base.read(field.heights.data(), base.count);
        for (auto& height : field.heights) {
            height *= scale;
            if (!std::isfinite(height)) invalid(base.input.path, "non-finite base terrain height");
        }
    }
    return field;
}
} // namespace

HeightField read_terrain_base(const Installation& installation, std::string_view resource_config) {
    const auto& path = installation.require(resource_config);
    return read_terrain_base(installation, TerrainConfig(path), path);
}

HeightField read_terrain(const Installation& installation, std::string_view resource_config) {
    const auto& path = installation.require(resource_config);
    const TerrainConfig config(path);
    auto field = read_terrain_base(installation, config, path);
    const auto delta = config.filename("height_map_delta_file");
    if (!delta.empty()) {
        apply_delta(field, installation.require(delta));
    } else {
        for (auto& height : field.heights) {
            height *= field.spacing;
            if (!std::isfinite(height)) invalid(path, "non-finite combined terrain height");
        }
    }
    return field;
}

} // namespace boarder
