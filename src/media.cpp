#include "media.hpp"
#include "media_reader.hpp"
#include "sound.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace boarder {
namespace {
using nlohmann::json;
using namespace std::string_view_literals;

void require(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}

class Reader {
public:
    explicit Reader(std::string_view bytes) : remaining_(bytes) {}
    std::size_t left() const { return remaining_.size(); }

    std::string_view take(std::size_t size) {
        require(size <= left(), "truncated media resource");
        const auto result = remaining_.substr(0, size);
        remaining_.remove_prefix(size);
        return result;
    }
    void expect(std::string_view signature) {
        require(take(signature.size()) == signature, "invalid media signature");
    }
    std::size_t skip_to(char value) {
        const auto count = std::min(remaining_.find(value), left());
        remaining_.remove_prefix(count);
        return count;
    }
    std::uint8_t byte() { return static_cast<std::uint8_t>(take(1).front()); }
    std::uint32_t little16() {
        const std::uint32_t low = byte();
        return low | (std::uint32_t{byte()} << 8);
    }
    std::uint32_t little32() {
        const auto low = little16();
        return low | (little16() << 16);
    }
    std::uint16_t big16() { return std::byteswap(static_cast<std::uint16_t>(little16())); }
    std::uint32_t big32() { return std::byteswap(little32()); }
    float number() {
        const float value = std::bit_cast<float>(little32());
        require(std::isfinite(value), "non-finite character data");
        return value;
    }
    std::string_view name() {
        const auto length = remaining_.substr(0, 256).find('\0');
        require(length != std::string_view::npos && length != 0, "invalid character resource name");
        const auto value = take(length);
        take(1);
        for (char c : value) require(c >= ' ' && c <= '~', "non-ASCII character resource name");
        return value;
    }
private:
    std::string_view remaining_;
};

Reader tga_image(std::string_view file) {
    // Exclude the footer before decoding, so even a short image cannot use
    // metadata as pixels or as the last RLE packet.
    if (!file.ends_with("TRUEVISION-XFILE.\0"sv)) return Reader(file);
    require(file.size() >= 26, "truncated TGA footer");
    const auto footer_offset = file.size() - 26;
    Reader footer(file.substr(footer_offset));
    const auto extension_offset = footer.little32();
    require(footer.little32() == 0, "TGA developer area not supported");
    if (!extension_offset) return Reader(file.substr(0, footer_offset));
    require(extension_offset <= footer_offset && footer_offset - extension_offset == 495,
            "invalid TGA extension offset");
    // Both values occur in the game; both areas occupy 495 bytes.
    const auto declared = Reader(file.substr(extension_offset)).little16();
    require(declared == 494 || declared == 495, "invalid TGA extension size");
    return Reader(file.substr(0, extension_offset));
}

json read_tga(Reader file, const AllocateRgba* allocate, TexturePrecision precision) {
    auto data = tga_image(file.take(file.left()));
    const auto id_size = data.byte();
    const auto map_type = data.byte();
    const auto type = data.byte();
    const auto first_color = data.little16();
    const auto colors = data.little16();
    const auto color_bits = data.byte();
    data.take(4); // canvas origin
    const auto width = data.little16();
    const auto height = data.little16();
    const auto depth = data.byte();
    const auto descriptor = data.byte();
    data.take(id_size);
    const bool indexed = type == 1 || type == 9;
    const bool true_color = type == 2 || type == 10;
    const bool grayscale = type == 3 || type == 11;
    const bool rle = type == 9 || type == 10 || type == 11;
    require(indexed || true_color || grayscale, "unsupported TGA image type");
    const auto attributes = descriptor & 15u;
    const auto attribute_bits = grayscale ? 0u : depth == 16 ? 1u : 8u;
    require((descriptor & 0xc0) == 0 && (!attributes || attributes == attribute_bits), "unsupported TGA descriptor");
    if (indexed) {
        require(map_type == 1 && colors > 0 && first_color + colors <= 256 && color_bits == 24 && depth == 8,
                "invalid indexed TGA palette or depth");
    } else {
        const bool valid_depth = grayscale ? depth == 8 : depth == 16 || depth == 24 || depth == 32;
        require(!map_type && !first_color && !colors && !color_bits && valid_depth,
                grayscale ? "invalid grayscale TGA header" : "invalid true-color TGA header");
    }
    json result;
    if (!allocate) {
        result = {{"format", "tga"}, {"width", width}, {"height", height}, {"bits_per_pixel", depth},
                  {"palette_entries", colors}, {"rle", rle}};
    }
    // The supplied level data also contains ID-only, zero-area map records.
    if (!width && !height && type == 2 && id_size && !data.left()) {
        require(!allocate, "empty TGA map record");
        result["empty"] = true;
        return result;
    }
    const auto pixels = width * height;
    require(pixels > 0 && pixels <= 16 * 1024 * 1024, "invalid or excessive TGA dimensions");
    const auto palette = data.take(colors * 3);
    precision = source_precision(precision, depth);
    std::span<std::uint8_t> output;
    if (allocate) {
        output = (*allocate)(static_cast<int>(width), static_cast<int>(height));
        require(output.size() == pixels * 4, "incorrect TGA pixel buffer size");
    }
    using Pixel = std::array<std::uint8_t, 4>;
    // The opaque RGB555 lookup rounds to the nearest byte. The fast ARGB1555
    // conversion instead repeats the high three bits (sr 10007b58 / 1000b384).
    const auto expand_five = [attributes](std::uint32_t channel) -> std::uint8_t {
        channel &= 31u;
        return static_cast<std::uint8_t>(attributes ? (channel << 3) | (channel >> 2) : (channel * 255u + 15u) / 31u);
    };
    const auto read_pixel = [&]() -> Pixel {
        if (indexed) {
            const auto index = data.byte();
            require(index >= first_color && index < first_color + colors, "TGA index outside palette");
            Reader color(palette.substr((index - first_color) * 3, 3));
            const auto blue = color.byte();
            const auto green = color.byte();
            return {color.byte(), green, blue, 255};
        }
        if (grayscale) {
            const auto luminance = data.byte();
            return {luminance, luminance, luminance, 255};
        }
        if (depth == 16) {
            const auto packed = data.little16();
            const std::uint8_t alpha = !attributes || (packed & 0x8000u) ? 255 : 0;
            return {expand_five(packed >> 10), expand_five(packed >> 5), expand_five(packed), alpha};
        }
        const auto blue = data.byte();
        const auto green = data.byte();
        const auto red = data.byte();
        const auto alpha = depth == 32 ? data.byte() : std::uint8_t{255};
        return {red, green, blue, alpha};
    };
    const auto top_left = ((descriptor & 32) ? 0 : (height - 1) * width) + ((descriptor & 16) ? width - 1 : 0);
    const auto bottom_right = pixels - 1 - top_left;
    Pixel first{}, last{};
    std::uint8_t min_alpha = 255, max_alpha = 0;
    std::uint32_t position = 0;
    while (position < pixels) {
        const auto packet = rle ? data.byte() : 0;
        const auto count = rle ? (packet & 127u) + 1 : pixels;
        require(count <= pixels - position, "TGA packet exceeds image dimensions");
        const auto run = (packet & 128) ? count : 1u;
        const auto packet_end = position + count;
        while (position < packet_end) {
            auto rgba = read_pixel();
            if (allocate) {
                reduce_color(rgba.data(), precision);
                const auto end = position + run;
                while (position < end) {
                    const auto row = position / width;
                    const auto column = position % width;
                    const auto y = descriptor & 32 ? row : height - 1 - row;
                    const auto x = descriptor & 16 ? width - 1 - column : column;
                    std::copy(rgba.begin(), rgba.end(), output.data() + (y * width + x) * 4);
                    ++position;
                }
            } else {
                if (position <= top_left && top_left < position + run) first = rgba;
                if (position <= bottom_right && bottom_right < position + run) last = rgba;
                min_alpha = std::min(min_alpha, rgba[3]);
                max_alpha = std::max(max_alpha, rgba[3]);
                position += run;
            }
        }
    }
    require(!data.left(), "unexpected TGA trailer");
    if (!allocate) {
        result["top_left_rgba"] = first;
        result["bottom_right_rgba"] = last;
        result["alpha_range"] = {min_alpha, max_alpha};
    }
    return result;
}

json inspect_tga(Reader file) {
    return read_tga(file, nullptr, TexturePrecision::full);
}

int decode_mu_law(std::uint8_t code) {
    const unsigned value = code ^ 0xffu;
    const int magnitude = ((132 + 8 * static_cast<int>(value & 15)) << ((value >> 4) & 7)) - 132;
    return (value & 128) ? -magnitude : magnitude;
}

AuSamples parse_au(Reader data) {
    data.expect(".snd");
    const auto offset = data.big32();
    const auto declared = data.big32();
    require(data.big32() == 1, "expected AU mu-law encoding");
    const auto rate = data.big32();
    const auto channels = data.big32();
    require(offset >= 24 && rate && (channels == 1 || channels == 2), "invalid AU header");
    const auto annotation = data.take(offset - 24);
    require(declared && declared <= data.left(), "invalid AU sample size");
    // The 29-byte header exporter leaves one more byte than declared. Only
    // consume it if needed to complete a stereo pair; never invent a sample.
    const auto extra = data.left() - declared;
    require(!extra || (extra == 1 && annotation == "none\0"sv), "unexpected AU trailing data");
    const auto samples = declared % channels ? data.left() : declared;
    require(samples % channels == 0, "incomplete AU frame");
    const auto encoded = data.take(samples);
    return {rate, channels, declared, data.left(), encoded};
}

std::uint8_t jpeg_marker(Reader& data, bool after_scan_header) {
    bool saw_entropy = false;
    for (;;) {
        if (after_scan_header) {
            saw_entropy |= data.skip_to('\xff') != 0;
            require(data.left() != 0, "missing JPEG end marker");
        }
        data.expect("\xff"sv);
        std::uint8_t marker;
        do {
            require(data.left() != 0, "missing JPEG end marker");
            marker = data.byte();
        } while (marker == 0xff);
        if (!after_scan_header) return marker;
        if (marker == 0) {
            saw_entropy = true; // A stuffed FF is entropy data, not a marker.
        } else if (marker < 0xd0 || marker > 0xd7) {
            require(saw_entropy, "empty JPEG scan");
            return marker;
        }
    }
}

// Inspect the outer JPEG without decoding image samples. Length-delimited
// segments can contain an entire thumbnail, and a frame can contain many scans.
json inspect_jpeg(Reader data) {
    data.expect("\xff\xd8"sv);
    unsigned width = 0, height = 0, components = 0;
    std::uint8_t frame_marker = 0;
    std::array<std::uint8_t, 4> component_ids{};
    bool saw_scan = false, after_scan_header = false;
    while (data.left()) {
        const auto marker = jpeg_marker(data, after_scan_header);
        after_scan_header = false;
        if (marker == 0xd9) {
            require(saw_scan, "missing JPEG scan");
            const auto inspection = frame_marker == 0xc0 ? "baseline header" :
                                    frame_marker == 0xc1 ? "extended sequential header" : "progressive header";
            return {{"format", "jpeg"}, {"width", width}, {"height", height}, {"components", components},
                    {"pitch_bytes", width * components}, {"inspection", inspection}};
        }

        const bool is_frame = marker >= 0xc0 && marker <= 0xc2;
        require(is_frame || marker == 0xda || (marker >= 0xe0 && marker <= 0xef) || marker == 0xfe ||
                marker == 0xc4 || marker == 0xcc || marker == 0xdb || marker == 0xdc || marker == 0xdd,
                "unsupported JPEG marker");
        const auto length = data.big16();
        require(length >= 2, "invalid JPEG segment length");
        Reader segment(data.take(length - 2));
        if (is_frame) {
            require(frame_marker == 0 && segment.byte() == 8, "expected one 8-bit JPEG frame");
            frame_marker = marker;
            height = segment.big16();
            width = segment.big16();
            require(width && height && width <= 65500 && height <= 65500, "invalid JPEG frame dimensions");
            components = segment.byte();
            require((components == 1 || components == 3 || components == 4) && segment.left() == 3 * components,
                    "invalid JPEG frame components");
            for (unsigned i = 0; i < components; ++i) {
                component_ids[i] = segment.byte();
                const auto sampling = segment.byte();
                require((sampling >> 4) >= 1 && (sampling >> 4) <= 4 &&
                        (sampling & 15) >= 1 && (sampling & 15) <= 4, "invalid JPEG sampling factors");
                segment.byte();
            }
        } else if (marker == 0xda) {
            const auto count = segment.byte();
            require(count && count <= components && segment.left() == 2 * count + 3, "invalid JPEG scan header");
            const auto ids_end = component_ids.begin() + components;
            unsigned selected = 0;
            for (unsigned i = 0; i < count; ++i) {
                const auto id = segment.byte();
                const auto component = std::find(component_ids.begin(), ids_end, id);
                require(component != ids_end, "unknown JPEG scan component");
                const auto bit = 1u << (component - component_ids.begin());
                require((selected & bit) == 0, "duplicate JPEG scan component");
                selected |= bit;
                segment.byte();
            }
            if (frame_marker == 0xc2) {
                const auto first = segment.byte(), last = segment.byte(), approximation = segment.byte();
                const auto high = approximation >> 4, low = approximation & 15;
                require((first == 0 ? last == 0 : count == 1 && first <= last && last <= 63) &&
                        (high == 0 || high == low + 1) && low <= 13, "invalid progressive JPEG scan parameters");
            }
            saw_scan = after_scan_header = true;
        }
    }
    throw std::runtime_error(saw_scan ? "missing JPEG end marker" : "missing JPEG scan");
}

// The three supplied effects are plain PCM with one fmt and one data chunk.
// wind_whistle.wav ends on an odd byte, without a final RIFF pad.
json inspect_wave(Reader data) {
    data.expect("RIFF"sv);
    const auto size = data.little32();
    require(data.left() == size, "invalid WAVE RIFF length");
    data.expect("WAVEfmt "sv);
    require(data.little32() == 16 && data.little16() == 1, "expected PCM WAVE format");
    const auto channels = data.little16(), rate = data.little32(), bytes_per_second = data.little32();
    const auto stride = data.little16(), bits = data.little16();
    require((channels == 1 || channels == 2) && (bits == 8 || bits == 16) && rate &&
            stride == channels * bits / 8 && std::uint64_t(rate) * stride == bytes_per_second,
            "invalid WAVE sample layout");
    data.expect("data"sv);
    const auto bytes = data.little32();
    require(bytes && bytes % stride == 0 && (data.left() == bytes ||
            ((bytes & 1) && data.left() == std::size_t(bytes) + 1)), "invalid WAVE frame count");
    return {{"format", "wav"}, {"encoding", "PCM"}, {"sample_rate", rate}, {"channels", channels},
            {"bits_per_sample", bits}, {"frames", bytes / stride},
            {"duration_seconds", static_cast<double>(bytes) / bytes_per_second}};
}

// Supreme_Game 100ecde0 writes five fields. Material mode (100ed320)
// appends the current material index. Report stored values without applying
// the editor's wrapping or clamping on load.
json inspect_editor_options(Reader data, bool material) {
    require(data.left() == (material ? 24 : 20), "unexpected editor option record length");
    const auto operation = data.little32(), brush = data.little32();
    const auto size = data.number(), strength = data.number();
    const auto selection = data.little32();
    require(selection <= 2, "invalid editor selection index");
    json report{{"format", material ? "Material editor options" : "Height editor options"},
                {"operation_index", operation}, {"brush_index", brush}, {"size", size},
                {"strength", strength}, {"selection_index", selection}};
    if (material) report["material_index"] = data.little32();
    return report;
}

json inspect_au(Reader data) {
    const auto sound = parse_au(data);
    const auto frames = sound.encoded.size() / sound.channels;
    int minimum = 32767, maximum = -32768;
    for (char code : sound.encoded) {
        const int pcm = decode_mu_law(static_cast<std::uint8_t>(code));
        minimum = std::min(minimum, pcm);
        maximum = std::max(maximum, pcm);
    }
    return {{"format", "au"}, {"encoding", "mu-law"}, {"sample_rate", sound.rate}, {"channels", sound.channels},
            {"declared_bytes", sound.declared_bytes}, {"decoded_bytes", sound.encoded.size()},
            {"trailing_bytes", sound.trailing_bytes}, {"frames", frames},
            {"duration_seconds", static_cast<double>(frames) / sound.rate},
            {"pcm16_range", {minimum, maximum}}};
}

void check_character_end(Reader& data) {
    data.expect("SIGN\0SIGN\0"sv);
    require(!data.left(), "trailing character resource data");
}

json inspect_skl(Reader data) {
    const auto sequence = media::read_skl(data.take(data.left()));
    auto bones = json::array();
    unsigned roots = 0;
    for (const auto& track : sequence.tracks) {
        roots += track.root;
        bones.push_back({{"name", track.name}, {"parent", track.parent}, {"root", track.root},
                         {"first_transform", track.key(0).transform}});
    }
    json result = {{"format", "skl"}, {"bone_count", bones.size()}, {"root_count", roots},
                   {"keys_per_bone", sequence.keys_per_bone}, {"duration", sequence.duration},
                   {"last_key_time", sequence.last_key_time}};
    result["bones"] = std::move(bones);
    return result;
}

json inspect_skn(Reader data) {
    const auto skin = media::read_skn(data.take(data.left()));
    auto parts = json::array();
    for (const auto& part : skin.parts)
        parts.push_back({{"name", part.name}, {"vertices", part.vertices}, {"influences", part.influences}});
    json result = {{"format", "skn"}, {"bone_count", skin.bones.size()}, {"part_count", parts.size()},
                   {"bones", skin.bones}};
    result["parts"] = std::move(parts);
    return result;
}
} // namespace

