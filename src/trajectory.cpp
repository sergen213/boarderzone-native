#include "trajectory.hpp"
#include "save_data.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <glm/matrix.hpp>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <nlohmann/json.hpp>

namespace boarder {
namespace {
using nlohmann::json;
static_assert(std::endian::native == std::endian::little);
static_assert(std::numeric_limits<float>::is_iec559 && sizeof(float) == 4 && sizeof(AiRoutePoint) == 16);

// G 1009ed90 allocates gate slots before capturing any samples, so a tiny
// clip can still have all three. Larger tables remain bounded by the clip.
std::size_t max_marker_count(std::size_t samples) {
    return std::max(samples, std::size_t{3});
}

std::string_view ai_route_bytes(std::span<const AiRoutePoint> points) {
    if (points.empty()) return {};
    return {reinterpret_cast<const char*>(points.data()), points.size_bytes()};
}
struct PoseRequest {
    std::size_t index;
    json report;
};
struct LoadOptions {
    bool ai_only = false;
    bool keep_tags = false;
    bool with_orientation = false;
    bool validate_motion = false;
    bool animations_only = false;
    std::vector<ReplayAnimation>* animations = nullptr;
    PoseRequest* pose = nullptr;
};

Trajectory load(const std::filesystem::path& file, LoadOptions options = {}) {
    const auto length = std::filesystem::file_size(file);
    auto require = [&](bool condition, const char* message) {
        if (!condition) throw std::runtime_error(file.string() + ": " + message);
    };
    require(length >= 8 && length <= max_ai_route_points * sizeof(AiRoutePoint), "invalid trajectory length");
    std::vector<char> bytes(length);
    std::ifstream input(file, std::ios::binary);
    require(bool(input.read(bytes.data(), length)), "truncated trajectory");
    auto word = [&](std::size_t offset) {
        std::uint32_t value;
        std::memcpy(&value, bytes.data() + offset, 4);
        return value;
    };
    auto coordinate = [&](std::size_t offset) {
        const float value = std::bit_cast<float>(word(offset));
        require(std::isfinite(value), "non-finite trajectory coordinate");
        return value;
    };
    Trajectory result;
    if (options.animations) options.animations->clear();
    const auto version = word(0);
    // G 1012d5f3 / EU 1012d553 can append a jump before the first periodic sample.
    // Without an explicit AI context, keep 2 and 3 on the legacy replay path.
    if (options.ai_only || (version == 1 && !options.pose && !options.validate_motion && !options.animations_only)) {
        require(length % sizeof(AiRoutePoint) == 0, "incomplete AI path record");
        const auto count = length / sizeof(AiRoutePoint);
        result.points.reserve(count);
        if (options.keep_tags) {
            result.tags.reserve(count);
            result.parameters.reserve(count);
        }
        for (std::size_t offset = 0; offset < length; offset += sizeof(AiRoutePoint)) {
            AiRoutePoint point;
            std::memcpy(&point, bytes.data() + offset, sizeof(point));
            require(point.tag >= 1 && point.tag <= 3, "unknown AI path tag");
            require(std::isfinite(point.x) && std::isfinite(point.z), "non-finite trajectory coordinate");
            ++result.path_tags[point.tag - 1];
            if (options.keep_tags) {
                result.tags.push_back(static_cast<std::uint8_t>(point.tag));
                result.parameters.push_back(point.parameter);
            }
            result.points.push_back({point.x, 0, point.z});
        }
        return result;
    }
    // G 1009f7ae: versions 0..4 throw; newer unknown versions yield no playable samples.
    require(version >= 5, "replay format is no longer supported");
    require(version == 5 && length >= 24 && word(20) == 4, "unsupported replay header");
    const std::size_t samples = word(4), name_count = word(8), name_width = word(12), marker_count = word(16);
    constexpr std::size_t stride = 109;
    require(samples && samples <= length / stride && marker_count <= max_marker_count(samples) &&
            name_count && name_width && name_count <= (length - 24) / name_width,
            "replay size does not match header");
    const std::size_t marker_offset = 24 + name_count * name_width;
    const std::size_t sample_offset = marker_offset + marker_count * 4;
    // G 1009fba1..1009fccd reads exactly N samples and stops at N-1.
    // The writer adds one unused slot. Accept either layout, not a partial record.
    const auto sample_end = sample_offset + samples * stride;
    require(length == sample_end || length == sample_end + stride, "replay size does not match header");
    // G 1009fa23..1009fade consumes the entire field but substitutes an empty
    // name for non-byte elements. Never interpret them as a narrow string.
    if (name_width == 1) {
        const auto* name = bytes.data() + 24;
        require(std::memchr(name, 0, name_count) == name + name_count - 1, "invalid rider name");
        if (!options.animations_only) result.rider.assign(name, name_count - 1);
    }
    if (marker_count) {
        result.markers.resize(marker_count);
        std::memcpy(result.markers.data(), bytes.data() + marker_offset, marker_count * sizeof(std::uint32_t));
        require(valid_replay_markers(result.markers, samples), "invalid replay marker");
    }
    auto no_contact = [&](std::size_t offset) {
        const auto flag = static_cast<std::uint8_t>(bytes[offset + 108]);
        require(flag <= 1, "invalid recording contact flag");
        return flag;
    };
    if (auto* pose = options.pose) {
        const auto index = pose->index;
        require(index < samples, "sample outside this recording");
        const auto offset = sample_offset + index * stride;
        const auto animation = decode_replay_animation({bytes.data() + offset, stride});
        pose->report = {{"rider", result.rider.empty() ? "" : decode_player_text(result.rider)}, {"sample", index}, {"samples", samples},
                        {"cant_angle", coordinate(offset + 104)},
                        {"no_contact", bool(no_contact(offset))},
                        {"position", {coordinate(offset + 44), coordinate(offset + 48), coordinate(offset + 52)}},
                        {"animation", describe_replay_animation(animation)}};
        return result;
    }
    if (!options.animations_only) result.points.reserve(samples);
    if (options.with_orientation) {
        result.orientations.reserve(samples);
        result.cant_angles.reserve(samples);
    }
    if (options.with_orientation || options.validate_motion) result.no_contact.reserve(samples);
    if (options.animations) options.animations->reserve(samples);
    for (std::size_t index = 0; index < samples; ++index) {
        const auto offset = sample_offset + stride * index;
        if (options.animations || options.validate_motion) {
            const auto animation = decode_replay_animation({bytes.data() + offset, stride});
            if (options.animations) options.animations->push_back(animation);
        }
        if (options.animations_only) continue;
        const auto position = offset + 44;
        result.points.push_back({coordinate(position), coordinate(position + 4), coordinate(position + 8)});
        if (options.validate_motion)
            require(playable_replay_position(result.points.back()), "replay position exceeds playback range");
        if (options.with_orientation || options.validate_motion) {
            const float cant = coordinate(offset + 104);
            if (options.with_orientation) result.cant_angles.push_back(cant);
            result.no_contact.push_back(no_contact(offset));
            glm::mat3 basis;
            for (int row = 0; row < 3; ++row)
                for (int column = 0; column < 3; ++column)
                    basis[column][row] = coordinate(position + 12 + 4 * (row * 3 + column));
            const auto products = glm::transpose(basis) * basis;
            for (int row = 0; row < 3; ++row)
                for (int column = 0; column < 3; ++column)
                    require(std::abs(products[column][row] - (column == row ? 1.f : 0.f)) < 0.01f,
                            "invalid recording orientation");
            require(glm::determinant(basis) > 0, "reflected recording orientation");
            if (options.with_orientation) result.orientations.push_back(basis);
        }
    }
    return result;
}
} // namespace

bool valid_replay_markers(std::span<const std::uint32_t> markers, std::size_t samples) {
    // G 1009fb64..9f copies each slot in file order. A checkpoint after
    // the finish can leave a later tick in an earlier slot.
    return markers.size() <= max_marker_count(samples) &&
           std::ranges::all_of(markers, [samples](std::uint32_t marker) { return marker <= samples; });
}

std::string encode_ai_route(std::span<const AiRoutePoint> points) {
    return std::string(ai_route_bytes(points));
}

void append_ai_route_point(std::string& bytes, const AiRoutePoint& point) {
    bytes.append(ai_route_bytes({&point, 1}));
}

Trajectory read_ai_path(const std::filesystem::path& file, bool keep_controls) {
    return load(file, {.ai_only = true, .keep_tags = keep_controls});
}

Trajectory read_trajectory_data(const std::filesystem::path& file, bool with_orientation,
                                std::vector<ReplayAnimation>* animations) {
    return load(file, {.keep_tags = true, .with_orientation = with_orientation, .animations = animations});
}

Trajectory read_replay_motion(const std::filesystem::path& file, bool with_orientation,
                              std::vector<ReplayAnimation>* animations) {
    return load(file, {.with_orientation = with_orientation, .validate_motion = true, .animations = animations});
}

std::vector<TrackPoint> read_trajectory(const std::filesystem::path& file) {
    return load(file).points;
}

json inspect_replay_pose(const std::filesystem::path& file, std::size_t index) {
    PoseRequest request{index, {}};
    load(file, {.pose = &request});
    return std::move(request.report);
}

std::vector<ReplayAnimation> read_replay_animations(const std::filesystem::path& file) {
    std::vector<ReplayAnimation> frames;
    load(file, {.animations_only = true, .animations = &frames});
    return frames;
}

json inspect_trajectory(const std::filesystem::path& file, bool replay_only) {
    const auto trajectory = replay_only ? read_replay_motion(file) : load(file);
    const auto& points = trajectory.points;
    auto coordinates = [](TrackPoint point) { return std::array{point.x, point.y, point.z}; };
    double length = 0;
    for (std::size_t index = 1; index < points.size(); ++index) {
        const auto& previous = points[index - 1];
        const auto& current = points[index];
        length += std::hypot(double(current.x) - previous.x, double(current.y) - previous.y,
                             double(current.z) - previous.z);
    }
    json report{{"samples", points.size()}, {"first", coordinates(points.front())},
                {"last", coordinates(points.back())}, {"length_world_units", length}};
    if (trajectory.path_tags[0] != 0) {
        report["format"] = "AI path (XZ only)";
        report["tag_counts"] = trajectory.path_tags;
    } else {
        report["format"] = "Replay 5";
        report["rider"] = trajectory.rider.empty() ? "" : decode_player_text(trajectory.rider);
        report["markers"] = trajectory.markers;
    }
    return report;
}
} // namespace boarder
