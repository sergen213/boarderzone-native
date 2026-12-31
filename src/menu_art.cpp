#include "menu_art.hpp"
#include "media.hpp"
#include "surrender/hx.hpp"
#include "world_config.hpp"
#include <QWidget>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <optional>
#include <stdexcept>

namespace boarder {
QTransform menu_canvas_transform(QSizeF viewport) {
    const double scale = std::min(viewport.width() / menu_canvas.width(), viewport.height() / menu_canvas.height());
    QTransform transform;
    transform.translate((viewport.width() - menu_canvas.width() * scale) / 2,
                        (viewport.height() - menu_canvas.height() * scale) / 2);
    return transform.scale(scale, scale);
}

QRectF set_menu_canvas(QPainter& painter, QSize viewport) {
    const auto transform = menu_canvas_transform(viewport);
    painter.setWorldTransform(transform);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    return transform.inverted().mapRect(QRectF(QPointF{}, viewport));
}

namespace {
constexpr int menu_art_scale = 4;
}

QImage menu_texture(const Installation& game, const std::string& key, int limit, const ArtPack& pack,
                    std::string_view logical_key) {
    const auto& file = game.require(key);
    if (!pack.empty()) {
        const auto bytes = logical_key.empty() ? pack.find(resource_key(key)) : pack.find(logical_key);
        if (!bytes.empty()) {
            auto image = QImage::fromData(bytes.data(), int(bytes.size()));
            if (!image.isNull()) {
                image.setDevicePixelRatio(menu_art_scale);
                return image;
            }
        }
    }
    QImage image;
    decode_tga(file, [&](int width, int height) -> std::span<std::uint8_t> {
        if (width > limit || height > limit) throw std::runtime_error("Oversized menu texture: " + key);
        image = QImage(width, height, QImage::Format_RGBA8888);
        if (image.isNull()) throw std::runtime_error("Cannot allocate menu texture: " + key);
        return {image.bits(), static_cast<std::size_t>(image.sizeInBytes())};
    });
    return image;
}

namespace {
// Reflect only the backing layer at the original canvas edges. Adjacent
// tiles meet at the same artwork edge and use the same scale in both axes.
void draw_menu_wings(QPainter& painter, QRectF visible, const auto& draw) {
    if (menu_canvas.contains(visible)) return;
    const double width = menu_canvas.width(), height = menu_canvas.height();
    const int right = int(std::ceil(visible.right() / width)), bottom = int(std::ceil(visible.bottom() / height));
    const int left = int(std::floor(visible.left() / width)), top = int(std::floor(visible.top() / height));
    for (int row = top; row < bottom; ++row) {
        for (int col = left; col < right; ++col) {
            if (!row && !col) continue;
            const bool flip_x = col % 2 != 0, flip_y = row % 2 != 0;
            painter.save();
            painter.translate((col + flip_x) * width, (row + flip_y) * height);
            painter.scale(flip_x ? -1 : 1, flip_y ? -1 : 1);
            painter.setClipRect(menu_canvas, Qt::IntersectClip);
            draw();
            painter.restore();
        }
    }
}

float cross(glm::vec2 a, glm::vec2 b) { return a.x * b.y - a.y * b.x; }
struct MenuPlaneMaterial {
    QImage texture;
    bool opaque;
};
// Static planes use their HX transform. A VUE track replaces it, rather
// than translating it a second time. Hit testing uses the baked bounds.
MenuSprite bake(const surrender::Mesh& mesh, const std::map<std::uint32_t, MenuPlaneMaterial>& materials,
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
    // Preserve HX bounds in canvas units. Bake the extra samples only for
    // planes with new art, keeping even a full backdrop within the panel budget.
    const bool enhanced = replacement.isNull() ? std::ranges::any_of(mesh.material_ids, [&](auto id) {
        return materials.at(id).texture.devicePixelRatio() > 1;
    }) : replacement.devicePixelRatio() > 1;
    const int scale = enhanced ? std::min(menu_art_scale, 2048 / std::max(size.x, size.y)) : 1;
    QImage image(size.x * scale, size.y * scale, QImage::Format_ARGB32);
    if (image.isNull()) throw std::runtime_error("Cannot allocate menu panel");
    image.setDevicePixelRatio(scale);
    image.fill(Qt::transparent);
    for (std::size_t face = 0; face < count; ++face) {
        const auto* material = replacement.isNull() ? &materials.at(mesh.material_ids[face]) : nullptr;
        const auto& source = material ? material->texture : replacement;
        const bool opaque = material && material->opaque;
        const auto& uv = mesh.texture_coordinates[face];
        auto point = [&](int corner) {
            const auto& p = mesh.positions.at(mesh.triangles[face][corner]);
            return (screen(p) - lo) * float(scale);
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
                const auto pixel_color =
                    source.pixel(std::min(int(std::clamp(s, 0.f, 1.f) * source.width()), source.width() - 1),
                                 std::min(int(std::clamp(1 - t, 0.f, 1.f) * source.height()), source.height() - 1));
                row[x] = opaque ? pixel_color | 0xff000000u : pixel_color;
            }
        }
    }
    return {std::move(image), {lo.x, lo.y}, {double(hi.x) - lo.x, double(hi.y) - lo.y}};
}

MenuMoviePlane load_menu_planes(MenuSprites& output, const Installation& game, const std::string& name,
                                std::string_view plate_texture, std::string_view only_mesh,
                                const ArtPack& pack, const MenuTracks* tracks, MenuSprites* opaque_planes = nullptr) {
    MenuMoviePlane movie;
    const auto base = "data/main_menu/" + name;
    // Track_Plate uses a placeholder binding, Logo_Plate has no face
    // materials. The selected course or board supplies the whole surface.
    const auto replacement = plate_texture.empty() ? QImage{} : menu_texture(game, std::string(plate_texture), 1024, pack);
    const auto bindings = plate_texture.empty() ? read_settings(game.require(base + ".txt")) : Settings{};
    const auto database = surrender::load_hx(game.require(base + ".hx"));
    if (database.meshes.size() > 32 || database.material_names.size() > 32)
        throw std::runtime_error("Oversized menu template: " + name);
    // Dialog.hx also contains editor planes with unbound materials.
    const auto selected = only_mesh.empty() ? database.meshes.end() :
        std::ranges::find_if(database.meshes, [&](const auto& mesh) { return resource_key(mesh.name) == only_mesh; });
    if (!only_mesh.empty() && selected == database.meshes.end())
        throw std::runtime_error("Missing menu plane: " + std::string(only_mesh));
    std::map<std::uint32_t, MenuPlaneMaterial> materials;
    const auto load_plane = [&](const surrender::Mesh& mesh, const std::string& key) {
        // The List_Plain exporter left unused blackbar materials in the HX.
        // Only face references on rendered planes need texture bindings.
        if (plate_texture.empty()) for (const auto id : mesh.material_ids) {
            if (materials.contains(id)) continue;
            const auto& label = database.material_names.at(id);
            const auto binding = std::ranges::find_if(bindings, [&](const Setting& entry) {
                return entry.name == "material" && resource_key(text(entry.children, "material_name")) == label;
            });
            if (binding == bindings.end()) throw std::runtime_error("Missing menu material: " + label);
            // HMG_3DE 100132c0 uses the normal material without alpha
            // blending. The ink-splash backdrop has white RGB in zero-alpha texels.
            const auto& settings = binding->children;
            const bool opaque = opaque_planes && resource_key(text(settings, "material_type", "normal")) == "normal" &&
                                number(settings, "alpha_test", 0) == 0;
            materials.emplace(id, MenuPlaneMaterial{menu_texture(game, text(settings, "texture"), 1024, pack), opaque});
        }
        const auto prefix = std::string_view(key).substr(0, 5);
        if (std::ranges::equal(prefix, std::string_view("anim_"), [](char c, char lower) {
                return c == lower || (c >= 'A' && c <= 'Z' && c + ('a' - 'A') == lower);
            })) {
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
            return;
        }
        auto& layer = opaque_planes && std::ranges::all_of(mesh.material_ids, [&](auto id) {
            return materials.at(id).opaque;
        }) ? *opaque_planes : output;
        if (!layer.emplace(key, bake(mesh, materials, replacement, tracks != nullptr)).second)
            throw std::runtime_error("Duplicate menu plane: " + key);
    };
    if (tracks) {
        // Import_Meshes visits the named VUE tracks, not all geometry in the HX.
        for (const auto& [key, samples] : *tracks) {
            const auto mesh = std::ranges::find(database.meshes, key, &surrender::Mesh::name);
            if (mesh == database.meshes.end()) throw std::runtime_error("Missing menu plane: " + key);
            load_plane(*mesh, key);
        }
    } else {
        for (const auto& mesh : database.meshes)
            if (only_mesh.empty() || &mesh == &*selected) load_plane(mesh, resource_key(mesh.name));
    }
    return movie;
}
} // namespace

