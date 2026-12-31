#pragma once
#include "art_pack.hpp"
#include "font_data.hpp"
#include "menu_data.hpp"
#include "movie_data.hpp"
#include "world_config.hpp"
#include <QImage>
#include <QPainter>
#include <QTimer>
#include <array>
#include <cstdint>
#include <optional>

namespace boarder {
inline constexpr QRectF menu_canvas(0, 0, 1024, 768);
QTransform menu_canvas_transform(QSizeF viewport);
// Set up the unscaled classic canvas and return the visible area in its coordinates.
QRectF set_menu_canvas(QPainter& painter, QSize viewport);

struct MenuSprite {
    QImage image;
    QPointF origin;
    QRectF bounds(QPointF anchor) const { return {anchor + origin, image.size() / image.devicePixelRatio()}; }
    void draw(QPainter& painter, QPointF anchor) const { painter.drawImage(anchor + origin, image); }
    QSizeF mesh_size{};
};
using MenuSprites = std::map<std::string, MenuSprite>;
void draw_menu_focus(QPainter& painter, QRectF bounds);
struct MenuMoviePlane {
    std::string mesh;
    QRectF bounds, uv;
};
MenuMoviePlane load_menu_sprites(MenuSprites& output, const Installation& game, const std::string& name,
                                 std::string_view plate_texture = {}, std::string_view only_mesh = {},
                                 const ArtPack& pack = {});

class MenuFilm {
    MenuHmsPlayback movie_;
    QImage image_;
    QTimer timer_;
    QString error_;
    unsigned preview_steps_ = 0;
    bool changed_ = false;
    void advance(MenuHmsPlayback::Clock::time_point now);
public:
    MenuFilm(const fs::path& file, QWidget* viewer);
    void observe(QWidget* viewer);
    const QString& error() const { return error_; }
    void play(bool animated, bool loop);
    void stop();
    void draw(QPainter& painter, const MenuMoviePlane& plane, QPointF position) const;
    void draw_error(QPainter& painter) const;
};
using MenuFilms = std::map<std::string, MenuFilm>;

struct MenuPose {
    std::int64_t first, second;
    float blend;
    bool operator==(const MenuPose&) const = default;
};

class MenuTransition {
public:
    enum class Phase { entrance, exit, idle };
    MenuTransition(const Settings& animation, std::size_t frame_count);
    void start(Phase phase);
    bool advance(float delta);
    Phase phase() const { return phase_; }
    const MenuPose& pose() const { return pose_; }
    int still_frame() const { return still_; }

private:
    struct Fade {
        int first, last;
        float seconds;
        MenuPose sample(float progress) const;
    };
    Fade entrance_, exit_;
    int still_;
    std::size_t frame_count_;
    Phase phase_ = Phase::idle;
    float elapsed_ = 0;
    MenuPose pose_;
};

// The settings dialogs share the main page's current texture and VUE pose.
class MenuBackdrop {
    ArtPack pack_;
    MenuSprites opaque_panels_, panels_;
    MenuTracks tracks_;
    MenuTransition transition_;
    MenuMoviePlane plane_;
    bool loop_animation_;
    QImage fallback_art_;
    MenuFilm* film_ = nullptr;
public:
    MenuBackdrop(const Installation& game, const std::string& name, MenuFilms& films, QWidget* viewer,
                 const Settings& animation, const ArtPack& pack = {});
    const ArtPack& art_pack() const { return pack_; }
    MenuTransition& transition() { return transition_; }
    void play(bool animated) const { if (film_) film_->play(animated, loop_animation_); }
    void stop() const { if (film_) film_->stop(); }
    void stop_unshared_movie(const MenuBackdrop& next) const { if (film_ != next.film_) stop(); }
    void observe(QWidget* viewer) const { if (film_) film_->observe(viewer); }
    void draw(QPainter& painter, const MenuPose& pose, QRectF visible = menu_canvas) const;
    void draw(QPainter& painter, int index, QRectF visible = menu_canvas) const {
        draw(painter, {index, index, 0}, visible);
    }
};
class MenuFont {
public:
    enum class Tone { regular, selected, club_player, club_top, club_bottom };

private:
    struct Glyph {
        QImage image;
        mutable std::array<QImage, static_cast<std::size_t>(Tone::club_bottom)> tinted;
        const QImage& for_tone(Tone tone) const;
    };
    std::map<unsigned char, Glyph> glyphs_;
    const Installation& game_;
    FrnkFont metrics_;
    void draw_run(QPainter& painter, QPointF position, std::string_view text, float scale, Tone tone) const;
public:
    MenuFont(const Installation& game, const std::map<std::string, MenuPage>& pages);
    void include(std::string_view label);
    float width(std::string_view text) const;
    void draw_button(QPainter& painter, QRectF bounds, QPointF offset, std::string_view label) const;
    void draw(QPainter& painter, QPointF position, std::string_view text, float scale, float available,
              bool selected = false) const;
    void draw(QPainter& painter, QPointF position, std::string_view text, float scale, float available, Tone tone) const;
    void draw_text_shower(QPainter& painter, std::string_view text, const MenuSelectionControl& control) const;
};
QImage menu_texture(const Installation& game, const std::string& key, int limit, const ArtPack& pack = {},
                    std::string_view logical_key = {});
QImage loading_backdrop(const Installation& game, const ArtPack& pack,
                        std::optional<std::string_view> course_directory = std::nullopt);
class MenuLoadingScreen {
    QImage artwork_;
    std::string location_, event_;
public:
    MenuLoadingScreen(const Installation& game, MenuFont& font, const RaceLoading& loading, const ArtPack& pack = {});
    void draw(QPainter& painter, const MenuFont& font, QRectF visible) const;
};
} // namespace boarder
