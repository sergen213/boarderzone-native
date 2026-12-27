#include "menu_art.hpp"
#include "media.hpp"
#include "surrender/hx.hpp"
#include "world_config.hpp"
#include <QWidget>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace boarder {
namespace {
QImage menu_texture(const Installation& game, const std::string& key, int limit) {
    QImage image;
    decode_tga(game.require(key), [&](int width, int height) -> std::span<std::uint8_t> {
        if (width > limit || height > limit) throw std::runtime_error("Oversized menu texture: " + key);
        image = QImage(width, height, QImage::Format_RGBA8888);
        if (image.isNull()) throw std::runtime_error("Cannot allocate menu texture: " + key);
        return {image.bits(), static_cast<std::size_t>(image.sizeInBytes())};
    });
    return image;
}
float cross(glm::vec2 a, glm::vec2 b) { return a.x * b.y - a.y * b.x; }
// Static planes use their HX transform. A VUE track replaces it, rather
// than translating it a second time. Hit testing uses the baked bounds.
MenuSprite bake(const surrender::Mesh& mesh, const std::map<std::uint32_t, QImage>& textures,
                const QImage& replacement, bool animated) {
    const auto count = mesh.triangles.size();
    if (!count || count > 256 || count != mesh.texture_coordinates.size() ||
        (replacement.isNull() && count != mesh.material_ids.size()))
        throw std::runtime_error("Invalid menu sprite: " + mesh.name);
    const auto screen = [&](const surrender::Position& v) {
        if (animated) return glm::vec2(v[0], -v[2]);
        const auto& m = mesh.transform;
        return glm::vec2(m[0]*v[0] + m[1]*v[1] + m[2]*v[2] + m[3],
                        -(m[8]*v[0] + m[9]*v[1] + m[10]*v[2] + m[11]));
    };
    glm::vec2 lo(2048), hi(-2048);
    for (const auto& vertex : mesh.positions) {
        const auto point = screen(vertex);
        if (std::abs(point.x) > 2048 || std::abs(point.y) > 2048) throw std::runtime_error("Oversized menu plane");
        lo = glm::min(lo, point);
        hi = glm::max(hi, point);
    }
    const glm::ivec2 size(glm::ceil(hi - lo));
    if (size.x < 1 || size.y < 1 || size.x > 2048 || size.y > 2048) throw std::runtime_error("Invalid menu plane bounds");
    QImage image(size.x, size.y, QImage::Format_ARGB32);
    if (image.isNull()) throw std::runtime_error("Cannot allocate menu panel");
    image.fill(Qt::transparent);
    for (std::size_t face = 0; face < count; ++face) {
        const auto& source = replacement.isNull() ? textures.at(mesh.material_ids[face]) : replacement;
        const auto& uv = mesh.texture_coordinates[face];
        auto point = [&](int corner) {
            const auto& p = mesh.positions.at(mesh.triangles[face][corner]);
            return screen(p) - lo;
        };
        const auto a = point(0), b = point(1), c = point(2);
        const auto area = cross(b - a, c - a);
        if (std::abs(area) < 0.00001f) continue;
        const glm::ivec2 start(glm::min(a, glm::min(b, c)));
        const glm::ivec2 end(glm::ceil(glm::max(a, glm::max(b, c))));
        for (int y = start.y; y < end.y; ++y) {
            auto* row = reinterpret_cast<QRgb*>(image.scanLine(y));
            for (int x = start.x; x < end.x; ++x) {
                const glm::vec2 pixel(x + 0.5f, y + 0.5f);
                const float v = cross(pixel - a, c - a) / area;
                const float w = cross(b - a, pixel - a) / area;
                const float u = 1 - v - w;
                if (std::min({u, v, w}) < -0.00001f) continue;
                const float s = u * uv[0] + v * uv[2] + w * uv[4];
                const float t = u * uv[1] + v * uv[3] + w * uv[5];
                row[x] = source.pixel(std::min(int(std::clamp(s, 0.f, 1.f) * source.width()), source.width() - 1),
                                      std::min(int(std::clamp(1 - t, 0.f, 1.f) * source.height()), source.height() - 1));
            }
        }
    }
    return {std::move(image), {lo.x, lo.y}};
}
} // namespace