MenuMoviePlane load_menu_sprites(MenuSprites& output, const Installation& game, const std::string& name,
                                std::string_view plate_texture, std::string_view only_mesh, const ArtPack& pack) {
    return load_menu_planes(output, game, name, plate_texture, only_mesh, pack, nullptr);
}

MenuFilm::MenuFilm(const fs::path& file, QWidget* viewer)
    : movie_(file), image_(movie_.width(), movie_.height(), QImage::Format_RGBA8888) {
    if (image_.isNull()) throw std::runtime_error("Cannot allocate menu movie texture");
    image_.fill(Qt::black);
    timer_.setTimerType(Qt::PreciseTimer);
    timer_.setSingleShot(true);
    timer_.setInterval(int(MenuHmsPlayback::interval.count()));
    QObject::connect(&timer_, &QTimer::timeout, [this] {
        // Rearm from delivery, not the previous deadline. Time spent decoding
        // belongs to the next interval, but a late tick never catches up.
        const auto now = MenuHmsPlayback::Clock::now();
        timer_.start();
        advance(now);
        if (!movie_.playing()) timer_.stop();
    });
    observe(viewer);
}

void MenuFilm::observe(QWidget* viewer) {
    QObject::connect(&timer_, &QTimer::timeout, viewer, [this, viewer] {
        if (changed_) viewer->update();
    });
}

