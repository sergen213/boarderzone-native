#pragma once
#include "menu_data.hpp"
#include "movie_data.hpp"
#include "world_config.hpp"
#include <QImage>
#include <QPainter>
#include <QTimer>

namespace boarder {
struct MenuSprite {
    QImage image;
    QPointF origin;
    QRectF bounds(QPointF anchor) const { return {anchor + origin, image.size()}; }
    void draw(QPainter& painter, QPointF anchor) const { painter.drawImage(anchor + origin, image); }
};
using MenuSprites = std::map<std::string, MenuSprite>;
void draw_menu_focus(QPainter& painter, QRectF bounds);
struct MenuMoviePlane {
    std::string mesh;
    QRectF bounds, uv;
};
MenuMoviePlane load_menu_sprites(MenuSprites& output, const Installation& game, const std::string& name,
                                 std::string_view plate_texture = {}, std::string_view only_mesh = {});

class MenuFilm {
    HmsMovie movie_;
    QImage image_;
    QTimer timer_;
    QString error_;
    unsigned steps_ = 0;
    bool changed_ = false;
    void advance();
public:
    MenuFilm(const fs::path& file, QWidget* viewer);
    void observe(QWidget* viewer);
    const QString& error() const { return error_; }
    void play(bool animated);
    void stop() { timer_.stop(); }
    void draw(QPainter& painter, const MenuMoviePlane& plane, QPointF position) const;
};
using MenuFilms = std::map<std::string, MenuFilm>;

struct MenuEntrance {
    int first, last, still;
    float seconds;
    MenuEntrance(const Settings& animation, std::size_t frame_count);
    bool complete(double elapsed) const { return seconds == 0 || elapsed > seconds; }
    double frame(double elapsed, bool reduce_motion) const;
};

// The settings dialogs share the main page's current texture and VUE pose.
class MenuBackdrop {
    MenuSprites panels_;
    std::vector<MenuFrame> frames_;
    MenuMoviePlane plane_;
    MenuFilm* film_ = nullptr;
public:
    MenuBackdrop(const Installation& game, const std::string& name, MenuFilms& films, QWidget* viewer);
    std::size_t size() const { return frames_.size(); }
    void play(bool animated) const { if (film_) film_->play(animated); }
    void stop() const { if (film_) film_->stop(); }
    void observe(QWidget* viewer) const { if (film_) film_->observe(viewer); }
    void draw(QPainter& painter, double index) const;
};
std::pair<std::string, float> frnk_glyph(const Settings& metrics, unsigned char code);
class MenuFont {
    struct Glyph {
        QImage image;
        float advance;
        mutable QImage selected;
        const QImage& selected_image() const;
    };
    std::map<unsigned char, Glyph> glyphs_;
    const Installation& game_;
    Settings metrics_;
public:
    MenuFont(const Installation& game, const std::map<std::string, MenuPage>& pages);
    void include(std::string_view label);
    float width(std::string_view text) const;
    void draw(QPainter& painter, QPointF position, std::string_view text, float scale, float available,
              bool selected = false) const;
};
QImage race_loading_picture(const Installation& game, MenuFont& font, const RaceLoading& loading);
} // namespace boarder
