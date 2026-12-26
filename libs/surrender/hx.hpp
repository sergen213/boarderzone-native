#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace surrender {
using Position = std::array<float, 3>;
using Triangle = std::array<std::uint32_t, 3>;
using FaceCoordinates = std::array<float, 6>;

struct Mesh {
    std::string name;
    std::vector<Position> positions;
    std::vector<Triangle> triangles;
    std::vector<FaceCoordinates> texture_coordinates;
    std::vector<std::uint32_t> material_ids; // Raw face order; empty if no assignments.
    std::array<float, 16> transform;
    std::vector<std::uint32_t> smoothing_masks; // Face order; absent is empty, zero is a hard face.
};

struct Database {
    std::uint32_t chunk_count, payload_count;
    std::vector<Mesh> meshes;
    std::vector<std::string> texture_paths;
    std::map<std::uint32_t, std::string> material_names; // Importer keys: first texture basename or not_defined.
};

Database decode_hx(std::span<const std::uint8_t> bytes);
Database load_hx(const std::filesystem::path& path);
} // namespace surrender
