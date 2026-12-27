#pragma once

#include "world_config.hpp"
#include <charconv>
#include <cstdint>
#include <stdexcept>

namespace boarder {
// G 100dc240 / EU 100dc1a0 publishes the mask when Object_Data_File
// loads. Later records see the new value; already placed objects stay put.
class PlacementMask {
    std::int32_t active_ = -1;

    static std::int32_t read(const Settings& fields, std::string_view key) {
        const auto* field = find_setting(fields, key);
        if (!field) return -1;
        // The low bits of an integer mask must survive even above 2^24.
        std::string_view value = field->value;
        if (value.starts_with('+') && !value.starts_with("+-")) value.remove_prefix(1);
        const auto* end = value.data() + value.size();
        std::int32_t mask;
        const auto result = std::from_chars(value.data(), end, mask);
        if (result.ec != std::errc{} || result.ptr != end)
            throw std::runtime_error("Invalid scenery mask: " + field->name);
        return mask;
    }

public:
    void configure(const Settings& scene) {
        if (const auto* file = find_setting(scene, "Object_Data_File"))
            active_ = read(file->children, "object_inclusion_mask");
    }

    bool includes(std::string_view name, const Settings& fields) {
        if (name == "object_data_file") {
            active_ = read(fields, "object_inclusion_mask");
            return false;
        }
        // G 100d39e0 / EU 100d3940 gates ordinary scenery, not fences,
        // cameras, player starts, wall markers or timing points.
        if (name == "fence") return true;
        if (name == "camera" || name == "player_start_location" || name == "fixplane_point" ||
            name == "start_point" || name == "finish_point" || name.starts_with("check_point_")) return false;
        return (active_ & read(fields, "level_inclusion_mask")) != 0;
    }
};
} // namespace boarder