void MenuFilm::advance(MenuHmsPlayback::Clock::time_point now) {
    try {
        const auto step = movie_.advance(now, {image_.bits(), std::size_t(image_.sizeInBytes())});
        if (step != MenuHmsPlayback::Step::waiting && preview_steps_ < 2) ++preview_steps_;
        changed_ = step == MenuHmsPlayback::Step::changed;
    } catch (const std::runtime_error& error) {
        stop();
        image_.fill(QColor(46, 76, 96));
        changed_ = true;
        error_ = QString::fromUtf8(error.what());
    }
}

void MenuFilm::play(bool animated, bool loop) {
    if (!error_.isEmpty()) return;
    if (animated) {
        movie_.play(loop, MenuHmsPlayback::Clock::now());
        if (movie_.playing() && !timer_.isActive()) timer_.start();
        return;
    }

    stop();
    if (preview_steps_ == 2) return;
    // Reduced motion and still captures show the first picture, when present.
    auto now = MenuHmsPlayback::Clock::time_point{};
    movie_.play(loop, now);
    while (preview_steps_ < 2 && movie_.playing()) {
        now += MenuHmsPlayback::interval;
        advance(now);
    }
    stop();
}

void MenuFilm::stop() {
    movie_.stop();
    timer_.stop();
}

