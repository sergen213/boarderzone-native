#include "banner_sequence.hpp"
#include "installation.hpp"
#include "mesh_normals.hpp"
#include "model_axes.hpp"
#include "scenery_detail.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
bool matches(std::string_view a, std::string_view b) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : int(c); };
    return std::ranges::equal(a, b, {}, lower, lower);
}

// G 10015200 reads signed integers. HTL 10001950 dispatches every exact
// match in file order, so a later assignment replaces the earlier value.
int banner_index(const Setting& field) {
    std::string_view value = field.value;
    if (value.starts_with('+') && !value.starts_with("+-")) value.remove_prefix(1);
    const auto* end = value.data() + value.size();
    int id;
    const auto result = std::from_chars(value.data(), end, id);
    if (result.ec != std::errc{} || result.ptr != end)
        throw std::runtime_error("Invalid banner index: " + field.name);
    return id;
}

const Settings& sequence(const Settings& morph, std::string_view name) {
    // HMG 10018d70 requires settings first. The sequence table uses
    // HTL 10009a00 byte equality, unlike HX mesh lookup.
    for (const auto& item : morph) {
        if (item.name != "sequence") continue;
        if (item.children.empty() || item.children.front().name != "settings")
            throw std::runtime_error("Missing initial banner sequence settings");
        const Setting* key = nullptr;
        for (const auto& field : item.children.front().children)
            if (field.name == "name") key = &field;
        if (key && text(*key) == name) return item.children;
    }
    throw std::runtime_error("Missing banner sequence: " + std::string(name));
}

struct FrameKey {
    const Setting* mesh_name = nullptr;
    float weight = 1;

    // HMG US 10019ae0 / EU 10019a90 starts every frame at unit weight.
    // Object and general segments can recur, in either order.
    FrameKey(const Settings& frame, std::string_view object) {
        for (const auto& part : frame) {
            if (part.name == object) {
                for (const auto& field : part.children)
                    if (field.name == "mesh_name") mesh_name = &field;
            }
            if (part.name == "general") {
                for (const auto& field : part.children)
                    if (field.name == "weight") weight = number(field);
            }
        }
        if (!mesh_name) throw std::runtime_error("Missing banner frame mesh: " + std::string(object));
    }
};

const surrender::Mesh& mesh(const surrender::Database& database, const std::string& name) {
    for (const auto& candidate : database.meshes)
        if (matches(candidate.name, name)) return candidate;
    throw std::runtime_error("Missing banner mesh: " + name);
}

std::vector<std::uint32_t> render_indices(const surrender::Mesh& mesh) {
    const auto count = mesh.triangles.size();
    if (!count || count > 65536 ||
        (!mesh.texture_coordinates.empty() && mesh.texture_coordinates.size() != count) ||
        (!mesh.smoothing_masks.empty() && mesh.smoothing_masks.size() != count) ||
        (!mesh.material_ids.empty() && mesh.material_ids.size() != count))
        throw std::runtime_error("Invalid banner topology: " + mesh.name);
    for (const auto& face : mesh.triangles)
        for (const auto index : face)
            if (index >= mesh.positions.size())
                throw std::runtime_error("Invalid banner corner: " + mesh.name);
    for (const auto& coords : mesh.texture_coordinates)
        for (const float value : coords)
            if (!std::isfinite(value)) throw std::runtime_error("Invalid banner UV: " + mesh.name);
    return mesh_render_indices(mesh);
}

// G 101323ec calls the same reciprocal-root approximation on both the
// generic and KNI paths (srVP 10007360 / 10007300). The seed uses exponent
// parity and seven fraction bits; one Newton step leaves a visible residual.
glm::vec3 banner_normal(glm::vec3 sum) {
    static const auto seeds = [] {
        std::array<float, 256> table{};
        for (unsigned i = 0; i < 128; ++i) {
            table[i] = float(1 / std::sqrt(2. + i / 64.));
            table[128 + i] = float(1 / std::sqrt(1. + i / 128.));
        }
        return table;
    }();
    const glm::dvec3 n(sum);
    const double squared = glm::dot(n, n);
    const auto bits = std::bit_cast<std::uint32_t>(float(squared));
    const int exponent = int(bits >> 23) - 127;
    const double guess = std::ldexp(seeds[(bits >> 16) & 255], -(exponent >> 1));
    return glm::vec3(n * (.5 * guess * (3. - squared * guess * guess)));
}
} // namespace

