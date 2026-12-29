#pragma once
#include "camera_history.hpp"
#include <cmath>
#include <limits>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace camera_history_json {
inline constexpr char samples[] = "race_camera_velocity", next[] = "race_camera_next";
} // namespace camera_history_json

inline void write_camera_history(nlohmann::json& metadata, const CameraVelocityHistory& history) {
    if (history.next > history.samples.size())
        throw std::runtime_error("Invalid race camera velocity history cursor");
    if (history.samples.empty()) return;
    auto velocities = nlohmann::json::array();
    for (const auto& v : history.samples) {
        if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z))
            throw std::runtime_error("Invalid race camera velocity");
        velocities.push_back({v.x, v.y, v.z});
    }
    metadata[camera_history_json::samples] = std::move(velocities);
    metadata[camera_history_json::next] = history.next;
}

inline CameraVelocityHistory read_camera_history(const nlohmann::json& metadata) {
    const auto velocities = metadata.find(camera_history_json::samples);
    const auto next = metadata.find(camera_history_json::next);
    if (velocities == metadata.end() && next == metadata.end()) return {};
    if (velocities == metadata.end() || !velocities->is_array() || velocities->empty())
        throw std::runtime_error("Missing race camera velocity history");
    // A partially filled ring may use the append position; only the camera knows its capacity.
    if (next == metadata.end() || !next->is_number_unsigned() || *next > velocities->size())
        throw std::runtime_error("Invalid race camera velocity history cursor");

    CameraVelocityHistory history;
    history.next = next->get<std::size_t>();
    history.samples.reserve(velocities->size());
    constexpr double limit = std::numeric_limits<float>::max();
    for (const auto& v : *velocities) {
        if (!v.is_array() || v.size() != 3)
            throw std::runtime_error("Expected three race camera velocity components");
        glm::vec3 sample;
        for (int i = 0; i < 3; ++i) {
            const auto& component = v[i];
            if (!component.is_number()) throw std::runtime_error("Invalid race camera velocity");
            const auto value = component.get<double>();
            if (!(value >= -limit && value <= limit)) throw std::runtime_error("Invalid race camera velocity");
            sample[i] = component.get<float>();
        }
        history.samples.push_back(sample);
    }
    return history;
}
} // namespace boarder