MenuMoviePlane load_menu_sprites(MenuSprites& output, const Installation& game, const std::string& name,
                                 std::string_view plate_texture, std::string_view only_mesh) {
    MenuMoviePlane movie;
    const auto base = "data/main_menu/" + name;
    // Track_Plate uses a placeholder binding, Logo_Plate has no face
    // materials. The selected course or board supplies the whole surface.
    const auto replacement = plate_texture.empty() ? QImage{} : menu_texture(game, std::string(plate_texture), 1024);
    const auto materials = plate_texture.empty() ? read_settings(game.require(base + ".txt")) : Settings{};
    const auto database = surrender::load_hx(game.require(base + ".hx"));
    if (database.meshes.size() > 32 || database.material_names.size() > 32)
        throw std::runtime_error("Oversized menu template: " + name);
    // Dialog.hx also contains editor planes with unbound materials.
    const auto selected = only_mesh.empty() ? database.meshes.end() :
        std::ranges::find_if(database.meshes, [&](const auto& mesh) { return resource_key(mesh.name) == only_mesh; });
    if (!only_mesh.empty() && selected == database.meshes.end())
        throw std::runtime_error("Missing menu plane: " + std::string(only_mesh));
    std::map<std::uint32_t, QImage> textures;
    for (const auto& mesh : database.meshes) {
        if (!only_mesh.empty() && &mesh != &*selected) continue;
        // The List_Plain exporter left unused blackbar materials in the HX.
        // Only face references on rendered planes need texture bindings.
        if (plate_texture.empty()) for (const auto id : mesh.material_ids) {
            if (textures.contains(id)) continue;
            const auto& label = database.material_names.at(id);
            const auto binding = std::ranges::find_if(materials, [&](const Setting& entry) {
                return entry.name == "material" && resource_key(text(entry.children, "material_name")) == label;
            });
            if (binding == materials.end()) throw std::runtime_error("Missing menu material: " + label);
            textures.emplace(id, menu_texture(game, text(binding->children, "texture"), 1024));
        }
        const auto key = resource_key(mesh.name);
        if (key.starts_with("anim_")) {
            // Main_Menu 10022693 replaces texture slot zero. All six movie
            // templates use the same two-triangle, upright rectangle.
            if (!movie.mesh.empty() || mesh.positions.size() != 4 || mesh.texture_coordinates.size() != 2)
                throw std::runtime_error("Unsupported movie plane: " + key);
            const auto& top_right = mesh.positions[0];
            const auto& bottom_left = mesh.positions[2];
            const auto& uv = mesh.texture_coordinates[0];
            movie.mesh = key;
            movie.bounds = QRectF(QPointF(bottom_left[0], -top_right[2]), QPointF(top_right[0], -bottom_left[2]));
            movie.uv = QRectF(QPointF(uv[0], 1 - uv[5]), QPointF(uv[4], 1 - uv[1]));
            if (!movie.bounds.isValid() || !movie.uv.isValid() || !QRectF(0, 0, 1, 1).contains(movie.uv))
                throw std::runtime_error("Invalid movie rectangle: " + key);
            continue;
        }
        if (!output.emplace(key, bake(mesh, textures, replacement, name.starts_with("templates/"))).second)
            throw std::runtime_error("Duplicate menu plane: " + key);
    }
    return movie;
}

MenuFilm::MenuFilm(const fs::path& file, QWidget* viewer)
    : movie_(file, HmsMovie::Playback::menu),
      image_(movie_.width(), movie_.height(), QImage::Format_RGBA8888) {
    if (image_.isNull()) throw std::runtime_error("Cannot allocate menu movie texture");
    image_.fill(Qt::black);
    // Main_Menu 1001c080: one step per 40 ms, even for error.hms.
    timer_.setTimerType(Qt::PreciseTimer);
    timer_.setInterval(40);
    QObject::connect(&timer_, &QTimer::timeout, [this] { advance(); });
    observe(viewer);
}

void MenuFilm::observe(QWidget* viewer) {
    QObject::connect(&timer_, &QTimer::timeout, viewer, [this, viewer] {
        if (changed_) viewer->update();
    });
}

void MenuFilm::advance() {
    try {
        changed_ = movie_.next({image_.bits(), std::size_t(image_.sizeInBytes())});
        ++steps_;
    } catch (const std::runtime_error& error) {
        timer_.stop();
        image_.fill(QColor(46, 76, 96));
        changed_ = true;
        error_ = QString::fromUtf8(error.what());
    }
}

