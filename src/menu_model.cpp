#include "menu_model.hpp"
#include "board_config.hpp"
#include "bone_math.hpp"
#include "menu_art.hpp"
#include "menu_data.hpp"
#include "mesh_materials.hpp"
#include "pose.hpp"
#include "surrender/hx.hpp"

#include <QImage>
#include <QPainter>
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>
#include <stdexcept>

namespace boarder {
namespace {
using glm::dvec3;
using glm::vec3;

// Logical bounds between the selector title, name panel and arrow controls.
constexpr int left_edge = 155, top_edge = 123, right_edge = 508, bottom_edge = 580;
constexpr double camera_distance = 4.5;
const double focal = 512 / std::sin(0.49741885066); // 1003c159, 10036260
const glm::dvec2 page_center(512, 384);

glm::dvec2 unproject(const MenuSelectionControl& control) {
    const glm::dvec2 anchor(control.preview_box.center());
    return (page_center - anchor) * (camera_distance / focal);
}

dvec3 board_offset() {
    // Main_Menu 1002a511–54f resets the ring after reading the page.
    // The selected slot snaps to zero angle (10010820).
    constexpr double z = 2.5 - 2;
    constexpr double angle = .4f;
    return {0, z * std::sin(angle), z * std::cos(angle)};
}

struct Texture {
    QImage pixels;
    const uchar* rgba;
    int width, height;

    Texture(const Installation& game, const std::string& name, const ArtPack& pack)
        : pixels(menu_texture(game, texture_file(game, name).first, 1024, pack,
                              pack.empty() ? std::string{} : resource_key(name)).convertToFormat(QImage::Format_RGBA8888)),
          rgba(pixels.constBits()), width(pixels.width()), height(pixels.height()) {
        if (pixels.isNull()) throw std::runtime_error("Cannot allocate menu model texture: " + name);
    }

    vec3 texel(int x, int y) const {
        const auto* p = rgba + (y * width + x) * 4;
        return {float(p[0]), float(p[1]), float(p[2])};
    }

    // The rider atlases cross texture seams. Repeat rather than clamping the
    // interpolated coordinates, including the neighbours at a bilinear edge.
    vec3 sample(float s, float t) const {
        const float x = (s - std::floor(s)) * width - 0.5f;
        const float y = (t - std::floor(t)) * height - 0.5f;
        const float left = std::floor(x), top = std::floor(y);
        const int x0 = left < 0 ? width - 1 : int(left), y0 = top < 0 ? height - 1 : int(top);
        const int x1 = x0 + 1 == width ? 0 : x0 + 1, y1 = y0 + 1 == height ? 0 : y0 + 1;
        const float u = x - left, v = y - top;
        return (texel(x0, y0) * (1 - u) + texel(x1, y0) * u) * (1 - v) +
               (texel(x0, y1) * (1 - u) + texel(x1, y1) * u) * v;
    }
};

struct SelectorMaterial {
    std::optional<Texture> base, reflection;
};

struct Lighting {
    struct Light { vec3 direction, color; };
    vec3 ambient;
    std::vector<Light> lights;

    Lighting(const Installation& game, bool character, vec3 origin) {
        // Main_Menu 10010f9d sets srNode flag 0 on every slot, then 10010fec
        // clears it only on the selection. srModelInstance::traverse (sr.dll
        // 1005769f) skips flagged models, including their Other_Lights shading.
        const auto settings = read_settings(game.require(character
            ? "supreme/main_menu/main_menu/character_selection_lights.txt"
            : "supreme/main_menu/main_menu/board_selection_selected_lights.txt"));
        constexpr vec3 white(1);
        bool has_ambient = false;
        for (const auto& entry : settings) {
            const auto& fields = entry.children;
            if (entry.name == "Ambient") {
                if (!entry.value.empty()) throw std::runtime_error("Expected a scene block: " + entry.name);
                ambient = vector3(fields, "color", white);
                has_ambient = true;
            } else if (entry.name == "Point") {
                // The plain Point reads its settings but the 1001dff0 shading slot is empty.
                vector3(fields, "location", vec3(0, 0, -20));
                vector3(fields, "color", white);
            } else if (entry.name == "Directional") {
                const auto direction = -vector3(fields, "direction", vec3(0, 0, 1));
                const float length = glm::length(direction);
                if (!(length > 0 && std::isfinite(length)))
                    throw std::runtime_error("Invalid selector light direction");
                lights.push_back({direction / length, vector3(fields, "color", white)});
            } else if (entry.name == "Directional_Point") {
                // 1001daf0 measures from the translated model origin, ignores damp,
                // and divides intensity by distance floored at one.
                const auto direction = vector3(fields, "location", vec3(0)) - origin;
                const auto color = vector3(fields, "color", white);
                const float intensity = number(fields, "intensity", 1);
                number(fields, "damp", 1);
                const float distance = glm::length(direction);
                if (distance == 0) continue;
                if (!std::isfinite(distance)) throw std::runtime_error("Invalid selector light distance");
                lights.push_back({direction / distance, color * (intensity / std::max(1.f, distance))});
            } else throw std::runtime_error("Unknown selector light: " + entry.name);
        }
        if (!has_ambient) throw std::runtime_error("Missing scene setting: Ambient");
    }

