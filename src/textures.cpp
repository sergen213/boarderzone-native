#include "world.hpp"
#include "world_config.hpp"
#include "media.hpp"
#include "mesh_materials.hpp"
#include "surrender/hx.hpp"

#include <QImageReader>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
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

QImage resize_target(int width, int height) {
    // The same pixel budget as TGA decode also bounds the two-pass intermediate.
    if (std::size_t(width) * std::size_t(height) > 16 * 1024 * 1024)
        throw std::runtime_error("Resized texture exceeds the image budget");
    QImage image(width, height, QImage::Format_RGBA8888);
    if (image.isNull()) throw std::runtime_error("Cannot allocate resized texture");
    return image;
}

QImage halve_texture(const QImage& source, int width, int height) {
    // sr 10061b9a, 10062830: the exact two-axis half has its own box kernel.
    auto result = resize_target(width, height);
    for (int y = 0; y < height; ++y) {
        const auto* top = source.constScanLine(y * 2);
        const auto* bottom = source.constScanLine(y * 2 + 1);
        auto* row = result.scanLine(y);
        for (int x = 0; x < width; ++x)
            for (int c = 0; c < 4; ++c) {
                const int i = x * 8 + c;
                row[x * 4 + c] = std::uint8_t((unsigned(top[i]) + top[i + 4] + bottom[i] + bottom[i + 4] + 3) >> 2);
            }
    }
    return result;
}

std::uint8_t between_texels(std::uint8_t a, std::uint8_t b) {
    return std::uint8_t((a >> 1) + (b >> 1));
}

QImage double_texture(const QImage& source, int width, int height) {
    // sr 10062ab0 interleaves each original sample with independently halved
    // byte lanes. It leaves the final row pair unwritten; extend the edge.
    auto result = resize_target(width, height);
    for (int y = 0; y < source.height(); ++y) {
        const auto* pixels = source.constScanLine(y);
        auto* row = result.scanLine(y * 2);
        for (int x = 0; x < source.width() - 1; ++x) {
            for (int c = 0; c < 4; ++c) {
                const auto first = pixels[x * 4 + c];
                row[x * 8 + c] = first;
                row[x * 8 + c + 4] = between_texels(first, pixels[x * 4 + c + 4]);
            }
        }
        const auto* last = pixels + (source.width() - 1) * 4;
        std::copy_n(last, 4, row + width * 4 - 8);
        std::copy_n(last, 4, row + width * 4 - 4);
        if (y != 0) {
            const auto* previous = result.constScanLine(y * 2 - 2);
            auto* between = result.scanLine(y * 2 - 1);
            for (int i = 0; i < width * 4; ++i) between[i] = between_texels(previous[i], row[i]);
        }
    }
    std::copy_n(result.constScanLine(height - 2), width * 4, result.scanLine(height - 1));
    return result;
}

struct ResizeTap {
    int pixel;
    float weight;
};

std::uint8_t nearest_byte(double sum) {
    // The filtered copies store the sum as binary32 before FISTP.
    const float value = float(sum);
    const auto whole = unsigned(value);
    const float fraction = value - float(whole);
    return std::uint8_t(whole + (fraction > .5f || (fraction == .5f && (whole & 1))));
}

