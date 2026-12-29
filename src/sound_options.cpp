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
#include <algorithm>
#include <array>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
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
    const SoundOptionsCuePlayer& play_;
    const SoundOptionsMusicMaster& set_music_master_;
    int still_;
    struct Caption { std::string label; QPointF pos; float scale, width; } title_, subtitle_;
    struct Row { Plane panel; Caption caption; };
    std::array<Row, 2> rows_;
    struct Radio { Plane normal, checked; std::string label; };
    std::array<Radio, back> radios_;
    Plane back_, empty_;
    QPointF radio_offset_;
    int focused_, pressed_ = -1;
    bool held_inside_ = false;
    const bool highlight_ = menu_presentation().highlight_focus;

    static int radio_value(int index) { return index % levels * step; }
    int live_percent(int row) const {
        if (held_inside_ && pressed_ < back && pressed_ / levels == row) return radio_value(pressed_);
        return percent_[row];
    }
    int checked(int row) const {
        // The browser also accepts intermediate percentages. Only round for display.
        return row * levels + (live_percent(row) + step / 2) / step;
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
    void play(MenuSoundAction cue) const { play_(cue, live_percent(0) / 100.f); }
    void select(int index) {
        if (index < 0 || index == focused_) return;
        focused_ = index;
        play(MenuSoundAction::focus);
        update();
    }
    bool can_press(int index) const {
        return index == back || (index >= 0 && percent_[index / levels] != radio_value(index));
    }
    void set_held_inside(bool inside, bool pointer_transition) {
        if (held_inside_ == inside) return;
        // Main_Menu 1000e520 lowers the radio and requests the cue before
        // selecting its gain. UIT 10017850 lowers the old radio on drag-out.
        if (pointer_transition && (inside || pressed_ != back)) play(MenuSoundAction::press);
        held_inside_ = inside;
        if (pressed_ / levels == 1) set_music_master_(live_percent(1) / 100.f);
        update();
    }
    void cancel_press() {
        set_held_inside(false, false);
        pressed_ = -1;
    }
    void commit(int index) {
        if (index == back) return reject();
        const int row = index / levels;
        const int value = radio_value(index);
        percent_[row] = value;
        settings_.setValue(keys[row], value);
        // The original has one master for all samples, including speech.
        if (row == 0) settings_.setValue("sound/voices", value);
        update();
    }
    void activate() {
        cancel_press();
        if (!can_press(focused_)) return;
        play(MenuSoundAction::press);
        if (focused_ / levels == 1) set_music_master_(radio_value(focused_) / 100.f);
        commit(focused_);
    }
    bool event(QEvent* event) override {
        switch (event->type()) {
        case QEvent::FocusOut:
        case QEvent::Hide:
        case QEvent::UngrabMouse:
        case QEvent::WindowDeactivate:
            cancel_press();
            break;
        default:
            break;
        }
        return QDialog::event(event);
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
    void move_pointer(int target) {
        if (target != pressed_) set_held_inside(false, true);
        select(target);
        if (target >= 0 && target == pressed_) set_held_inside(true, true);
    }
    void enterEvent(QEnterEvent* event) override {
        if (pressed_ >= 0) move_pointer(hit(event->position()));
    }
    void leaveEvent(QEvent*) override { set_held_inside(false, true); }
    void mouseMoveEvent(QMouseEvent* event) override { move_pointer(hit(event->position())); }
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton || pressed_ >= 0) return;
        const int target = hit(event->position());
        select(target);
        if (!can_press(target)) return;
        pressed_ = target;
        set_held_inside(true, true);
    }
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton) return;
        if (!held_inside_ || pressed_ != hit(event->position())) return cancel_press();

        // Keep the live master at the selected gain; release only saves it.
        held_inside_ = false;
        commit(std::exchange(pressed_, -1));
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
            font_.draw_button(painter, panel.bounds(), radio_offset_, radio.label);
        }
        empty_.draw(painter);
        back_.draw(painter, focused_ == back);
        if (highlight_) draw_menu_focus(painter, focused_ == back ? back_.bounds() : radios_[focused_].normal.bounds());
    }
public:
    SoundOptions(QWidget* parent, const Installation& game, const MenuBackdrop& background, int still,
                 const SoundOptionsCuePlayer& play, const SoundOptionsMusicMaster& set_music_master)
        : QDialog(parent), font_(game, {}), background_(background), play_(play),
          set_music_master_(set_music_master), still_(still) {
        const auto page = menu_selection_page(game, menu_captions(game), "ID_OPTIONS_SOUND");
        if (page.background_template != "mainmenu_black") throw std::runtime_error("Unsupported sound menu background");
        background_.observe(this);

        const auto headlines = menu_headlines(game);
        const auto offsets = read_settings(game.require("supreme/main_menu/main_menu/menu_text_offsets.txt"));
        radio_offset_ = point(vector3(offsets, "radio_button_label_offset"));
        title_ = {page.title, point(headlines.title_position), headlines.title_scale, 820};
        subtitle_ = {page.subtitle, point(headlines.subtitle_position), headlines.subtitle_scale, 820};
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
        setMouseTracking(true);
        setWindowTitle(QString::fromLatin1(page.title.c_str()));
        resize(parent->size());
    }
};
} // namespace

void show_sound_options(QWidget* parent, const Installation& game, const MenuBackdrop& background, int still,
                        const SoundOptionsCuePlayer& play, const SoundOptionsMusicMaster& set_music_master) {
    try {
        SoundOptions(parent, game, background, still, play, set_music_master).exec();
    } catch (const std::exception& error) {
        QMessageBox::warning(parent, "Cannot open Sound Options", QString::fromUtf8(error.what()));
    }
}
} // namespace boarder