    vec3 shade(vec3 normal) const {
        auto color = ambient;
        const float length = glm::length(normal);
        if (length > 0) {
            normal /= normal.z > 0 ? -length : length;
            for (const auto& light : lights) {
                const float incidence = glm::dot(normal, light.direction);
                if (incidence > 0) color += light.color * incidence;
            }
        }
        // Main_Menu US 1001d0f0 / EU 1001d0e0 caps accumulated emissive
        // channels before srVP +27c. Keep the truncated KNI bytes in float
        // lanes for raster interpolation; alpha here is model coverage.
        return glm::floor(255.f * glm::clamp(color, vec3(0), vec3(1)));
    }
};

struct Vertex {
    vec3 point, light;
    glm::vec2 reflection{};
};

struct Surface {
    QImage image;
    std::vector<float> depth;

    explicit Surface(int scale)
        : image((right_edge - left_edge) * scale, (bottom_edge - top_edge) * scale, QImage::Format_ARGB32),
          depth(image.width() * image.height()) {
        if (image.isNull()) throw std::runtime_error("Cannot allocate menu model image");
        image.setDevicePixelRatio(scale);
    }

    void clear() {
        image.fill(Qt::transparent);
        std::ranges::fill(depth, 0.f);
    }

    void triangle(const Vertex& a, const Vertex& b, const Vertex& c,
                  const surrender::FaceCoordinates& uv, const SelectorMaterial& material) {
        const auto ab = b.point - a.point, ac = c.point - a.point;
        const float area = ab.x * ac.y - ab.y * ac.x;
        if (std::abs(area) < 0.00001f) return;
        const auto low = glm::min(a.point, glm::min(b.point, c.point));
        const auto high = glm::max(a.point, glm::max(b.point, c.point));
        const int left = std::max(0, int(low.x)), right = std::min(image.width(), int(std::ceil(high.x)));
        const int top = std::max(0, int(low.y)), bottom = std::min(image.height(), int(std::ceil(high.y)));
        const float inverse = 1 / area;
        for (int y = top; y < bottom; ++y) {
            auto* row = reinterpret_cast<QRgb*>(image.scanLine(y));
            auto* z = depth.data() + y * image.width();
            const float dy = y + 0.5f - a.point.y;
            for (int x = left; x < right; ++x) {
                const float dx = x + 0.5f - a.point.x;
                const float v = (dx * ac.y - dy * ac.x) * inverse;
                const float w = (dy * ab.x - dx * ab.y) * inverse;
                const float u = 1 - v - w;
                if (std::min({u, v, w}) < -0.00001f) continue;
                // Screen-space barycentrics interpolate reciprocal depth.
                const float wa = u * a.point.z, wb = v * b.point.z, wc = w * c.point.z;
                const float inverse_depth = wa + wb + wc;
                if (inverse_depth <= z[x]) continue;
                z[x] = inverse_depth;
                const float distance = 1 / inverse_depth;
                const auto light = (wa * a.light + wb * b.light + wc * c.light) * distance;
                auto rgb = material.base
                    ? material.base->sample((wa * uv[0] + wb * uv[2] + wc * uv[4]) * distance,
                                            -(wa * uv[1] + wb * uv[3] + wc * uv[5]) * distance) * (light * (1.f / 255))
                    : light;
                if (material.reflection) {
                    const auto st = (wa * a.reflection + wb * b.reflection + wc * c.reflection) * distance;
                    rgb += material.reflection->sample(st.x, st.y);
                }
                const auto color = glm::clamp(rgb, vec3(0), vec3(255));
                row[x] = qRgb(int(color.r), int(color.g), int(color.b));
            }
        }
    }
};

struct Geometry {
    std::vector<dvec3> board;
    std::vector<surrender::Triangle> triangles;
    std::vector<surrender::FaceCoordinates> coordinates;
    std::vector<std::uint32_t> materials;
    std::vector<SelectorMaterial> textures;
    bool reflective = false;
    std::vector<Vertex> vertices;