void MenuFilm::draw(QPainter& painter, const MenuMoviePlane& plane, QPointF position) const {
    const auto& uv = plane.uv;
    painter.drawImage(plane.bounds.translated(position), image_,
                      QRectF(uv.x() * image_.width(), uv.y() * image_.height(),
                             uv.width() * image_.width(), uv.height() * image_.height()));
}

void MenuFilm::draw_error(QPainter& painter) const {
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

MenuTransition::MenuTransition(const Settings& animation, std::size_t frame_count)
    : frame_count_(frame_count) {
    const auto index = [&](std::string_view key, int fallback = -1) {
        const auto* field = find_setting(animation, key);
        if (!field) return fallback;
        std::string_view value = field->value;
        if (value.starts_with('+') && !value.starts_with("+-")) value.remove_prefix(1);
        int result;
        const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
        if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size())
            throw std::runtime_error("Invalid VUE frame index: " + field->name);
        return result;
    };
    const auto first = [](int value) { return value == -1 ? 0 : value; };
    const auto last = [frame_count](int value) { return value == -1 ? int(frame_count) - 1 : value; };

    // Main_Menu 100213f0 / 10021b60: resolve the entrance before reversing it.
    entrance_ = {first(index("first_fade_in_frame")), std::max(0, last(index("last_fade_in_frame"))),
                 number(animation, "fade_in_time", .3f)};
    exit_.seconds = number(animation, "fade_out_time", .3f);
    if (number(animation, "reverse_fade_out", 1.f) != 0) {
        exit_.first = entrance_.last;
        exit_.last = entrance_.first;
    } else {
        exit_.first = first(index("first_fade_out_frame"));
        exit_.last = last(index("last_fade_out_frame"));
    }
    still_ = index("still_frame", 0);
    if (entrance_.seconds < 0 || exit_.seconds < 0)
        throw std::runtime_error("Negative menu transition duration");
    pose_ = entrance_.sample(1);
}

MenuPose MenuTransition::Fade::sample(float progress) const {
    // Main_Menu 1001ee80 uses a signed span, not a base-relative index.
    const auto span = static_cast<std::int32_t>(std::uint32_t(last) - std::uint32_t(first));
    const auto offset = double(span) * progress;
    const auto index = static_cast<std::int64_t>(offset);
    const auto distance = std::abs(offset);
    const auto next = span < 0 ? index : std::min(index + 1, std::int64_t(last));
    return {index, next, float(distance - std::trunc(distance))};
}

void MenuTransition::start(Phase phase) {
    phase_ = phase;
    elapsed_ = 0;
    pose_ = phase == Phase::exit ? exit_.sample(0) : entrance_.sample(phase == Phase::idle ? 1.f : 0.f);
}

bool MenuTransition::advance(float delta) {
    if (phase_ == Phase::idle) {
        const auto idle = entrance_.sample(1);
        if (pose_ == idle) return false;
        pose_ = idle;
    } else {
        const auto& fade = phase_ == Phase::exit ? exit_ : entrance_;
        elapsed_ += delta;
        // Main_Menu 1001ea80 / 1001f2b0: hold the endpoint at equality.
        // Only the crossing tick uses the still numerator on the exit track.
        if (elapsed_ > fade.seconds) {
            elapsed_ = fade.seconds;
            phase_ = Phase::idle;
            if (frame_count_) pose_ = exit_.sample(float(still_) / float(frame_count_));
        } else {
            pose_ = fade.sample(fade.seconds == 0 ? 1.f : elapsed_ / fade.seconds);
        }
    }
    return true;
}