QImage filter_texture_axis(const QImage& source, int width, int height, bool horizontal) {
    auto result = resize_target(width, height);
    const int from = horizontal ? source.width() : source.height(), to = horizontal ? width : height;
    const double scale = double(to) / from;
    const double radius = scale < 1 ? 1 / scale : 1;
    // sr 10061bf0/10062150: positions are divided by the output scale.
    // Horizontal enlargement alone subtracts the half texel. File surfaces
    // repeat at their edges (10063730, 1005f590/1005f5e0).
    const double phase = horizontal && scale > 1 ? -.5 : .5;
    std::vector<ResizeTap> taps;
    taps.reserve(2 * std::size_t(std::max(from, to)));
    std::vector<std::size_t> ends;
    ends.reserve(std::size_t(to) + 1);
    ends.push_back(0);
    for (int i = 0; i < to; ++i) {
        const double center = i / scale + phase;
        const int first = int(std::floor(center - radius)), last = int(std::ceil(center + radius));
        double total = 0;
        for (int p = first; p <= last; ++p) {
            const double weight = (1 - std::abs(center - p) / radius) / radius;
            if (weight <= 0) continue;
            const int wrapped = p % from;
            taps.push_back({wrapped < 0 ? wrapped + from : wrapped, float(weight)});
            total += weight;
        }
        const float inverse = float(1 / total);
        for (std::size_t k = ends.back(); k < taps.size(); ++k) taps[k].weight *= inverse;
        ends.push_back(taps.size());
    }
    for (int y = 0; y < height; ++y) {
        auto* row = result.scanLine(y);
        for (int x = 0; x < width; ++x) {
            const int coordinate = horizontal ? x : y;
            std::array<double, 4> sum{};
            for (std::size_t k = ends[coordinate]; k < ends[coordinate + 1]; ++k) {
                const auto [pixel, weight] = taps[k];
                const auto* rgba = horizontal ? source.constScanLine(y) + pixel * 4
                                              : source.constScanLine(pixel) + x * 4;
                for (int c = 0; c < 4; ++c) {
                    const double product = double(rgba[c]) * weight;
                    // The original BGRA staging rounds A, R and G products
                    // to binary32 but accumulates B directly.
                    sum[c] += c == 2 ? product : float(product);
                }
            }
            for (int c = 0; c < 4; ++c) row[x * 4 + c] = nearest_byte(sum[c]);
        }
    }
    return result;
}

QImage resize_texture(const QImage& source, int width, int height) {
    if (std::int64_t(width) * 2 == source.width() && std::int64_t(height) * 2 == source.height())
        return halve_texture(source, width, height);
    if (width == std::int64_t(source.width()) * 2 && height == std::int64_t(source.height()) * 2)
        return double_texture(source, width, height);
    if (width == source.width()) return filter_texture_axis(source, width, height, false);
    // sr 100626a0: horizontal first, through an 8888 surface.
    auto horizontal = filter_texture_axis(source, width, source.height(), true);
    if (height == source.height()) return horizontal;
    return filter_texture_axis(horizontal, width, height, false);
}
} // namespace

TextureLibrary::TextureLibrary(const Installation& game, render::IRenderer& renderer, TextureChoice choice,
                               bool enable_mipmaps, bool smooth_mips, ArtPack art)
    : game_(game), renderer_(renderer), choice_(choice),
      filter_(!enable_mipmaps ? render::Filter::Linear :
              smooth_mips ? render::Filter::Trilinear : render::Filter::BilinearMip),
      art_(std::move(art)) {}

render::MipFilter TextureLibrary::mesh_filter(const Settings& settings) const {
    // HMG 10012a23: both the handler and the material must request mips.
    // Linear here means use the texture sampler; None forces level zero
    // even if another mesh uses the same cached image with mipmapping.
    return filter_ != render::Filter::Linear && mesh_mipmaps(settings)
        ? render::MipFilter::Linear : render::MipFilter::None;
}