namespace media {
constexpr std::size_t key_size = 7 * sizeof(float);
constexpr std::size_t influence_size = 24;

Key Track::key(std::uint32_t index) const {
    Reader data(keys.substr(index * key_size, key_size));
    Key result{data.number(), {}};
    for (auto& component : result.transform) component = data.number();
    return result;
}

Sequence read_skl(std::string_view bytes) {
    Reader data(bytes);
    data.expect("BONE\0"sv);
    const auto bone_count = data.little32();
    const auto duration = data.number();
    require(bone_count && bone_count <= 512 && duration >= 0, "invalid SKL header");
    std::set<std::string_view> names, external_parents;
    Sequence result{duration, 0, 0, {}};
    result.tracks.reserve(bone_count);
    for (std::uint32_t bone = 0; bone < bone_count; ++bone) {
        data.expect("SIGN\0"sv);
        const auto name = data.name();
        const auto parent = data.name();
        const auto count = data.little32();
        const auto root = data.little32();
        require(root <= 1 && !names.contains(name) && !external_parents.contains(name) && name != parent,
                "invalid SKL bone or root flag");
        if (root) {
            require(!names.contains(parent), "SKL root has an internal parent");
            external_parents.insert(parent);
        } else {
            require(names.contains(parent) || std::ranges::any_of(names, [&](std::string_view prior) {
                return BoneNameLess::equal(prior, parent);
            }), "missing SKL parent");
        }
        names.insert(name);
        if (!bone) result.keys_per_bone = count;
        require(count && count <= data.left() / key_size && count == result.keys_per_bone, "invalid SKL key count");
        const auto& track = result.tracks.emplace_back(name, parent, root != 0, data.take(count * key_size));
        float previous = 0;
        for (std::uint32_t key = 0; key < count; ++key) {
            const auto time = track.key(key).time;
            require(key ? time > previous : time == 0, "invalid SKL key time");
            if (bone) {
                Reader reference(result.tracks.front().keys.substr(key * key_size, sizeof(float)));
                require(time == reference.number(), "inconsistent SKL track times");
            }
            if (key + 1 == count) {
                require(previous <= duration && duration <= time, "SKL duration outside final interval");
                result.last_key_time = time;
            }
            previous = time;
        }
    }
    check_character_end(data);
    return result;
}

Influence SkinPart::influence(std::uint32_t index) const {
    Reader data(records.substr(index * influence_size, influence_size));
    return {data.little32(), {data.number(), data.number(), data.number()}, data.number(), data.little32()};
}

Skin read_skn(std::string_view bytes) {
    Reader data(bytes);
    data.expect("SKIN\0"sv);
    const auto part_count = data.little32();
    const auto bone_count = data.little32();
    require(part_count && part_count <= 512 && bone_count && bone_count <= 512, "invalid SKN header");
    std::set<std::string_view> names;
    Skin result;
    result.bones.reserve(bone_count);
    result.parts.reserve(part_count);
    for (std::uint32_t bone = 0; bone < bone_count; ++bone) {
        require(data.little32() == bone, "invalid SKN bone index");
        const auto name = data.name();
        require(names.insert(name).second, "duplicate SKN bone name");
        result.bones.push_back(name);
    }
    names.clear();
    for (std::uint32_t part = 0; part < part_count; ++part) {
        data.expect("SIGN\0"sv);
        const auto name = data.name();
        require(names.insert(name).second, "duplicate SKN part name");
        const auto influences = data.little32();
        require(influences && influences <= data.left() / influence_size, "invalid SKN influence count");
        auto& view = result.parts.emplace_back(name, 0u, influences, data.take(influences * influence_size));
        std::uint32_t vertex = 0;
        double weight_sum = 0;
        for (std::uint32_t record = 0; record < influences; ++record) {
            const auto [bone, offset, weight, index] = view.influence(record);
            require(bone < bone_count, "invalid SKN bone reference");
            require(weight >= 0 && weight <= 1, "invalid SKN weight");
            if (index != vertex) {
                require(index == vertex + 1 && record, "non-contiguous SKN vertex indices");
                require(std::abs(weight_sum - 1) <= 0.0001, "SKN vertex weights do not sum to one");
                weight_sum = 0;
                vertex = index;
            }
            weight_sum += weight;
        }
        require(std::abs(weight_sum - 1) <= 0.0001, "SKN vertex weights do not sum to one");
        view.vertices = vertex + 1;
    }
    check_character_end(data);
    return result;
}

std::string media_bytes(const std::filesystem::path& path) {
    const auto size = std::filesystem::file_size(path);
    require(size > 0 && size <= 16 * 1024 * 1024, "empty or oversized media resource");
    std::string contents(size, '\0');
    std::ifstream input(path, std::ios::binary);
    if (!input.read(contents.data(), static_cast<std::streamsize>(size))) {
        throw std::runtime_error("cannot read media resource: " + path.string());
    }
    return contents;
}
} // namespace media