MenuBackdrop::MenuBackdrop(const Installation& game, const std::string& name, MenuFilms& films, QWidget* viewer,
                           const Settings& animation, const ArtPack& pack)
    : pack_(pack), tracks_(menu_tracks(game.require("data/main_menu/templates/" + name + ".vue"))),
      transition_(animation, tracks_.empty() ? 0 : tracks_.begin()->second.size()),
      plane_(load_menu_planes(panels_, game, "templates/" + name, {}, {}, pack, &tracks_, &opaque_panels_)),
      loop_animation_(number(animation, "loop_animation", 1.f) != 0) {
    if (plane_.mesh.empty()) return;
    // Main_Menu US/EU 100222b0/100222a0 strips the last character before
    // the separator (snow2 -> snow, pokaali -> pokaal). 1001f450/1001f440
    // probes snow; a missing individual award film is still an error.
    const auto end = plane_.mesh.find('_', 5);
    if (end == std::string::npos || end < 7) throw std::runtime_error("Invalid movie name: " + plane_.mesh);
    const auto movie = resource_key(std::string_view(plane_.mesh).substr(5, end - 6));
    const bool has_movies = game.files().contains("data/anims/snow.hms");
    if (!has_movies) {
        fallback_art_ = menu_texture(game, "data/main_menu/inksplash.tga", 1024, pack).convertToFormat(QImage::Format_RGB32);
        // Keep the diagnostic film at ceremonies, not behind transparent
        // menu controls. A static snow replacement needs no player or timer.
        if (movie == "snow") return;
    }
    const auto path = has_movies ? "data/anims/" + movie + ".hms" : "data/anims/error.hms";
    film_ = &films.try_emplace(path, game.require(path), viewer).first->second;
}