    void load(const Installation& game, const Settings& geometry, const Settings& list, PoseSampler* sampler,
              const ArtPack& pack) {
        auto database = surrender::load_hx(game.require(text(geometry, sampler ? "mesh_file" : "hx_file")));
        const auto name = resource_key(sampler ? text(geometry, "skin_mesh_name_lod0") : first_board_mesh(geometry).name);
        const auto mesh = std::ranges::find_if(database.meshes, [&](const auto& m) { return resource_key(m.name) == name; });
        if (mesh == database.meshes.end() || mesh->positions.size() > 65536 || mesh->triangles.empty() ||
            mesh->triangles.size() > 131072 || mesh->texture_coordinates.size() != mesh->triangles.size() ||
            mesh->material_ids.size() != mesh->triangles.size())
            throw std::runtime_error("Missing or invalid selector mesh: " + name);
        if (sampler) {
            if (sampler->sample(0).positions.size() != mesh->positions.size())
                throw std::runtime_error("Menu HX/SKN vertex count mismatch: " + name);
        } else {
            // Unlike a race board the menu uses identity resource axes
            // (10035eb1), the HX pivot and 0.013 per axis (100347b5..1003480b,
            // 10034ab0). Do not centre it on the gameplay collision box.
            const auto& m = mesh->transform;
            if (const auto* scale = find_setting(geometry, "scale")) vector3(*scale);
            constexpr double preview_scale = .013f;
            board.reserve(mesh->positions.size());
            for (const auto& p : mesh->positions) {
                const auto row = [&](int i) {
                    return m[i] * p[0] + m[i+1] * p[1] + m[i+2] * p[2] + m[i+3];
                };
                board.push_back(dvec3(row(0), row(4), row(8)) * preview_scale);
            }
        }
        vertices.resize(mesh->positions.size());
        triangles = std::move(mesh->triangles);
        coordinates = std::move(mesh->texture_coordinates);
        for (const auto& uv : coordinates)
            for (float component : uv)
                if (std::abs(component) > 65536) throw std::runtime_error("Excessive selector UV: " + name);
        const MeshMaterials bindings(database, *mesh, list, 16);
        materials = std::move(mesh->material_ids);
        for (auto& id : materials) id = bindings.material_by_id.at(id);
        for (const auto* entry : bindings.entries) {
            auto& material = textures.emplace_back();
            if (!entry) continue;
            material.base.emplace(game, text(*entry, "texture"), pack);
            const auto map = environment_texture(*entry);
            if (!map.empty()) {
                material.reflection.emplace(game, map, pack);
                reflective = true;
            }
        }
    }

};
} // namespace

struct MenuModel::Data {
    std::optional<PoseSampler> sampler;
    Geometry geometry;
    dvec3 orientation, spin, offset;
    glm::dvec2 pivot;
    Lighting lighting;
    ArtPack pack;
    Surface surface;
    double cycles_per_second, first_seconds = 0, last_seconds = -1;
    bool frozen = false;

    Data(const Installation& game, const MenuSelectionControl& control, const ArtPack& art)
        : orientation(control.orientation), spin(control.rot_speed),
          offset(control.kind == "Board_Shower" ? board_offset() : dvec3(control.offset)),
          pivot(unproject(control)), lighting(game, control.kind == "Character_Shower", vec3(offset + dvec3(pivot, 0))),
          pack(art), surface(art.empty() ? 1 : 2), cycles_per_second((spin.z == 0 ? 0.3 : spin.z) * 0.5) {}