void BannerTextures::define(const Settings& fields) {
    // G US 100e3ab0 / EU 100e3a10 defaults to an empty name and slot zero.
    int id = 0;
    std::string name;
    for (const auto& field : fields) {
        if (field.name == "idx") id = banner_index(field);
        else if (field.name == "filename") name = text(field);
    }
    // 10009550 constructs 100 strings. Reject invalid definitions rather
    // than indexing outside that array as the original writer could.
    if (id < 0 || std::size_t(id) >= names_.size())
        throw std::runtime_error("Banner texture index out of range: " + std::to_string(id));
    auto& slot = names_[id];
    if (!slot.empty())
        throw std::runtime_error("Banner texture " + std::to_string(id) + " already reserved for " + slot);
    slot = std::move(name);
}

std::string_view BannerTextures::lookup(const Settings& placement) const {
    // G 10023190 seeds the placement ID. 100095a0 passes it by reference
    // to 1000a480, not the editor's slot-zero name fallback at 1000a970.
    int id = 0;
    for (const auto& field : placement)
        if (field.name == "animated_mesh_texture_id") id = banner_index(field);
    if (id < 0 || std::size_t(id) >= names_.size()) return {};
    return names_[id];
}

struct BannerSequence::Morph {
    std::string object;
    const Settings& topology;
    const Settings& animation;
    float scale;

    // G US 100d4ca0 / EU 100d4c00 seed both scale and speed before loading the class.
    Morph(const Settings& spec, const Settings& data)
        : object(text(spec, "object_name")),
          topology(block(block(block(data, "settings"), object), "mesh")),
          animation(sequence(data, text(spec, "sequence_name"))), scale(number(spec, "scale", .01f)) {}
};

BannerSequence::BannerSequence(const Installation& game, const Settings& spec)
    : speed_(number(spec, "speed", .01f)) {
    const auto data = read_settings(game.require(text(spec, "morph_data_file")));
    const Morph morph(spec, data);
    const auto& base = game.require(text(morph.topology, "hx_name"));
    const auto& frames = game.require(text(block(morph.animation, "settings"), "hx_name"));
    const auto defaults = surrender::load_hx(base);
    if (base == frames) build(morph, defaults, defaults);
    else build(morph, defaults, surrender::load_hx(frames));
}

BannerSequence::BannerSequence(const Settings& spec, const Settings& morph,
                               const surrender::Database& defaults, const surrender::Database& frames)
    : speed_(number(spec, "speed", .01f)) {
    build(Morph(spec, morph), defaults, frames);
}