TextureLibrary::Entry& TextureLibrary::cached(const TextureFile& file, TexturePrecision precision, std::array<int, 2> extent) {
    constexpr std::array<int, 2> inherit{};
    const auto name = std::string_view(file.first);
    const auto normalize = [&](std::array<int, 2> source_extent) {
        for (std::size_t axis = 0; axis < extent.size(); ++axis)
            if (extent[axis] == source_extent[axis]) extent[axis] = 0;
    };
    if (extent != inherit) {
        const auto first = cache_.lower_bound(CacheKey{name, TexturePrecision::full, inherit});
        if (first != cache_.end() && std::get<0>(first->first) == name) normalize(first->second.source_extent);
    }
    if (const auto it = cache_.find(CacheKey{name, precision, extent}); it != cache_.end()) return it->second;
    auto image = load_image(file, extent == inherit ? precision : TexturePrecision::full);
    const std::array source_extent{image.width(), image.height()};
    if (extent != inherit) {
        normalize(source_extent);
        if (extent != inherit)
            image = resize_texture(image, extent[0] ? extent[0] : source_extent[0], extent[1] ? extent[1] : source_extent[1]);
        if (precision != TexturePrecision::full) {
            auto* pixel = image.bits();
            const auto* end = pixel + image.sizeInBytes();
            for (; pixel != end; pixel += 4) reduce_color(pixel, precision);
        }
    }
    return cache_.emplace(CacheKey{name, precision, extent}, Entry{std::move(image), source_extent}).first->second;
}

void TextureLibrary::release_sources(bool keep_art_pack) {
    cutouts_.clear();
    cache_.clear();
    if (!keep_art_pack) art_ = {};
}

std::vector<std::string> TextureLibrary::take_art_pack_resources() && {
    release_sources(false);
    std::vector<std::string> resources;
    resources.reserve(art_cache_.size());
    while (!art_cache_.empty()) {
        auto item = art_cache_.extract(art_cache_.begin());
        if (std::ranges::any_of(item.mapped(), [](auto handle) { return handle && *handle; }))
            resources.push_back(std::move(item.key()));
    }
    return resources;
}

const QImage& TextureLibrary::image(std::string_view game_path, std::string_view format) {
    const auto precision = texture_precision(format, choice_.depth != TextureDepth::true_color);
    return cached(texture_file(game_, game_path, choice_), precision).image;
}

render::TextureHandle TextureLibrary::texture(std::string_view game_path, std::string_view format,
                                               std::array<int, 2> extent, bool mipmaps, render::MipRounding rounding,
                                               bool cutout) {
    // Resolve the required game asset even when its visual replacement exists.
    const auto& file = texture_file(game_, game_path, choice_);
    // HMG 100127ef / 10012798: automatic depth conversion only applies
    // without extent overrides. Explicit 565/4444/1555 still apply.
    const auto precision = texture_precision(format, extent == std::array<int, 2>{} && choice_.depth != TextureDepth::true_color);
    // HMG US 10012405 / EU 100123c3 includes the mip request in the texture key.
    // When global mips are off both requests use the same base-only upload.
    const bool use_mips = mipmaps && filter_ != render::Filter::Linear;
    const auto variant = use_mips ? 1 + static_cast<std::size_t>(rounding) : 0;
    render::TextureHandle handle = 0;
    if (!art_.empty()) {
        // Look up the material path before resolution/depth substitution (even
        // a JPG can resolve to a TGA). Keep authored UVs but not the low-res size.
        auto key = resource_key(game_path);
        if (const auto bytes = art_.find(key); !bytes.empty()) {
            auto& replacement = art_cache_[std::move(key)][variant];
            if (!replacement) {
                // Both backends consume the RGBA span during createTexture.
                // Don't retain a full course of decoded high-resolution images.
                const auto pixels = QImage::fromData(bytes.data(), int(bytes.size())).convertToFormat(QImage::Format_RGBA8888);
                replacement = pixels.isNull() ? 0 : upload(pixels, file.first, use_mips, rounding);
            }
            handle = *replacement;
        }
    }
    if (!handle) {
        auto& entry = cached(file, precision, extent);
        auto& original = entry.handles[variant];
        if (!original) original = upload(entry.image, file.first, use_mips, rounding);
        if (!original) throw std::runtime_error("Cannot upload texture: " + file.first);
        handle = original;
    }
    if (cutout) cutouts_.try_emplace(handle, &file, precision, extent);
    return handle;
}