void MenuBackdrop::draw(QPainter& painter, const MenuPose& pose, QRectF visible) const {
    const auto position = [&](const std::string& key) {
        // Preserve signed timing samples, but keep both fetches within the
        // actual track: VUE appends records independently for each object.
        const auto& track = tracks_.at(key);
        const auto last = std::int64_t(track.size() - 1);
        const auto first = std::clamp(pose.first, std::int64_t(0), last);
        const auto second = std::clamp(pose.second, std::int64_t(0), last);
        const auto& p = track[first];
        if (pose.blend == 0 || first == second) return QPointF(p.x, p.y);
        const auto& q = track[second];
        return QPointF(p.x + (q.x - p.x) * pose.blend, p.y + (q.y - p.y) * pose.blend);
    };
    const auto draw_ink = [&] {
        const auto cover = QSizeF(fallback_art_.size()).scaled(menu_canvas.size(), Qt::KeepAspectRatioByExpanding);
        QRectF target(QPointF{}, cover);
        target.moveCenter(menu_canvas.center());
        painter.drawImage(target, fallback_art_);
    };
    const auto draw_art = [&] {
        for (const auto& [mesh, panel] : opaque_panels_) panel.draw(painter, position(mesh));
        if (film_) film_->draw(painter, plane_, position(plane_.mesh));
        else if (!fallback_art_.isNull()) draw_ink();
    };
    if (fallback_art_.isNull()) draw_menu_wings(painter, visible, draw_art);
    else draw_menu_wings(painter, visible, draw_ink);
    painter.save();
    painter.setClipRect(menu_canvas, Qt::IntersectClip);
    draw_art();
    if (film_) film_->draw_error(painter);
    for (const auto& [mesh, panel] : panels_) panel.draw(painter, position(mesh));
    painter.restore();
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

MenuFont::MenuFont(const Installation& game, const std::map<std::string, MenuPage>& pages)
    : game_(game), metrics_(game, read_settings(game.require("data/fonts/frnk/frnk.dat"))) {
    for (const auto& [name, page] : pages) {
        include(page.title);
        include(page.subtitle);
        for (const auto& button : page.buttons) include(button.label);
    }
    // Localized captions can append a zero after the plain label was loaded.
    include(std::string_view("\0", 1));
}
void MenuFont::include(std::string_view label) {
    for (const unsigned char code : label) {
        if (glyphs_.contains(code)) continue;
        glyphs_.emplace(code, Glyph{menu_texture(game_, metrics_.texture(game_, code), 128), {}});
    }
}
float MenuFont::width(std::string_view text) const {
    float advance = 0;
    for (const unsigned char code : text) advance += metrics_.advance(code);
    return advance;
}
const QImage& MenuFont::Glyph::for_tone(Tone tone) const {
    if (tone == Tone::regular) return image;
    const auto slot = static_cast<std::size_t>(tone) - 1;
    auto& result = tinted[slot];
    if (!result.isNull()) return result;
    // Main_Menu 10015340 modulates the glyph without changing alpha.
    // The two hosts supply these club colors in 420a79–420ad1 and 438e24–438e85.
    constexpr std::array<std::array<float, 3>, 4> modulation{{
        {{.95f, .8f, .25f}}, {{.937f, .6235f, .003f}}, {{.8f, 1.f, .8f}}, {{1.f, .8f, .8f}}
    }};
    const auto& rgb = modulation[slot];
    result = image.copy();
    for (int y = 0; y < result.height(); ++y) {
        auto* pixel = result.scanLine(y);
        for (int x = 0; x < result.width(); ++x, pixel += 4)
            for (std::size_t channel = 0; channel < rgb.size(); ++channel)
                pixel[channel] = static_cast<uchar>(std::lround(pixel[channel] * rgb[channel]));
    }
    return result;
}

QImage loading_backdrop(const Installation& game, const ArtPack& pack,
                        std::optional<std::string_view> course_directory) {
    // The two editions print different artwork on the same twelve filenames.
    const auto edition = pack.empty() ? std::string{} : game_edition(game);
    const bool us = edition == "Boarder Zone";
    const int scale = us || edition == "Supreme Snowboarding" ? menu_art_scale : 1;
    QImage page(1024 * scale, 768 * scale, QImage::Format_ARGB32);
    if (page.isNull()) throw std::runtime_error("Cannot allocate the race loading screen");
    page.setDevicePixelRatio(scale);
    page.fill(Qt::black);
    QPainter painter(&page);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    // G 100da3e0 and 100dafe0: files run across each row, even though
    // the original node array stores columns. Each tile has its own fallback.
    // No course requests all general tiles; an empty race directory still checks the root.
    for (int slot = 0; slot < 12; ++slot) {
        const auto name = "load" + std::to_string(slot) + ".tga";
        std::string key;
        if (course_directory) {
            key.reserve(course_directory->size() + 1 + name.size());
            key = *course_directory;
            if (!key.empty() && !key.ends_with('/')) key += '/';
            key += name;
        }
        std::string variant;
        if (!course_directory || !game.files().contains(key)) {
            key = "data/general/loading/" + name;
            if (course_directory && !game.files().contains(key)) continue;
            if (us) variant = "data/general/loading/us/" + name;
        }
        const auto image = scale == 1 ? menu_texture(game, key, 1024) : menu_texture(game, key, 1024, pack, variant);
        const double u = image.width() / 256., v = image.height() / 256.;
        painter.drawImage(QRectF(256 * (slot % 4), 256 * (slot / 4), 256, 256),
                          image, QRectF(u, v, 254 * u, 254 * v));
    }
    painter.end();
    return page;
}

MenuLoadingScreen::MenuLoadingScreen(const Installation& game, MenuFont& font, const RaceLoading& loading,
                                     const ArtPack& pack)
    : artwork_(loading_backdrop(game, pack, course_content_directory(loading.course))),
      location_(loading.location), event_(loading.event) {
    font.include(location_);
    font.include(event_);
}

void MenuLoadingScreen::draw(QPainter& painter, const MenuFont& font, QRectF visible) const {
    const auto draw_art = [&] { painter.drawImage(QPointF{}, artwork_); };
    draw_menu_wings(painter, visible, draw_art);
    painter.save();
    painter.setClipRect(menu_canvas, Qt::IntersectClip);
    draw_art();
    font.draw(painter, {200, 250}, location_, 1.2f, 824);
    font.draw(painter, {200, 300}, event_, 1.2f, 824);
    painter.restore();
}

void MenuFont::draw_button(QPainter& painter, QRectF bounds, QPointF offset, std::string_view label) const {
    // UIT 10011600 realigns the caption to the moved renderer via 10011550.
    // The Main_Menu constructor at 1000cb00 supplies the separate label offset.
    const auto start = bounds.topLeft() + offset + QPointF(0, (bounds.height() - metrics_.cell_height) * .5);
    draw(painter, start, label, 1, bounds.width() - 2 * offset.x());
}
void MenuFont::draw(QPainter& painter, QPointF position, std::string_view text, float scale, float available,
                    bool selected) const {
    draw(painter, position, text, scale, available, selected ? Tone::selected : Tone::regular);
}

void MenuFont::draw(QPainter& painter, QPointF position, std::string_view text, float scale, float available,
                    Tone tone) const {
    if (text.empty()) return;
    if (const float length = width(text); length > 0) scale = std::min(scale, available / length);
    draw_run(painter, position, text, scale, tone);
}

void MenuFont::draw_run(QPainter& painter, QPointF position, std::string_view text, float scale, Tone tone) const {
    // The texture resolution is independent of the DAT plane. CHS widths
    // advance the pen, not the edges of the overlapping glyph images.
    QRectF cell(position, QSizeF(metrics_.cell_width, metrics_.cell_height) * double(scale));
    for (const unsigned char code : text) {
        painter.drawImage(cell, glyphs_.at(code).for_tone(tone));
        cell.translate(metrics_.advance(code) * scale, 0);
    }
}

void MenuFont::draw_text_shower(QPainter& painter, std::string_view text, const MenuSelectionControl& control) const {
    constexpr std::string_view separators = " \t\r\n";
    const auto next_word = [&] {
        const auto start = text.find_first_not_of(separators);
        if (start == text.npos) {
            text = {};
            return text;
        }
        text.remove_prefix(start);
        const auto word = text.substr(0, text.find_first_of(separators));
        text.remove_prefix(word.size());
        return word;
    };

    struct Word {
        std::string_view text;
        float width = 0;
    };
    std::vector<Word> line;
    Word carry;
    const float scale = control.scale;
    const float normal_gap = metrics_.advance(' ') * scale;
    float available = control.width;
    QPointF origin(control.position.x, control.position.y);

    while (!text.empty() || !carry.text.empty()) {
        line.clear();
        float words_width = carry.width;
        if (!carry.text.empty()) line.push_back(carry);
        carry = {};
        float gap = normal_gap;

        // Main_Menu 10012a40: keep an exact fit, and only justify a line
        // from which a word was moved. A lone oversized word stays full size.
        for (auto word = next_word(); !word.empty(); word = next_word()) {
            const float length = width(word) * scale;
            const auto gaps = line.size();
            if (const float fit = words_width + length + gaps * normal_gap; fit >= available) {
                if (fit > available && gaps) {
                    carry = {word, length};
                    gap = gaps > 1 ? (available - words_width) / (gaps - 1) : 0;
                } else {
                    line.push_back({word, length});
                }
                break;
            }
            line.push_back({word, length});
            words_width += length;
        }
        if (line.empty()) return;
        auto pen = origin;
        for (const auto& word : line) {
            draw_run(painter, pen, word.text, scale, Tone::regular);
            pen.rx() += word.width + gap;
        }

        // 10012d00 uses the first word's inner height to change the width.
        // SR_UIT 1000f0fd..1000f1fe ends both word bounds at the last glyph's
        // outer bottom. 10014370/100132d0 stack from the last word's box.
        const float first_height = metrics_.outer_bottom(line.front().text.back()) * scale;
        const float advance = metrics_.outer_bottom(line.back().text.back()) * scale;
        available += (control.right_edge.x - control.left_edge.x) * first_height;
        origin += QPointF(control.left_edge.x, 1 + control.left_edge.y) * advance;
    }
}
} // namespace boarder