void MenuFilm::play(bool animated) {
    if (animated && error_.isEmpty()) {
        if (!timer_.isActive()) timer_.start();
    } else {
        timer_.stop();
        // A still capture or reduced motion should show an actual image,
        // not the blank texture or initial header-only decoder step.
        while (steps_ < 2 && error_.isEmpty()) advance();
    }
}

void MenuFilm::draw(QPainter& painter, const MenuMoviePlane& plane, QPointF position) const {
    const auto& uv = plane.uv;
    painter.drawImage(plane.bounds.translated(position), image_,
                      QRectF(uv.x() * image_.width(), uv.y() * image_.height(),
                             uv.width() * image_.width(), uv.height() * image_.height()));
    if (!error_.isEmpty()) {
        painter.save();
        // Keep the message clear of the moving left logo and navigation arrows.
        painter.fillRect(QRectF(238, 680, 480, 80), Qt::black);
        painter.setPen(Qt::white);
        painter.drawText(QRectF(248, 680, 460, 80), Qt::TextWordWrap | Qt::AlignVCenter,
                         error_.section('/', -1));
        painter.restore();
    }
}

MenuEntrance::MenuEntrance(const Settings& animation, std::size_t frame_count) {
    const auto index = [&](const char* key) {
        const auto value = number(animation, key);
        if (value < 0 || value >= frame_count || value != std::floor(value))
            throw std::runtime_error("Invalid VUE frame index: " + std::string(key));
        return int(value);
    };
    first = index("first_fade_in_frame");
    last = index("last_fade_in_frame");
    still = index("still_frame");
    seconds = number(animation, "fade_in_time");
    if (first > last || last > still || seconds < 0 || seconds > 30)
        throw std::runtime_error("Invalid menu entrance settings");
}

double MenuEntrance::frame(double elapsed, bool reduce_motion) const {
    // Main_Menu 1001ea80, 1001ee80: equality still samples the entrance
    // endpoint. Interpolate over the distance, not the number of poses.
    if (reduce_motion || complete(elapsed)) return still;
    return first + (last - first) * (elapsed / seconds);
}

MenuBackdrop::MenuBackdrop(const Installation& game, const std::string& name, MenuFilms& films, QWidget* viewer)
    : frames_(menu_timeline(game.require("data/main_menu/templates/" + name + ".vue"))),
      plane_(load_menu_sprites(panels_, game, "templates/" + name)) {
    for (const auto& frame : frames_) {
        for (const auto& [mesh, sprite] : panels_)
            if (!frame.contains(mesh)) throw std::runtime_error("Missing menu motion for " + mesh);
        if (!plane_.mesh.empty() && !frame.contains(plane_.mesh))
            throw std::runtime_error("Missing movie motion for " + plane_.mesh);
    }
    if (plane_.mesh.empty()) return;
    // Main_Menu 100222b0 strips the last character before the separator
    // (snow2 -> snow, pokaali -> pokaal). 1001f450 probes snow once for
    // disc availability; a missing individual award film is still an error.
    const auto end = plane_.mesh.find('_', 5);
    if (end == std::string::npos || end < 7) throw std::runtime_error("Invalid movie name: " + plane_.mesh);
    const auto path = game.files().contains("data/anims/snow.hms")
        ? "data/anims/" + plane_.mesh.substr(5, end - 6) + ".hms" : "data/anims/error.hms";
    film_ = &films.try_emplace(path, game.require(path), viewer).first->second;
}

void MenuBackdrop::draw(QPainter& painter, double index) const {
    if (!(index >= 0 && index <= double(frames_.size()) - 1)) throw std::out_of_range("Invalid menu pose");
    const auto first = std::size_t(index);
    const auto& frame = frames_[first];
    const auto fraction = index - first;
    // Main_Menu 1001ef30 / 1001f020 moves each plane between adjacent
    // transforms. Keep exact poses independent of the following frame.
    const auto position = [&](const std::string& key) {
        const auto& p = frame.at(key);
        if (fraction == 0) return QPointF(p.x, p.y);
        const auto& q = frames_[first + 1].at(key);
        return QPointF(p.x + (q.x - p.x) * fraction, p.y + (q.y - p.y) * fraction);
    };
    if (film_) film_->draw(painter, plane_, position(plane_.mesh));
    for (const auto& [mesh, panel] : panels_) panel.draw(painter, position(mesh));
}