    std::optional<glm::mat3> pose(double seconds, double previous) {
        std::optional<glm::mat3> light_rotation;
        std::span<const dvec3> points = geometry.board;
        constexpr double pi = std::numbers::pi;
        glm::dquat rotation;
        if (sampler) {
            // 100102a6..1001037e: half-turns per second. Although the selector
            // also stores bone_speed, the clip phase follows the Z rate (or .3).
            const double phase = seconds * cycles_per_second;
            points = sampler->sample((phase - std::floor(phase)) * sampler->duration()).positions;
            auto xyz = [](dvec3 a) {
                return glm::angleAxis(a.x, dvec3(1, 0, 0)) * glm::angleAxis(a.y, dvec3(0, 1, 0)) *
                       glm::angleAxis(a.z, dvec3(0, 0, 1));
            };
            // Both Main_Menu editions, 1001034f..36f: the mesh takes the
            // newly advanced X but the Y and Z saved before this update.
            const auto base = xyz(orientation);
            const auto angles = spin * (pi * seconds);
            const auto prior = spin * (pi * previous);
            rotation = base * xyz({angles.x, prior.y, prior.z});
            // 1001040f..44d uses the new angles for lighting. Move only
            // the shading normals to that pose, not the reflective surface.
            if (prior.y != angles.y || prior.z != angles.z)
                light_rotation = bone::basis(glm::quat(base * xyz(angles) * glm::conjugate(rotation)));
        } else {
            // 10010d8f..10010e4c: the selected board spins on its long axis.
            // The ring speed describes slot changes, not the board's own spin.
            rotation = glm::angleAxis(pi * (5.0 / 13.0), dvec3(0, 0, 1)) *
                       glm::angleAxis(pi * 0.75 * seconds, dvec3(1, 0, 0));
        }
        // 1003272e: the rider's uniform scale is already in PoseSampler.
        for (std::size_t i = 0; i < points.size(); ++i) {
            const auto p = offset + rotation * (sampler ? points[i] * 1.2 : points[i]);
            if (!glm::all(glm::lessThanEqual(glm::abs(p), dvec3(100))))
                throw std::runtime_error("Selector vertex outside model space");
            geometry.vertices[i] = {vec3(p), vec3(0)};
        }
        return light_rotation;
    }

    void project() {
        auto& vertices = geometry.vertices;
        glm::dvec2 lo(std::numeric_limits<double>::max()), hi(-lo);
        for (auto& vertex : vertices) {
            const double depth = camera_distance + vertex.point.z;
            if (!(depth >= 0.1 && depth <= 100)) throw std::runtime_error("Selector vertex outside camera range");
            const auto pixel = page_center - (pivot + glm::dvec2(vertex.point)) * (focal / depth);
            lo = glm::min(lo, pixel);
            hi = glm::max(hi, pixel);
            vertex.point = {float(pixel.x), float(pixel.y), float(1 / depth)};
        }
        // Keep the authored projection unless the pose would obscure controls.
        const auto extent = glm::max(hi - lo, glm::dvec2(1));
        const glm::dvec2 room(right_edge - left_edge, bottom_edge - top_edge);
        const double zoom = std::min({1.0, (room.x - 2) / extent.x, (room.y - 2) / extent.y});
        const auto origin = glm::clamp(glm::dvec2(-left_edge, -top_edge) + (lo + hi) * (0.5 * (1 - zoom)),
                                       glm::dvec2(0) - lo * zoom, room - hi * zoom);
        const auto scale = surface.image.devicePixelRatio();
        for (auto& vertex : vertices) {
            vertex.point.x = float((vertex.point.x * zoom + origin.x) * scale);
            vertex.point.y = float((vertex.point.y * zoom + origin.y) * scale);
        }
    }

