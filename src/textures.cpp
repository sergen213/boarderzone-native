#include "world.hpp"
#include "world_config.hpp"
#include "media.hpp"
#include "mesh_materials.hpp"
#include "surrender/hx.hpp"

#include <QImageReader>

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace boarder {
namespace {

QImage load_image(const TextureFile& file, TexturePrecision precision) {
    const auto& [name, path] = file;
    QImage image;
    if (has_targa_extension(name)) {
        decode_tga(path, [&](int width, int height) -> std::span<std::uint8_t> {
            image = QImage(width, height, QImage::Format_RGBA8888);
            if (image.isNull()) throw std::runtime_error("Cannot allocate texture: " + name);
            return {image.bits(), static_cast<std::size_t>(image.sizeInBytes())};
        }, precision);
    } else if (name.ends_with(".jpg") || name.ends_with(".jpeg")) {
        QImageReader reader(QString::fromStdString(path.string()), "jpeg");
        reader.setAutoDetectImageFormat(false);
        image = reader.read().convertToFormat(QImage::Format_RGBA8888);
        if (image.isNull()) throw std::runtime_error("Cannot decode " + name + ": " + reader.errorString().toStdString());
        precision = source_precision(precision, 24);
        if (precision != TexturePrecision::full) {
            auto* pixel = image.bits();
            const auto* end = pixel + image.sizeInBytes();
            for (; pixel != end; pixel += 4) reduce_color(pixel, precision);
        }
    } else {
        throw std::runtime_error("Unsupported texture: " + name);
    }
    return image;
}
} // namespace

TextureLibrary::TextureLibrary(const Installation& game, render::IRenderer& renderer, TextureChoice choice)
    : game_(game), renderer_(renderer), choice_(choice) {}

TextureLibrary::Entry& TextureLibrary::cached(const TextureFile& file, std::string_view format) {
    const auto precision = texture_precision(format, choice_.depth != TextureDepth::true_color);
    const auto key = std::pair(std::string_view(file.first), precision);
    if (const auto it = cache_.find(key); it != cache_.end()) return it->second;
    return cache_.emplace(key, Entry{load_image(file, precision)}).first->second;
}

const QImage& TextureLibrary::image(std::string_view game_path) {
    return cached(texture_file(game_, game_path, choice_), {}).image;
}

render::TextureHandle TextureLibrary::texture(std::string_view game_path, std::string_view format) {
    const auto& file = texture_file(game_, game_path, choice_);
    auto& entry = cached(file, format);
    if (entry.handle) return entry.handle;
    const auto& name = file.first;
    const auto& pixels = entry.image;
    render::TextureDesc desc;
    desc.debugName = name;
    desc.width = static_cast<std::uint32_t>(pixels.width());
    desc.height = static_cast<std::uint32_t>(pixels.height());
    desc.pixels = {pixels.constBits(), static_cast<std::size_t>(pixels.sizeInBytes())};
    // SurRender's texture copy uses minify for successive exact half sizes.
    desc.mipRounding = render::MipRounding::UpForExactHalves;
    if (name.contains("/bgr/")) {
        // The supplied environment materials disable mipmaps. Never filter
        // across the opposite edge of one of the separate panorama panels.
        desc.generateMips = false;
        desc.filter = render::Filter::Linear;
        desc.wrapU = desc.wrapV = render::Wrap::Clamp;
    }
    const auto handle = renderer_.createTexture(desc);
    if (!handle) throw std::runtime_error("Cannot upload texture: " + name);
    entry.handle = handle;
    return handle;
}

void TextureLibrary::load_coverage(LightOcclusion& occlusion) const {
    if (!occlusion.enabled) return;
    for (const auto& [key, entry] : cache_) {
        if (!cutouts_.contains(entry.handle)) continue;
        occlusion.cutout(entry.handle, entry.image.width(), entry.image.height(), entry.image.constBits());
    }
}

void ReflectionPass::submit(render::IRenderer& renderer, const render::DrawItem& base) const {
    // HMG_3DE 10013786: shader 0100a033. Ghost opacity affects only the
    // first pass. Reuse its geometry, not its tint, lights or depth writes.
    render::DrawItem pass;
    pass.mesh = base.mesh;
    pass.firstIndex = base.firstIndex;
    pass.indexCount = base.indexCount;
    pass.model = base.model;
    pass.sortDepth = base.sortDepth;
    pass.material.cull = base.material.cull;
    pass.material.baseTexture = texture;
    pass.material.coordinates = coordinates;
    pass.material.blend = render::BlendMode::Sum;
    pass.material.depthWrite = pass.material.lit = false;
    pass.material.fog = render::FogMode::None;
    renderer.draw(pass);
}

MeshSurface mesh_surface(TextureLibrary& textures, const Settings* settings, bool two_sided) {
    MeshSurface surface;
    auto& material = surface.base;
    if (two_sided) material.cull = render::CullMode::None;
    if (!settings) {
        // srVertexPipe::setMaterial(null) selects srInit's untextured
        // material (sr.dll 10034708, 1001dc75, 1003d180).
        material.lightScale = {.2f, .8f};
        return surface;
    }
    auto type = text(*settings, "material_type", "normal");
    for (auto& c : type)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    const bool test = number(*settings, "alpha_test", 0) != 0;
    if (type == "transparent") {
        // HMG_3DE 100138bf and 100137c6 retain blending when alpha testing
        // is enabled. Both GL 10002686 and DX7 10009516 reject only zero.
        material.blend = test ? render::BlendMode::AlphaCoverage : render::BlendMode::AlphaBlend;
        material.depthWrite = test;
    } else if (type == "additive") {
        material.blend = render::BlendMode::Sum;
        material.depthWrite = material.lit = false;
        if (number(*settings, "additive_envmap", 0) != 0)
            material.coordinates = render::TextureCoordinates::EyeSphere;
    } else if (type == "normal") {
        if (test) {
            material.blend = render::BlendMode::AlphaTest;
            material.alphaRef = std::numeric_limits<float>::min();
        }
        const auto map = environment_texture(*settings);
        if (!map.empty()) surface.reflection.texture = textures.texture(map);
    } else {
        throw std::runtime_error("Unknown mesh material type: " + type);
    }
    // M 1000fe70: mesh materials don't parse Memory_Texture_Config's
    // emissive_coeff etc. The visual LOD supplies its own Coeff_Info.
    material.baseTexture = textures.texture(text(*settings, type == "additive" ? "additive_texture" : "texture"));
    if (test && material.depthWrite) textures.mark_cutout(material.baseTexture);
    return surface;
}

void SkyPerspective::read(const std::vector<Setting>& environment) {
    // G US 100dbb90 / EU 100dbaf0: signed scale, zero when omitted.
    distance_ = 0;
    for (const auto& field : environment)
        if (field.name == "persp_scale") distance_ = 200.f * number(field);
}

glm::vec3 SkyPerspective::center(glm::vec3 eye) const {
    if (distance_ == 0) return eye;
    // G 1004dfc0 (both): fixed world coordinates, not course dimensions.
    // Z rounds before scaling, Y and Z round after scaling; X stays wide.
    const double x = (double(eye.x) - 550) * (1.f / 300);
    const double y = (double(eye.y) - 1250) * (1.f / 2500);
    const float z = float((double(eye.z) - 650) * (1.f / 1300));
    return {float(eye.x - x * distance_), eye.y - float(y * distance_), eye.z - z * distance_};
}

void build_sky(const CourseSource& source, CourseScene& scene) {
    const auto& environment = block(source.level, "Environment_Cube");
    scene.sky_perspective.read(environment);
    const auto cube = read_settings(source.game.require(text(environment, "env_cube_file")));
    const auto materials = read_settings(source.game.require(text(environment, "env_cube_mat")));
    const auto database = surrender::load_hx(source.game.require(text(cube, "hx_file")));
    const auto name = text(cube, "hx_mesh_name_lod0");
    const auto mesh = std::ranges::find(database.meshes, name, &surrender::Mesh::name);
    if (mesh == database.meshes.end() || mesh->triangles.empty() ||
        mesh->texture_coordinates.size() != mesh->triangles.size() ||
        mesh->material_ids.size() != mesh->triangles.size()) {
        throw std::runtime_error("Missing or incomplete environment mesh: " + name);
    }

    const MeshMaterials bindings(database, *mesh, materials, 64);
    const auto scale = vector3(cube, "scale");
    std::map<std::uint32_t, std::vector<render::Vertex>> panels;
    for (std::size_t face = 0; face < mesh->triangles.size(); ++face) {
        auto& vertices = panels[mesh->material_ids[face]];
        const auto& uv = mesh->texture_coordinates[face];
        for (std::size_t corner = 0; corner < 3; ++corner) {
            const auto& p = mesh->positions.at(mesh->triangles[face][corner]);
            // The four front panels are on HX +Y and the top panel on HX +Z.
            // HX V increases up; the renderer accepts top-down textures.
            auto& vertex = vertices.emplace_back();
            vertex.position = source.model_axes.position(*mesh, p, scale);
            vertex.uv0 = {uv[2 * corner], 1.0f - uv[2 * corner + 1]};
        }
    }

    for (const auto& [id, vertices] : panels) {
        const auto* material = bindings.find(id);
        if (!material) throw std::runtime_error("Missing environment material ID: " + std::to_string(id));
        const auto texture = text(*material, "texture");
        render::DrawItem draw;
        draw.material.baseTexture = source.textures.texture(texture);
        draw.material.lit = false;
        draw.material.fog = render::FogMode::DistanceOnly; // G 1004dd91
        draw.material.depthTest = draw.material.depthWrite = false;
        draw.material.cull = render::CullMode::None;
        draw.model = glm::mat4(1.0f);
        render::MeshDesc desc;
        desc.vertices = vertices;
        desc.debugName = texture;
        draw.mesh = source.renderer.createMesh(desc);
        if (!draw.mesh) throw std::runtime_error("Cannot upload environment panel: " + texture);
        scene.sky.push_back(draw);
    }
}
} // namespace boarder
