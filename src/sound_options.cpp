#include "sound_options.hpp"
#include "menu_art.hpp"
#include "menu_keys.hpp"
#include "graphics_menu.hpp"
#include "music_session.hpp"
#include "sound.hpp"
#include <QDialog>
#include <QKeyEvent>
#include <QMessageBox>
#include <QMouseEvent>
#include <QSettings>
#include <QTimer>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
using Clock = std::chrono::steady_clock;
QPointF point(glm::vec2 pos) { return {pos.x, pos.y}; }

struct Plane {
    const MenuSprite *normal, *focus;
    QPointF pos;
    QRectF bounds() const { return normal->bounds(pos); }
    void draw(QPainter& painter, bool focused = false) const {
        (focused ? focus : normal)->draw(painter, pos);
    }
};

class SoundOptions final : public QDialog {
    // BoarderZ 445a00 maps the radio IDs to indices 0..4. Select at
    // 445e20 multiplies the index by .25 for the sample or stream master.
    static constexpr int levels = 5, step = 25, back = 2 * levels;
    static constexpr std::array groups{"ID_SOUND_VOLUME_SELECTION", "ID_MUSIC_VOLUME_SELECTION"};
    static constexpr std::array keys{"sound/effects", "sound/music"};
    QSettings settings_{"boarderzone-native", "viewer"};
    std::array<int, 2> percent_;
    MenuFont font_;
    MenuSprites sprites_;
    const MenuBackdrop& background_;
    int still_;
    struct Caption { std::string label; QPointF pos; float scale, width; } title_, subtitle_;
    struct Row { Plane panel; Caption caption; };
    std::array<Row, 2> rows_;
    struct Radio { Plane normal, checked; std::string label; };
    std::array<Radio, back> radios_;
    Plane back_, empty_;
    QPointF radio_offset_;
    int focused_, pressed_ = -1;
    const bool highlight_ = menu_presentation().highlight_focus;

    struct Cue { const fs::path* file; float volume; } focus_, press_;
    const fs::path* song_ = nullptr;
    std::optional<SoundPlayback> effect_, music_;
    float effect_gain_ = 0;
    Clock::time_point music_started_;
    QTimer timer_;
    QString warning_;

    void warn(const std::exception& error) {
        warning_ = QString::fromUtf8(error.what());
        update();
    }
    void play(const Cue& cue) {
        effect_.reset();
        effect_gain_ = cue.volume * percent_[0] / 100;
        if (effect_gain_ <= 0) return;
        try {
            effect_.emplace(*cue.file, SoundGroup::effects);
            timer_.start();
        } catch (const std::exception& error) { warn(error); }
    }
    void update_music() {
        if (!percent_[1]) return music_.reset();
        if (music_ || !song_) return;
        try {
            music_.emplace(*song_, SoundGroup::music);
            music_started_ = Clock::now();
            timer_.start();
        } catch (const std::exception& error) { warn(error); }
    }
    void feed() {
        if (effect_) {
            try {
                if (!effect_->update(effect_gain_, false)) effect_.reset();
            } catch (const std::exception& error) { effect_.reset(); warn(error); }
        }
        if (music_) {
            // Same menu.adp loop, two-second fade and gain steps as the parent menu.
            const float seconds = std::chrono::duration<float>(Clock::now() - music_started_).count();
            const float gain = std::min(1.f, seconds * .5f) * (percent_[1] / 100.f * .2f);
            try {
                music_->update(std::trunc(gain * 64) / 64, true);
            } catch (const std::exception& error) { music_.reset(); warn(error); }
        }
        if (!effect_ && !music_) timer_.stop();
    }
    int checked(int row) const {
        // The browser also accepts intermediate percentages. Only round for display.
        return row * levels + (percent_[row] + step / 2) / step;
    }
    QTransform canvas() const {
        const double scale = std::min(width() / 1024., height() / 768.);
        QTransform transform;
        transform.translate((width() - 1024 * scale) / 2, (height() - 768 * scale) / 2);
        return transform.scale(scale, scale);
    }
    int hit(QPointF cursor) const {
        const auto pos = canvas().inverted().map(cursor);
        if (!QRectF(0, 0, 1024, 768).contains(pos)) return -1;
        if (back_.bounds().contains(pos)) return back;
        for (int i = back - 1; i >= 0; --i)
            if (radios_[i].normal.bounds().contains(pos)) return i;
        return -1;
    }
    void select(int index) {
        if (index < 0 || index == focused_) return;
        focused_ = index;
        play(focus_);
        update();
    }
    void activate() {
        if (focused_ == back) return reject();
        const int row = focused_ / levels;
        const int value = focused_ % levels * step;
        percent_[row] = value;
        settings_.setValue(keys[row], value);
        // The original has one master for all samples, including speech.
        // Preserve independent browser settings until Sound is actually chosen.
        if (row == 0) settings_.setValue("sound/voices", value);
        else update_music();
        play(press_);
        update();
    }
    void keyPressEvent(QKeyEvent* key) override {
        if (key->isAutoRepeat()) return;
        if (menu_back_key(key->key())) return reject();
        if (menu_accept_key(key->key())) return activate();
        const int dx = (key->key() == Qt::Key_Right) - (key->key() == Qt::Key_Left);
        const int dy = (key->key() == Qt::Key_Down) - (key->key() == Qt::Key_Up);
        if (!dx && !dy) return QDialog::keyPressEvent(key);
        select(menu_neighbor(focused_, dx, dy, back + 1, [&](int i) {
            return i == back ? back_.bounds() : radios_[i].normal.bounds();
        }));
    }
    void mouseMoveEvent(QMouseEvent* event) override { select(hit(event->position())); }
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton) return;
        pressed_ = hit(event->position());
        select(pressed_);
    }
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton) return;
        const int start = std::exchange(pressed_, -1);
        if (start >= 0 && start == hit(event->position())) {
            select(start);
            activate();
        }
    }
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.fillRect(rect(), QColor(11, 24, 35));
        painter.setWorldTransform(canvas());
        painter.setClipRect(QRectF(0, 0, 1024, 768));
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        background_.draw(painter, still_);
        const auto draw = [&](const Caption& c) { font_.draw(painter, c.pos, c.label, c.scale, c.width); };
        draw(title_);
        draw(subtitle_);
        for (const auto& row : rows_) {
            row.panel.draw(painter);
            draw(row.caption);
        }
        for (int i = 0; i < back; ++i) {
            const auto& radio = radios_[i];
            const auto& panel = i == checked(i / levels) ? radio.checked : radio.normal;
            panel.draw(painter, i == focused_);
            const auto bounds = panel.bounds();
            const auto pos = bounds.topLeft() + QPointF(0, (bounds.height() - 32) / 2) + radio_offset_;
            font_.draw(painter, pos, radio.label, 1, bounds.width() - 2 * radio_offset_.x());
        }
        empty_.draw(painter);
        back_.draw(painter, focused_ == back);
        if (highlight_) draw_menu_focus(painter, focused_ == back ? back_.bounds() : radios_[focused_].normal.bounds());
        if (!warning_.isEmpty()) {
            painter.setPen(Qt::white);
            painter.fillRect(QRectF(12, 664, 700, 100), QColor(11, 24, 35, 240));
            painter.drawText(QRectF(22, 664, 680, 100), Qt::TextWordWrap | Qt::AlignVCenter, warning_);
        }
    }