    void render(double seconds, bool reduce_motion) {
        if (seconds == last_seconds && frozen == reduce_motion) return;
        double elapsed = seconds, previous = seconds;
        if (sampler && !reduce_motion) {
            // The page clock can predate this rider. Selection resets both
            // phase and angles (10010650..688); a restarted clock does too.
            const bool restart = frozen || last_seconds < 0 || seconds < last_seconds;
            if (restart) first_seconds = seconds;
            elapsed = seconds - first_seconds;
            previous = restart ? 0 : last_seconds - first_seconds;
        }
        const auto light_rotation = pose(elapsed, previous);
        auto& vertices = geometry.vertices;
        const auto& triangles = geometry.triangles;
        surface.clear();
        // Area-weighted skin normals follow the animation across UV seams.
        for (const auto& [a, b, c] : triangles) {
            const auto normal = glm::cross(vertices[b].point - vertices[a].point, vertices[c].point - vertices[a].point);
            vertices[a].light += normal;
            vertices[b].light += normal;
            vertices[c].light += normal;
        }
        // Main_Menu 1003c098 and srCamera 10050185: reflect in eye
        // coordinates (-X,+Y,-Z) before projecting the articulated mesh.
        const auto eyeOffset = vec3(pivot, camera_distance);
        for (auto& vertex : vertices) {
            if (geometry.reflective) {
                const vec3 axes(-1, 1, -1);
                const auto eye = (vertex.point + eyeOffset) * axes;
                const auto normal = vertex.light * axes;
                const float length = glm::length(normal);
                const auto n = length > 0 ? normal / length : vec3(0, 0, -1);
                const auto d = glm::normalize(eye);
                const auto r = d - 2.f * glm::dot(d, n) * n;
                vertex.reflection = glm::vec2(.5f) + glm::vec2(r) / std::max(2.f * glm::length(r + vec3(0, 0, 1)), 1e-6f);
            }
            vertex.light = lighting.shade(light_rotation ? *light_rotation * vertex.light : vertex.light);
        }
        project();
        for (std::size_t i = 0; i < triangles.size(); ++i) {
            const auto [a, b, c] = triangles[i];
            surface.triangle(vertices[a], vertices[b], vertices[c], geometry.coordinates[i],
                             geometry.textures[geometry.materials[i]]);
        }
        last_seconds = seconds;
        frozen = reduce_motion;
    }
};

MenuModel::MenuModel(const Installation& game, const MenuSelectionControl& control, std::string_view character,
                     const ArtPack& pack)
    : data_(std::make_unique<Data>(game, control, pack)) {
    const auto path = std::string(character.substr(0, character.rfind('/') + 1)) + "menu_character_cnf.txt";
    const auto menu = read_settings(game.require(path));
    auto& sampler = data_->sampler.emplace(game, character, text(menu, "bone_file"));
    sampler.suppress_root_motion(); // 10032c5a constructs Frame with root suppression.
    const auto& skin = block(sampler.mesh_settings(), "skin");
    if (resource_key(text(menu, "skin_file")) != resource_key(text(skin, "skin_file")) ||
        text(menu, "skin_name_lod0") != text(skin, "skin_name_lod0"))
        throw std::runtime_error("Menu skin differs from player rig: " + path);
    const auto list = read_settings(game.require(text(menu, "mat_list")));
    data_->geometry.load(game, menu, block(list, "mat_list"), &sampler, pack);
}

MenuModel::MenuModel(const Installation& game, const MenuSelectionControl& control, const Settings& board,
                     const ArtPack& pack)
    : data_(std::make_unique<Data>(game, control, pack)) {
    set_board(game, board);
}
MenuModel::~MenuModel() = default;

void MenuModel::set_board(const Installation& game, const Settings& board) {
    // Swap only after the new menu-specific HX and materials have loaded.
    Geometry replacement;
    replacement.load(game, read_settings(game.require(text(board, "tri_file"))),
                     read_settings(game.require(text(board, "mat_file"))), nullptr, data_->pack);
    data_->geometry = std::move(replacement);
    data_->last_seconds = -1;
}

void MenuModel::draw(QPainter& painter, double seconds, bool reduce_motion) {
    // The first pose shows the rider's back and the underside of the board.
    // Freeze half a turn later so the rider and top graphic remain visible.
    if (reduce_motion)
        seconds = data_->sampler ? .5 / std::abs(data_->cycles_per_second) : 1.0 / .75;
    data_->render(seconds, reduce_motion);
    painter.drawImage(QPointF(left_edge, top_edge), data_->surface.image);
}
} // namespace boarder