AuSamples read_au(std::string_view bytes) {
    auto sample = parse_au(Reader(bytes));
    // HMG_Sound 100027d7 passes the declared length to MIDAS. 10010f6a
    // registers whole frames only, even if the exporter wrote a spare byte
    // completing another stereo pair. Inspection still sees that last pair.
    const auto playable = sample.declared_bytes - sample.declared_bytes % sample.channels;
    require(playable != 0, "no complete AU playback frame");
    sample.trailing_bytes += sample.encoded.size() - playable;
    sample.encoded.remove_suffix(sample.encoded.size() - playable);
    return sample;
}

std::span<const std::int16_t> AuSamples::decode(std::span<std::int16_t> output) {
    const auto count = std::min(encoded.size(), output.size() - output.size() % channels);
    for (std::size_t i = 0; i < count; ++i)
        output[i] = static_cast<std::int16_t>(decode_mu_law(static_cast<std::uint8_t>(encoded[i])));
    encoded.remove_prefix(count);
    return output.first(count);
}

void decode_tga(const std::filesystem::path& path, const AllocateRgba& allocate, TexturePrecision precision) {
    read_tga(Reader(media::media_bytes(path)), &allocate, precision);
}

nlohmann::json inspect_media(const std::filesystem::path& path) {
    auto extension = path.extension().string();
    for (auto& c : extension) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    if (extension == ".opt") {
        auto name = path.filename().string();
        for (auto& c : name) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        require(name == "height_map.opt" || name == "material_map.opt", "unsupported editor options");
        return inspect_editor_options(Reader(media::media_bytes(path)), name == "material_map.opt");
    }
    const auto inspect = has_targa_extension(extension) ? inspect_tga : extension == ".au" ? inspect_au :
                         extension == ".jpg" || extension == ".jpeg" ? inspect_jpeg : extension == ".wav" ? inspect_wave :
                         extension == ".skl" ? inspect_skl : extension == ".skn" ? inspect_skn : nullptr;
    require(inspect != nullptr, "unsupported media extension");
    return inspect(Reader(media::media_bytes(path)));
}
} // namespace boarder