render::TextureHandle TextureLibrary::upload(const QImage& pixels, const std::string& name, bool use_mips,
                                             render::MipRounding rounding) {
    render::TextureDesc desc;
    desc.debugName = name;
    desc.width = static_cast<std::uint32_t>(pixels.width());
    desc.height = static_cast<std::uint32_t>(pixels.height());
    desc.pixels = {pixels.constBits(), static_cast<std::size_t>(pixels.sizeInBytes())};
    // SurRender's texture copy uses minify for successive exact half sizes.
    desc.mipRounding = use_mips ? rounding : render::MipRounding::UpForExactHalves;
    desc.filter = use_mips ? filter_ : render::Filter::Linear;
    desc.generateMips = use_mips;
    // Never filter across the opposite edge of a separate panorama panel.
    if (name.contains("/bgr/")) desc.wrapU = desc.wrapV = render::Wrap::Clamp;
    return renderer_.createTexture(desc);
}

void TextureLibrary::load_coverage(LightOcclusion& occlusion) {
    if (!occlusion.enabled) return;
    // Lamps and the sun probe the original alpha, including format reduction.
    // Resampling a mask for display can otherwise turn holes into blockers.
    for (const auto& [handle, source] : cutouts_) {
        const auto& pixels = cached(*source.file, source.precision, source.extent).image;
        occlusion.cutout(handle, pixels.width(), pixels.height(), pixels.constBits());
    }
}

void ReflectionPass::submit(render::IRenderer& renderer, const render::DrawItem& base, float opacity_scale) const {
    // HMG_3DE 10013786: shader 0100a033. Classic reflections do not inherit
    // the base tint. Enhanced fading scales the additive contribution itself.
    render::DrawItem pass;
    pass.mesh = base.mesh;
    pass.firstIndex = base.firstIndex;
    pass.indexCount = base.indexCount;
    pass.model = base.model;
    pass.sortDepth = base.sortDepth;
    pass.material.cull = base.material.cull;
    pass.material.baseTexture = texture;
    pass.material.mipFilter = base.material.mipFilter;
    pass.material.coordinates = coordinates;
    pass.material.color = glm::vec4(opacity_scale);
    pass.material.blend = render::BlendMode::Sum;
    pass.material.depthWrite = pass.material.lit = false;
    pass.material.fog = render::FogMode::None;
    renderer.draw(pass);
}

MeshSurface mesh_surface(TextureLibrary& textures, const Settings* settings, bool two_sided, bool alpha_weighted_mips) {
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
        if (!map.empty()) surface.reflection.texture = textures.texture(map, mesh_texture_format(*settings, true));
    } else {
        throw std::runtime_error("Unknown mesh material type: " + type);
    }
    // M 1000fe70: mesh materials don't parse Memory_Texture_Config's
    // emissive_coeff etc. The visual LOD supplies its own Coeff_Info.
    material.mipFilter = textures.mesh_filter(*settings);
    const bool weighted = alpha_weighted_mips && material.mipFilter != render::MipFilter::None &&
                          (material.blend == render::BlendMode::AlphaCoverage || material.blend == render::BlendMode::AlphaBlend);
    const auto rounding = weighted ? render::MipRounding::AlphaWeighted : render::MipRounding::UpForExactHalves;
    material.baseTexture = textures.texture(text(*settings, type == "additive" ? "additive_texture" : "texture"),
                                            mesh_texture_format(*settings), {}, true, rounding, test && material.depthWrite);
    return surface;
}