void BannerSequence::build(const Morph& morph, const surrender::Database& defaults,
                           const surrender::Database& frames) {
    const auto default_name = text(morph.topology, "default_mesh_name");
    const auto& base = mesh(defaults, default_name);
    if (base.texture_coordinates.empty())
        throw std::runtime_error("Missing banner UVs: " + base.name);

    // The default model supplies indices and texture coordinates. G 10132290
    // accumulates by these render indices, not by the HX position or shade ID.
    indices = render_indices(base);
    for (std::size_t i = 0; i < indices.size(); ++i) {
        if (indices[i] != uv.size()) continue;
        const auto& coords = base.texture_coordinates[i / 3];
        const auto j = 2 * (i % 3);
        uv.emplace_back(coords[j], -coords[j+1]);
    }

    // Bound expansion independently of HX size: many frames may refer to one mesh.
    std::vector<FrameKey> keys;
    for (const auto& item : morph.animation) {
        if (item.name != "frame") continue;
        keys.emplace_back(item.children, morph.object);
        if (keys.size() > 256 || keys.size() * uv.size() > 2'000'000)
            throw std::runtime_error("Banner sequence too large: " + morph.object);
    }
    if (keys.size() < 2) throw std::runtime_error("Missing banner keyframes: " + morph.object);

    // H 100196d0: float prefixes, double denominator. No interval after the last key.
    times_.resize(keys.size());
    double total = 0;
    for (std::size_t i = 1; i < keys.size(); ++i) {
        const float weight = keys[i-1].weight;
        if (weight < 0) throw std::runtime_error("Negative banner weight: " + morph.object);
        times_[i] = times_[i-1] + weight;
        total += weight;
    }
    if (!(total > 0)) throw std::runtime_error("Invalid banner duration: " + morph.object);
    for (std::size_t i = 1; i < times_.size(); ++i) {
        times_[i] = float(times_[i] / total);
        // H 10019a84 skips ties, except that the final pair must be usable.
        if (!std::isfinite(times_[i]) || (i + 1 == times_.size() && times_[i] == times_[i-1]))
            throw std::runtime_error("Invalid banner interval: " + morph.object);
    }

    const ModelAxes axes(Settings{}); // Animated resources use default axes, not system_classes.
    const glm::vec3 scale(morph.scale);
    points_.reserve(keys.size() * uv.size());
    // H 10019fc1–1001a02f copies each converted frame's own vertex array.
    // HX source indices can differ even when render vertex order agrees.
    const auto append = [&](const surrender::Mesh& frame, std::span<const std::uint32_t> corners) {
        const auto start = points_.size();
        for (std::size_t i = 0; i < corners.size(); ++i) {
            if (corners[i] != points_.size() - start) continue;
            const auto source = frame.triangles[i / 3][i % 3];
            const auto point = axes.position(frame, frame.positions[source], scale);
            if (!(glm::dot(point, point) <= 1e12f))
                throw std::runtime_error("Invalid banner position: " + frame.name);
            points_.push_back(point);
        }
        if (points_.size() - start != uv.size())
            throw std::runtime_error("Incompatible banner frame: " + frame.name);
    };

    // H 10018b70 queries the default model, not the union of its animation.
    append(base, indices);
    SceneryBounds bounds;
    for (const auto point : points_) bounds.include(point);
    center = bounds.center();
    radius = scenery_radius(points_, center);
    points_.clear();
    for (const auto& key : keys) {
        const auto name = text(*key.mesh_name);
        const auto& frame = mesh(frames, name);
        if (&frame == &base) append(frame, indices);
        else append(frame, render_indices(frame));
    }
}

float BannerSequence::advance(float phase, double cycles, float rate) const {
    // G 10009e3c..60 uses the float count latched by Paint and multiplies
    // the current rate by the clip speed before multiplying the count.
    // Compare before rounding the sum: exactly 1 is still the last key.
    const double advance = double(rate) * speed_ * float(cycles);
    const double next = phase + std::min(1.0, advance);
    return float(next > 1 ? next - 1 : next < 0 ? next + 1 : next);
}

float BannerSequence::phase_at(double ticks) const {
    const double cycles = ticks * speed_;
    const double phase = cycles - std::floor(cycles);
    return phase == 0 && cycles > 0 ? 1.f : float(phase);
}

void BannerSequence::sample(float phase, std::span<glm::vec3> positions,
                            std::span<glm::vec3> normals) const {
    if (positions.size() != uv.size() || normals.size() != uv.size())
        throw std::invalid_argument("Incorrect banner sample buffer size");
    const auto end = std::upper_bound(times_.begin() + 1, times_.end() - 1, phase);
    const auto i = std::size_t(end - times_.begin() - 1);
    const float a = float((double(phase) - times_[i]) / (double(times_[i+1]) - times_[i]));
    const auto* first = points_.data() + i * uv.size();
    const auto* second = first + uv.size();
    for (std::size_t j = 0; j < uv.size(); ++j) {
        positions[j] = first[j] * (1.f - a) + second[j] * a;
        normals[j] = glm::vec3(0);
    }
    for (std::size_t j = 0; j < indices.size(); j += 3) {
        const auto x = indices[j], y = indices[j+1], z = indices[j+2];
        // HTL 10002240 keeps both differences and the cross in registers.
        const glm::dvec3 origin(positions[x]);
        const glm::vec3 n(glm::cross(glm::dvec3(positions[y]) - origin, glm::dvec3(positions[z]) - origin));
        normals[x] += n;
        normals[y] += n;
        normals[z] += n;
    }
    for (auto& normal : normals) normal = banner_normal(normal);
}
} // namespace boarder