void draw_menu_focus(QPainter& painter, QRectF bounds) {
    if (bounds.isEmpty()) return;
    // Draw inside the hit area so adjacent buttons don't share a border.
    bounds.adjust(4, 4, -4, -4);
    painter.save();
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(Qt::black, 8));
    painter.drawRect(bounds);
    painter.setPen(QPen(QColor(255, 236, 46), 4));
    painter.drawRect(bounds);
    painter.restore();
}

std::pair<std::string, float> frnk_glyph(const Settings& metrics, unsigned char code) {
    const auto digits = std::to_string(code);
    // Both editions supply FRNK0255 (ÿ), but the advance table stops at
    // 254. Keep its bitmap and use the advance of the base letter y.
    const auto& metric = block(metrics, code == 255 && !find_setting(metrics, digits) ? "121" : digits);
    const auto width = number(metric, "width");
    if (!(width > 0 && width <= 128)) throw std::runtime_error("Invalid font width: " + digits);
    return {"data/fonts/frnk/frnk" + std::string(4 - digits.size(), '0') + digits + ".tga", width};
}

MenuFont::MenuFont(const Installation& game, const std::map<std::string, MenuPage>& pages)
    : game_(game), metrics_(read_settings(game.require("data/fonts/frnk/frnk.chs"))) {
    for (const auto& [name, page] : pages) {
        include(page.title);
        include(page.subtitle);
        for (const auto& button : page.buttons) include(button.label);
    }
}
void MenuFont::include(std::string_view label) {
    for (const unsigned char code : label) {
        if (glyphs_.contains(code)) continue;
        const auto [key, advance] = frnk_glyph(metrics_, code);
        glyphs_.emplace(code, Glyph{menu_texture(game_, key, 128), advance, {}});
    }
}
float MenuFont::width(std::string_view text) const {
    float advance = 0;
    for (const unsigned char code : text) advance += glyphs_.at(code).advance;
    return advance;
}
const QImage& MenuFont::Glyph::selected_image() const {
    if (!selected.isNull()) return selected;
    // Main_Menu 10015340: modulate the original RGBA glyph, retaining its shading.
    selected = image.copy();
    for (int y = 0; y < selected.height(); ++y) {
        auto* pixel = selected.scanLine(y);
        for (int x = 0; x < selected.width(); ++x, pixel += 4) {
            pixel[0] = (pixel[0] * 19 + 10) / 20;
            pixel[1] = (pixel[1] * 4 + 2) / 5;
            pixel[2] = (pixel[2] + 2) / 4;
        }
    }
    return selected;
}
QImage race_loading_picture(const Installation& game, MenuFont& font, const RaceLoading& loading) {
    const auto course = course_content_directory(loading.course);
    QImage page(1024, 768, QImage::Format_ARGB32);
    if (page.isNull()) throw std::runtime_error("Cannot allocate the race loading screen");
    page.fill(Qt::black);
    QPainter painter(&page);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    // G 100da3e0 and 100dafe0: files run across each row, even though
    // the original node array stores columns. Each tile has its own fallback.
    for (int slot = 0; slot < 12; ++slot) {
        const auto name = "load" + std::to_string(slot) + ".tga";
        auto key = course + name;
        if (!game.files().contains(key)) key = "data/general/loading/" + name;
        if (!game.files().contains(key)) continue;
        const auto image = menu_texture(game, key, 1024);
        const double u = image.width() / 256., v = image.height() / 256.;
        painter.drawImage(QRectF(256 * (slot % 4), 256 * (slot / 4), 256, 256),
                          image, QRectF(u, v, 254 * u, 254 * v));
    }
    font.include(loading.location);
    font.include(loading.event);
    font.draw(painter, {200, 250}, loading.location, 1.2f, 824);
    font.draw(painter, {200, 300}, loading.event, 1.2f, 824);
    return page;
}

void MenuFont::draw(QPainter& painter, QPointF position, std::string_view text, float scale, float available,
                    bool selected) const {
    if (text.empty()) return;
    scale = std::min(scale, available / width(text));
    for (const unsigned char code : text) {
        const auto& glyph = glyphs_.at(code);
        painter.drawImage(QRectF(position, glyph.image.size() * double(scale)),
                          selected ? glyph.selected_image() : glyph.image);
        position.rx() += glyph.advance * scale;
    }
}
} // namespace boarder
