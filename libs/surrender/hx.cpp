#include "surrender/hx.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <utility>

namespace surrender {
namespace {
using Bytes = std::span<const std::uint8_t>;
constexpr std::size_t header_size = 428;
constexpr std::size_t chunk_size = 28;
constexpr std::size_t maximum_bytes = 64 * 1024 * 1024;
constexpr std::uint32_t no_payload = 0xffffffff;
static_assert(std::endian::native == std::endian::little && sizeof(float) == 4);

void check(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}

// All callers first bound the enclosing header, record or table.
std::uint32_t word(Bytes bytes, std::size_t offset) {
    std::uint32_t value;
    std::memcpy(&value, bytes.data() + offset, sizeof(value));
    return value;
}

std::string_view text(Bytes payload) {
    check(!payload.empty() && payload.back() == 0, "unterminated HX string");
    const std::string_view value(reinterpret_cast<const char*>(payload.data()), payload.size() - 1);
    check(value.find('\0') == std::string_view::npos, "embedded NUL in HX string");
    return value;
}

template<class Element>
void read_array(Bytes payload, std::vector<Element>& result) {
    check(payload.data() && payload.size() % sizeof(Element) == 0, "missing or misaligned HX mesh array");
    if (payload.empty()) return; // test_object.HX contains an explicitly empty mesh.
    result.resize(payload.size() / sizeof(Element));
    std::memcpy(result.data(), payload.data(), payload.size());
    if constexpr (std::is_same_v<Element, Position> || std::is_same_v<Element, FaceCoordinates>) {
        for (const auto& values : result)
            for (const float value : values) check(std::isfinite(value), "non-finite HX coordinate");
    }
}

struct Chunk {
    std::uint32_t kind, sibling, child;
    Bytes payload;
};
using Chunks = std::span<const Chunk>;

std::size_t chunk_index(std::uint32_t offset) {
    return (offset - header_size) / chunk_size;
}

const Chunk* child_of_kind(Chunks chunks, const Chunk& parent, std::uint32_t kind) {
    const Chunk* found = nullptr;
    for (auto link = parent.child; link; ) {
        const auto& child = chunks[chunk_index(link)];
        if (child.kind == kind) {
            check(!found, "repeated HX child");
            found = &child;
        }
        link = child.sibling;
    }
    return found;
}

Bytes field(Chunks chunks, const Chunk& parent, std::uint32_t kind) {
    const auto* child = child_of_kind(chunks, parent, kind);
    check(child && child->payload.data(), "missing HX field");
    return child->payload;
}

void decode_material(Chunks chunks, const Chunk& material, Database& database) {
    const auto record = field(chunks, material, 12);
    check(record.size() >= 4, "missing HX material ID");
    const auto id = word(record, 0);
    auto [key, inserted] = database.material_names.try_emplace(id);
    check(inserted, "duplicate HX material ID");
    for (auto link = material.child; link; ) {
        const auto& texture = chunks[chunk_index(link)];
        link = texture.sibling;
        if (texture.kind != 13) continue;
        const auto slot = field(chunks, texture, 14);
        check(slot.size() >= 4, "missing HX texture slot");
        const auto path = text(field(chunks, texture, 15));
        // HMG_3DE 10001911 prepends siblings. Both texture slot branches
        // at 10005c0d overwrite the same key, so the first on disk wins.
        if (!key->second.empty()) continue;
        const auto separator = path.find_last_of("/\\");
        std::string name(path.substr(separator == path.npos ? 0 : separator + 1));
        check(!name.empty(), "empty HX texture basename");
        for (char& c : name)
            if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        key->second = std::move(name);
    }
    if (key->second.empty()) key->second = "not_defined";
}

Mesh decode_mesh(Chunks chunks, const Chunk& mesh_chunk, std::uint32_t parent) {
    auto child = mesh_chunk.child;
    Mesh mesh{};
    std::array<Bytes, 22> fields{};
    while (child != 0) {
        const auto& part = chunks[chunk_index(child)];
        check(part.kind < fields.size() && !fields[part.kind].data() && part.payload.data(),
              "unknown, missing or repeated HX mesh field");
        fields[part.kind] = part.payload;
        child = part.sibling;
    }
    const auto label = text(fields[4]);
    if (parent) {
        // In an object, kind 4 is a class tag ("mesh"), not the configured LOD name.
        const auto& object = chunks[chunk_index(parent)];
        check(object.kind == 17 && child_of_kind(chunks, object, 0) == &mesh_chunk, "invalid HX mesh owner");
        mesh.name = text(field(chunks, object, 3));
    } else {
        mesh.name = label;
    }
    read_array(fields[2], mesh.positions);
    read_array(fields[1], mesh.triangles);
    for (const auto& triangle : mesh.triangles)
        for (const auto vertex : triangle) check(vertex < mesh.positions.size(), "HX face index out of range");
    if (fields[5].data()) {
        read_array(fields[5], mesh.texture_coordinates);
        check(mesh.texture_coordinates.size() == mesh.triangles.size(), "wrong HX face UV count");
    }
    if (fields[10].data()) {
        read_array(fields[10], mesh.material_ids);
        check(mesh.material_ids.size() == mesh.triangles.size(), "wrong HX face material count");
    }
    // HMG_3DE 10002ff0 returns kind 21 as raw words; defaults depend on the mesh's use.
    if (fields[21].data()) {
        check(fields[21].size() == mesh.triangles.size() * sizeof(std::uint32_t), "wrong HX face smoothing mask count");
        read_array(fields[21], mesh.smoothing_masks);
    }
    check(fields[6].size() == sizeof(mesh.transform), "missing or malformed HX transform");
    std::memcpy(mesh.transform.data(), fields[6].data(), fields[6].size());
    for (float coefficient : mesh.transform) check(std::isfinite(coefficient), "non-finite HX transform");
    return mesh;
}
} // namespace

Database decode_hx(Bytes bytes) {
    constexpr std::string_view signature = "SurRender database file\x1a";
    constexpr std::array<std::uint8_t, 12> marker{0xde,0xad,0xba,0xbe,0xc0,0x01,0xbe,0xef,0,1,0,0};
    check(bytes.size() >= header_size && bytes.size() <= maximum_bytes, "invalid HX length");
    check(std::ranges::equal(bytes.first(signature.size()), signature) && bytes[24] == 0 &&
          std::ranges::equal(bytes.subspan(64, marker.size()), marker), "unsupported HX signature or version");
    const std::size_t chunk_count = word(bytes, 96);
    const std::size_t table = word(bytes, 100);
    const std::size_t payload_count = word(bytes, 104);
    check(word(bytes, 92) == header_size && chunk_count > 0 && chunk_count <= 262144 &&
          header_size + chunk_count * chunk_size == table && table + payload_count * 8 <= bytes.size() &&
          payload_count <= chunk_count, "invalid HX directory bounds");
    Database database{};
    database.chunk_count = chunk_count;
    database.payload_count = payload_count;
    std::vector<Bytes> payloads;
    payloads.reserve(payload_count);
    // HMG_3DE 100019e4 seeks to each absolute offset. Chunk references
    // index the directory, not the physical order of the payloads.
    const auto table_end = table + payload_count * 8;
    auto previous = bytes.subspan(table_end, 0);
    std::size_t nonempty_count = 0;
    bool reordered = false;
    for (std::size_t index = 0; index < payload_count; ++index) {
        const auto descriptor = table + index * 8;
        const auto offset = word(bytes, descriptor);
        const auto length = word(bytes, descriptor + 4);
        check(offset >= table_end && offset <= bytes.size() && length <= bytes.size() - offset,
              "invalid HX payload span");
        const auto payload = bytes.subspan(offset, length);
        payloads.push_back(payload);
        if (payload.empty()) continue;
        ++nonempty_count;
        if (payload.data() < previous.data()) reordered = true;
        else check(payload.data() >= previous.data() + previous.size(), "overlapping HX payloads");
        previous = payload;
    }
    if (reordered) {
        std::vector<Bytes> physical;
        physical.reserve(nonempty_count);
        for (const auto payload : payloads)
            if (!payload.empty()) physical.push_back(payload);
        std::ranges::sort(physical, {}, [](Bytes payload) { return payload.data(); });
        previous = physical.front();
        for (std::size_t index = 1; index < physical.size(); ++index) {
            check(physical[index].data() >= previous.data() + previous.size(), "overlapping HX payloads");
            previous = physical[index];
        }
    }
    check(previous.data() + previous.size() == bytes.data() + bytes.size(), "unaccounted bytes after HX data");

    // Forward-only absolute links and one incoming link per non-root node
    // prove reachability and acyclicity without recursing on untrusted depth.
    constexpr std::uint32_t unlinked = 0xffffffff;
    std::vector<std::uint32_t> parents(chunk_count, unlinked);
    parents.front() = 0;
    std::vector<Chunk> chunks;
    chunks.reserve(chunk_count);
    std::size_t expanded_bytes = 0;
    for (std::size_t offset = header_size; offset < table; offset += chunk_size) {
        const auto parent = parents[chunks.size()];
        check(parent != unlinked, "unreachable HX chunk");
        const auto reference = word(bytes, offset + 4);
        check(reference == no_payload || reference < payload_count, "invalid HX payload reference");
        const Bytes payload = reference == no_payload ? Bytes{} : payloads[reference];
        expanded_bytes += payload.size();
        check(expanded_bytes <= maximum_bytes, "excessive shared HX payloads");
        const Chunk chunk{word(bytes, offset), word(bytes, offset + 12), word(bytes, offset + 16), payload};
        for (const auto link : {chunk.child, chunk.sibling}) {
            if (!link) continue;
            check(link > offset && link < table && (link - header_size) % chunk_size == 0, "invalid HX link");
            auto& owner = parents[chunk_index(link)];
            check(owner == unlinked, "multiple incoming HX links");
            owner = link == chunk.child ? offset : parent;
        }
        chunks.push_back(chunk);
    }
    for (std::size_t index = 0; index < chunks.size(); ++index) {
        const auto& chunk = chunks[index];
        if (chunk.kind == 0) database.meshes.push_back(decode_mesh(chunks, chunk, parents[index]));
        if (chunk.kind == 11) decode_material(chunks, chunk, database);
        if (chunk.kind == 15) database.texture_paths.emplace_back(text(chunk.payload));
    }
    return database;
}

Database load_hx(const std::filesystem::path& path) {
    try {
        const auto size = std::filesystem::file_size(path);
        check(size <= maximum_bytes, "HX exceeds size limit");
        std::vector<std::uint8_t> bytes(size);
        std::ifstream input(path, std::ios::binary);
        check(bool(input.read(reinterpret_cast<char*>(bytes.data()), size)), "cannot read HX file");
        return decode_hx(bytes);
    } catch (const std::runtime_error& error) {
        throw std::runtime_error(path.string() + ": " + error.what());
    }
}
} // namespace surrender
