#pragma once
#include "menu_art.hpp"
#include "original_graphics.hpp"

class QSettings;

namespace boarder {
struct CourseQuality;

class DetailMenu {
public:
    DetailMenu(const Installation& game, MenuFont& font, MenuSprites& sprites, const MenuStrings& strings,
               QSettings& preferences);
    const OriginalGraphics& settings() const { return settings_; }
    const MenuSelectionPage& page() const { return panel().layout; }
    int initial_focus() const { return panel().focus; }
    int hit(QPointF point) const;
    int navigate(int from, int dx, int dy) const;
    QRectF focus_bounds(int index) const;
    void draw(QPainter& painter, int focus, double seconds, bool reduce_motion) const;

    enum class Action { update, refocus, page, back, modern };
    Action choose(int index);
    Action back();

private:
    struct Item {
        const MenuSprite *normal = nullptr, *focused = nullptr, *checked = nullptr, *checked_focus = nullptr;
        QPointF offset;
        QRectF bounds;
        bool enabled = false, selected = false;
        GameDetail preset = GameDetail::installed;
        std::optional<TextureResolution> resolution;
        std::optional<TextureDepth> depth;
        std::optional<bool> OriginalGraphics::*toggle = nullptr;
        bool CourseQuality::*quality_toggle = nullptr;
    };
    struct Panel {
        MenuSelectionPage layout;
        std::vector<Item> items;
        int focus = -1;
        int index(std::string_view id) const;
    };
    const Panel& panel() const { return advanced_ ? custom_ : basic_; }
    void refresh_custom();
    void save_settings();
    const Installation& game_;
    const MenuFont& font_;
    QSettings& preferences_;
    OriginalGraphics settings_;
    Panel basic_, custom_;
    bool advanced_ = false;
    int configure_;
    std::string unavailable_;
};
} // namespace boarder