namespace {
const Setting* sky_field(const Settings& settings, std::string_view name) {
    for (auto it = settings.rbegin(); it != settings.rend(); ++it)
        if (it->name == name) return &*it;
    return nullptr;
}

std::string sky_text(const Settings& settings, std::string_view name, const char* fallback) {
    if (const auto* field = sky_field(settings, name)) return text(*field);
    return fallback;
}

bool sky_flag(const Settings& settings, std::string_view name) {
    const auto* field = sky_field(settings, name);
    return field && number(*field) != 0;
}

enum class SkyType { Other, Normal, Transparent, Additive };

SkyType sky_type(std::string_view name) {
    if (name == "normal") return SkyType::Normal;
    if (name == "transparent") return SkyType::Transparent;
    if (name == "additive") return SkyType::Additive;
    return SkyType::Other;
}

// Preserve word equality independently of texture identity: sr 10044540..46
// keeps polygon shaders only when their words differ. In that case G's
// pass-wide override cannot reach them (sr 1004a640, 10046bdc).
constexpr std::uint32_t default_shader = 0x0100241b;
constexpr std::uint32_t depth_write = 0x000008, depth_always = 7;
constexpr std::uint32_t distance_fog = 0x000100, alternate_fog = 0x000200;
constexpr std::uint32_t sample_texture = 0x008000, alpha_test = 0x800000;

std::uint32_t imported_sky_shader(const Settings* material, SkyType type, bool texturing) {
    // HMG US 100132c0 / EU 10013270 builds the material's primary descriptor.
    std::uint32_t shader = default_shader;
    if (!material) return shader;
    switch (type) {
    case SkyType::Normal: shader |= sample_texture; break;
    case SkyType::Transparent: shader = (shader & 0xffffdfb7) | 0xc0a0; break;
    case SkyType::Additive: shader = (shader & 0xffffb337) | 0xa020; break;
    case SkyType::Other: break;
    }
    if (sky_flag(*material, "overlay")) shader |= depth_always;
    if (sky_flag(*material, "alpha_test")) shader |= alpha_test | depth_write;
    return texturing ? shader : shader & ~sample_texture;
}

std::uint32_t sky_pass_shader(SkyType type, bool texturing, bool fog) {
    // G 1004dd08..1004ddc4 selects a pass-zero replacement from the cube's
    // own type. The imported material's type still selects its texture.
    std::uint32_t shader = default_shader;
    switch (type) {
    case SkyType::Normal: shader = (shader & 0xfffff3ff) | 0x800f; break;
    case SkyType::Transparent: shader = (shader & 0xffffd3b7) | 0xc0a0; break;
    case SkyType::Additive: shader = (shader & 0xffffb337) | 0xa020; break;
    case SkyType::Other: break;
    }
    if (!texturing) shader &= ~sample_texture;
    if (fog) shader = (shader & ~alternate_fog) | distance_fog;
    return shader & ~depth_write;
}

render::Material sky_material(std::uint32_t shader) {
    render::Material result;
    result.lit = false;
    result.fog = shader & distance_fog ? render::FogMode::DistanceOnly : render::FogMode::None;
    result.depthTest = (shader & depth_always) != depth_always;
    result.depthWrite = (shader & depth_write) != 0;
    result.cull = render::CullMode::None;
    const bool tested = (shader & alpha_test) != 0;
    result.alphaRef = std::numeric_limits<float>::min();
    switch ((shader >> 5) & 7) { // Destination blend factor.
    case 0: result.blend = tested ? render::BlendMode::AlphaTest : render::BlendMode::Opaque; break;
    case 1: result.blend = tested ? render::BlendMode::SumCoverage : render::BlendMode::Sum; break;
    case 5: result.blend = tested ? render::BlendMode::AlphaCoverage : render::BlendMode::AlphaBlend; break;
    }
    return result;
}

struct SkyPanel {
    const Settings* material;
    SkyType type;
    std::uint32_t shader;
    std::vector<render::Vertex> vertices;
};
} // namespace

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
    const auto cube = read_settings(source.game.require(sky_text(environment, "env_cube_file", "day_cube.txt")));
    const auto materials = read_settings(source.game.require(sky_text(environment, "env_cube_mat", "not_defined")));
    const auto database = surrender::load_hx(source.game.require(sky_text(cube, "hx_file", "not_defined")));
    const TrimeshSlots cube_models(cube);
    const auto& name = cube_models.models[cube_models.first_visual()];
    const auto mesh = std::ranges::find(database.meshes, name, &surrender::Mesh::name);
    if (mesh == database.meshes.end() || mesh->triangles.empty() ||
        mesh->texture_coordinates.size() != mesh->triangles.size() ||
        mesh->material_ids.size() != mesh->triangles.size()) {
        throw std::runtime_error("Missing or incomplete environment mesh: " + name);
    }

    const MeshMaterials bindings(database, *mesh, materials, 64);
    const auto* scale_field = sky_field(cube, "scale");
    const auto scale = scale_field ? vector3(*scale_field) : glm::vec3(.01f);
    std::map<std::uint32_t, SkyPanel> panels;
    for (const auto& [id, slot] : bindings.material_by_id) {
        const auto* material = bindings.entries[slot];
        const auto type = material ? sky_type(sky_text(*material, "material_type", "normal")) : SkyType::Other;
        panels.emplace(id, SkyPanel{material, type, imported_sky_shader(material, type, scene.enable_texturing), {}});
    }
    for (std::size_t face = 0; face < mesh->triangles.size(); ++face) {
        auto& vertices = panels.at(mesh->material_ids[face]).vertices;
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

    const auto first_shader = panels.begin()->second.shader;
    const bool uniform = std::ranges::all_of(panels, [first_shader](const auto& entry) {
        return entry.second.shader == first_shader;
    });
    const auto pass = sky_pass_shader(sky_type(sky_text(environment, "type", "normal")),
                                      scene.enable_texturing, scene.lighting.fogEnd > scene.lighting.fogStart);
    scene.sky.reserve(scene.sky.size() + panels.size());
    std::vector<std::uint32_t> occlusion_indices;
    double radius_squared = 0;
    for (const auto& entry : panels) {
        const auto& panel = entry.second;
        const auto shader = uniform ? pass : panel.shader;
        render::DrawItem draw;
        draw.material = sky_material(shader);
        render::MeshDesc desc;
        desc.vertices = panel.vertices;
        desc.debugName = name;
        if (panel.material && panel.type != SkyType::Other && (shader & sample_texture)) {
            const auto& material = *panel.material;
            const auto texture = sky_text(material, panel.type == SkyType::Additive ? "additive_texture" : "texture",
                                          "not_defined");
            const std::array extent{authored_texture_extent(material, "tex_width"),
                                    authored_texture_extent(material, "tex_height")};
            const bool mipmaps = mesh_mipmaps(material);
            const bool cutout = scene.occlusion.enabled && draw.material.depthWrite && (shader & alpha_test);
            draw.material.baseTexture = source.textures.texture(texture, mesh_texture_format(material), extent, mipmaps,
                                                                render::MipRounding::UpForExactHalves, cutout);
            if (!mipmaps) draw.material.mipFilter = render::MipFilter::None;
            desc.debugName = texture;
        }
        draw.mesh = source.renderer.createMesh(desc);
        if (!draw.mesh) throw std::runtime_error("Cannot upload environment panel: " + desc.debugName);
        if (draw.material.depthWrite) {
            for (const auto& vertex : panel.vertices) {
                const glm::dvec3 position(vertex.position);
                radius_squared = std::max(radius_squared, glm::dot(position, position));
            }
            if (scene.occlusion.enabled) {
                // The GPU uses non-indexed triangles; the CPU ray tests
                // borrow the same positions and explicit triangle indices.
                const auto size = panel.vertices.size();
                if (const auto previous = occlusion_indices.size(); previous < size) {
                    occlusion_indices.resize(size);
                    std::iota(occlusion_indices.begin() + previous, occlusion_indices.end(), std::uint32_t(previous));
                }
                const bool cutout = (shader & alpha_test) && draw.material.baseTexture;
                scene.occlusion.mesh(draw.mesh, panel.vertices, std::span(occlusion_indices).first(size), cutout);
            }
        }
        scene.sky.push_back(draw);
    }
    scene.sky_radius = radius_squared > 0
        ? std::nextafter(float(std::sqrt(radius_squared)), std::numeric_limits<float>::infinity())
        : 0;
}
} // namespace boarder