public:
    SoundOptions(QWidget* parent, const Installation& game, const MenuBackdrop& background, int still)
        : QDialog(parent), font_(game, {}), background_(background), still_(still) {
        const auto page = menu_selection_page(game, menu_strings(game), "ID_OPTIONS_SOUND");
        if (page.background_template != "mainmenu_black") throw std::runtime_error("Unsupported sound menu background");
        background_.observe(this);

        const auto headlines = read_settings(game.require("supreme/main_menu/main_menu/headlines.txt"));
        const auto offsets = read_settings(game.require("supreme/main_menu/main_menu/menu_text_offsets.txt"));
        radio_offset_ = point(vector3(offsets, "radio_button_label_offset"));
        title_ = {page.title, point(vector3(headlines, "title_pos")), number(headlines, "title_scale"), 820};
        subtitle_ = {page.subtitle, point(vector3(headlines, "subtitle_pos")), number(headlines, "subtitle_scale"), 820};
        font_.include(page.title);
        font_.include(page.subtitle);
        const auto find = [&](std::string_view id) -> const MenuSelectionControl& {
            for (const auto& control : page.controls) if (control.id == id) return control;
            throw std::runtime_error("Missing sound control: " + std::string(id));
        };
        const auto plane = [&](const MenuSelectionControl& control, bool checked = false) {
            const auto& mesh = checked ? control.selected_mesh : control.mesh;
            if (!sprites_.contains(mesh)) load_menu_sprites(sprites_, game, mesh);
            return Plane{&sprites_.at(mesh), &sprites_.at(mesh + "_focus"), point(control.position)};
        };
        back_ = plane(find("ID_BACK"));
        empty_ = plane(find("ID_DUMMY"));
        for (int row = 0; row < int(rows_.size()); ++row) {
            const auto& caption = find(row ? "LABEL_ID_MUSIC_VOLUME" : "LABEL_ID_SOUND_VOLUME");
            rows_[row] = {plane(caption), {caption.label, point(caption.position), caption.scale, caption.width}};
            font_.include(caption.label);
            for (int i = 0; i < levels; ++i) {
                const auto& button = find(std::string(groups[row]) + '_' + std::to_string(i));
                if (button.group != groups[row]) throw std::runtime_error("Invalid volume group: " + button.id);
                radios_[row * levels + i] = {plane(button), plane(button, true), button.label};
                font_.include(button.label);
            }
            percent_[row] = std::clamp(settings_.value(keys[row], row ? default_music_percent : 50).toInt(), 0, 100);
        }
        focused_ = checked(0);
        const auto cues = read_settings(game.require("data/main_menu/sounds/sound_config.txt"));
        focus_ = {&game.require(text(cues, "focused_sound")), number(cues, "focused_volume")};
        press_ = {&game.require(text(cues, "pressed_sound")), number(cues, "pressed_volume")};
        if (const auto song = game.files().find("data/music/menu.adp"); song != game.files().end()) song_ = &song->second;
        timer_.setInterval(10);
        connect(&timer_, &QTimer::timeout, this, &SoundOptions::feed);
        update_music();
        setMouseTracking(true);
        setWindowTitle(QString::fromLatin1(page.title.c_str()));
        resize(parent->size());
    }
};
} // namespace

void show_sound_options(QWidget* parent, const Installation& game, const MenuBackdrop& background, int still) {
    try {
        SoundOptions(parent, game, background, still).exec();
    } catch (const std::exception& error) {
        QMessageBox::warning(parent, "Cannot open Sound Options", QString::fromUtf8(error.what()));
    }
}
} // namespace boarder
