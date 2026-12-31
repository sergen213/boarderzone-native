#include "keyboard_menu.hpp"
#include "gamepad_navigation.hpp"
#include "graphics_menu.hpp"
#include "keyboard_bindings.hpp"
#include "ride_device.hpp"
#include "menu_art.hpp"
#include "menu_keys.hpp"
#include "menu_view.hpp"
#include <QDialog>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMessageBox>
#include <QMouseEvent>
#include <QVariant>
#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
constexpr auto captions = std::to_array({"TEXT_ID_BUTTON_JUMP", "TEXT_ID_BUTTON_CANT", "TEXT_ID_BUTTON_TRICK",
                                         "TEXT_ID_BUTTON_LEFT", "TEXT_ID_BUTTON_RIGHT", "TEXT_ID_BUTTON_FORWARD",
                                         "TEXT_ID_BUTTON_BACKWARD", "TEXT_ID_BUTTON_MENU"});
static_assert(captions.size() == KeyboardBindings::count);
QPointF point(glm::vec2 pos) { return {pos.x, pos.y}; }

unsigned xkb_scan_code(const QKeyEvent& key) {
    const auto platform = QGuiApplication::platformName();
    // Qt's XCB and Wayland backends report XKB keycodes, not SDL
    // scancodes or the raw Wayland key values.
    return platform == u"xcb" || platform == u"wayland" || platform == u"wayland-egl"
               ? key.nativeScanCode() : 0;
}

struct Plane {
    const MenuSprite *normal, *focus;
    QPointF pos;
    QRectF bounds() const { return normal->bounds(pos); }
    void draw(QPainter& painter, bool selected = false) const {
        (selected ? focus : normal)->draw(painter, pos);
    }
};

class KeyboardMenu final : public QDialog {
    KeyboardBindings bindings_;
    MenuFont font_;
    MenuSprites sprites_;
    const MenuBackdrop& background_;
    const ControlCuePlayer& play_;
    int still_;
    struct Page {
        std::string title, subtitle;
        Plane back, empty;
    } devices_, keyboard_;
    QPointF title_, subtitle_;
    float title_scale_, subtitle_scale_;
    enum DeviceItem { keyboard_radio, joystick_radio, mouse_radio, auto_radio, configure_keyboard, devices_back };
    struct Radio { Plane normal, checked; std::string label; ControlDevice device; };
    std::array<Radio, configure_keyboard> radios_;
    ControlDevice device_;
    Plane configure_;
    std::string configure_label_;
    QPointF radio_offset_, button_offset_;
    struct Row { Plane name, code; std::string label; };
    std::array<Row, KeyboardBindings::count> rows_;
    static constexpr int restore = KeyboardBindings::count;
    bool editing_ = false, capturing_ = false, unsupported_ = false;
    const bool highlight_ = menu_presentation().highlight_focus;
    int selected_ = configure_keyboard, pressed_ = -1;
    struct RadioPress { int index; bool inside; };
    std::optional<RadioPress> radio_press_;

    Plane plane(const Installation& game, const std::string& mesh, QPointF pos) {
        if (!sprites_.contains(mesh)) load_menu_sprites(sprites_, game, mesh, {}, {}, background_.art_pack());
        return {&sprites_.at(mesh), &sprites_.at(mesh + "_focus"), pos};
    }
    const Page& page() const { return editing_ ? keyboard_ : devices_; }
    int back_index() const { return editing_ ? restore + 1 : devices_back; }
    QTransform canvas() const { return menu_canvas_transform(size()); }
    QRectF radio_focus_bounds(int index) const {
        auto bounds = radios_[index].normal.bounds();
        // The stock icons include transparent margins. Stop the focus
        // rectangle at the new row so Down doesn't skip over Auto.
        if (index == keyboard_radio || index == joystick_radio)
            bounds.setBottom(std::min(bounds.bottom(), radios_[auto_radio].normal.bounds().top()));
        return bounds;
    }
    int hit(QPointF cursor) const {
        const auto pos = canvas().inverted().map(cursor);
        if (!menu_canvas.contains(pos)) return -1;
        if (page().back.bounds().contains(pos)) return back_index();
        if (!editing_) {
            // Hit the full artwork in reverse paint order. Auto and Mouse
            // cover only part of the stock icons, not the entire row.
            for (int i = int(radios_.size()); i-- > 0;)
                if (radios_[i].normal.bounds().contains(pos)) return i;
            return configure_.bounds().contains(pos) ? configure_keyboard : -1;
        }
        if (configure_.bounds().contains(pos)) return restore;
        for (int i = 0; i < int(rows_.size()); ++i)
            if (rows_[i].name.bounds().contains(pos) || rows_[i].code.bounds().contains(pos)) return i;
        return -1;
    }
    void select(int index) {
        if (index < 0 || selected_ == index || capturing_) return;
        play_(false);
        selected_ = index;
        update();
    }
    void navigate(int direction, bool vertical) {
        // Main_Menu 1002c154..1002c1fb creates one independently
        // focusable configurer per action, containing both planes.
        const auto next = menu_neighbor(selected_, vertical ? 0 : direction, vertical ? direction : 0,
                                       back_index() + 1, [&](int index) {
            if (index == back_index()) return page().back.bounds();
            if (editing_ && index == restore) return configure_.bounds();
            if (editing_) return rows_[index].name.bounds().united(rows_[index].code.bounds());
            return index == configure_keyboard ? configure_.bounds() : radio_focus_bounds(index);
        });
        if (next != selected_) {
            clear_press();
            select(next);
        }
    }
    bool is_radio(int index) const {
        return !editing_ && index >= keyboard_radio && index < configure_keyboard;
    }
    void clear_press() {
        pressed_ = -1;
        if (radio_press_) {
            radio_press_.reset();
            update();
        }
    }
    void move_radio_press(int target) {
        if (!radio_press_) return;
        const bool inside = target == radio_press_->index;
        if (inside == radio_press_->inside) return;
        radio_press_->inside = inside;
        // UIT 10017810/10017850 raise one radio and lower the other.
        // Both the tentative choice and the restored choice sound when lowered.
        play_(true);
        update();
    }
    void commit_device(ControlDevice choice) {
        // The hosts save the chosen device even when they use keyboard input
        // until a joystick is available.
        try {
            select_control_device(choice);
            device_ = choice;
            set_raw_gamepad_navigation(device_ == ControlDevice::joystick);
        } catch (const std::runtime_error& error) {
            QMessageBox::warning(this, windowTitle(), QString::fromUtf8(error.what()));
        }
        update();
    }
    void capture(bool active) {
        capturing_ = active;
        unsupported_ = false;
        setProperty("capturingKeyboard", active ? QVariant(true) : QVariant{});
    }
    void back() {
        clear_press();
        if (!editing_) return reject();
        capture(false);
        editing_ = false;
        selected_ = configure_keyboard;
        update();
    }
    void activate() {
        clear_press();
        if (selected_ == back_index()) {
            play_(true);
            return back();
        }
        if (is_radio(selected_)) {
            // UIT 10011a00/100174d0: activating the focused radio by
            // shortcut selects a new choice; it cannot clear the old one.
            const auto choice = radios_[selected_].device;
            if (choice == device_) return;
            play_(true);
            return commit_device(choice);
        }
        if (editing_ && selected_ == restore) {
            play_(true);
            if (QMessageBox::question(this, windowTitle(), tr("Restore all eight keyboard bindings to their original values?"),
                                      QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
            try {
                bindings_.restore_defaults();
                update();
            } catch (const std::runtime_error& error) {
                QMessageBox::warning(this, windowTitle(), QString::fromUtf8(error.what()));
            }
            return;
        }
        if (editing_) capture(true);
        else {
            play_(true);
            editing_ = true;
            selected_ = 0;
        }
        update();
    }
    // Intercept Tab before QWidget treats it as a focus change. While a
    // row owns the keyboard, arrows and accept keys are ordinary bindings.
    bool event(QEvent* event) override {
        switch (event->type()) {
        case QEvent::Hide:
            if (capturing_) capture(false);
            [[fallthrough]];
        case QEvent::FocusOut:
        case QEvent::WindowDeactivate:
        case QEvent::UngrabMouse:
            clear_press();
            break;
        default: break;
        }
        if (capturing_ && event->type() == QEvent::ShortcutOverride) {
            event->accept();
            return true;
        }
        if (capturing_ && event->type() == QEvent::KeyPress) {
            const auto* key = static_cast<QKeyEvent*>(event);
            if (key->isAutoRepeat()) return true;
            try {
                // Main_Menu 10015fa0: Escape cancels only this capture;
                // every accepted key finishes capture on the same row.
                if (key->key() == Qt::Key_Escape ||
                    bindings_.assign(selected_, key->key(), key->modifiers().testFlag(Qt::KeypadModifier),
                                     xkb_scan_code(*key))) {
                    capture(false);
                } else {
                    unsupported_ = true;
                }
                update();
            } catch (const std::exception& error) {
                capture(false);
                update();
                QMessageBox::warning(this, windowTitle(), QString::fromUtf8(error.what()));
            }
            return true;
        }
        return QDialog::event(event);
    }
    void keyPressEvent(QKeyEvent* key) override {
        if (key->isAutoRepeat()) return;
        if (menu_back_key(key->key())) return back();
        if (menu_accept_key(key->key())) return activate();
        switch (key->key()) {
        case Qt::Key_Up: navigate(-1, true); break;
        case Qt::Key_Down: navigate(1, true); break;
        case Qt::Key_Left: navigate(-1, false); break;
        case Qt::Key_Right: navigate(1, false); break;
        default: QDialog::keyPressEvent(key);
        }
    }
    void enterEvent(QEnterEvent* event) override { move_radio_press(hit(event->position())); }
    void leaveEvent(QEvent*) override { move_radio_press(-1); }
    void mouseMoveEvent(QMouseEvent* event) override {
        const auto target = hit(event->position());
        move_radio_press(target);
        select(target);
    }
    void mousePressEvent(QMouseEvent* event) override {
        if (capturing_ || event->button() != Qt::LeftButton || radio_press_) return;
        const auto target = hit(event->position());
        select(target);
        if (editing_ && target >= 0 && target < restore) {
            // Main_Menu 10015f30 captures the row on pointer-down.
            activate();
        } else if (!is_radio(target)) {
            pressed_ = target;
        } else if (radios_[target].device != device_) {
            // UIT 10017640, Main_Menu 1000e520: lower the new radio now,
            // but leave the saved device alone until the matching release.
            radio_press_ = RadioPress{target, true};
            play_(true);
            update();
        }
    }
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (capturing_ || event->button() != Qt::LeftButton) return;
        const auto target = hit(event->position());
        if (radio_press_) {
            const auto pending = *radio_press_;
            clear_press();
            // UIT 100176a0 requires both the down state and a hit on the
            // original radio, not whichever control currently has focus.
            if (pending.inside && pending.index == target) commit_device(radios_[target].device);
            return;
        }
        const int start = std::exchange(pressed_, -1);
        if (start >= 0 && start == target) {
            select(start);
            activate();
        }
    }
    QString device_hint(ControlDevice device) const {
        switch (device) {
        case ControlDevice::automatic: return tr("Auto: ride with the keyboard or a mapped gamepad.");
        case ControlDevice::keyboard: return tr("Keyboard: ride with your configured keys. Gamepad steering is off.");
        case ControlDevice::mouse: return tr("Mouse: move to steer. Hold the left button and release to jump.");
        case ControlDevice::joystick:
            return gamepad_connected() ? tr("Joystick: ride with the connected controller instead of the keyboard.")
                                       : tr("Joystick: using the keyboard until a controller connects.");
        }
        return {};
    }
    QString key_hint() const {
        if (capturing_)
            return unsupported_ ? tr("Unsupported key. Press another key or Esc to cancel.")
                                : tr("Press a new key or Esc to cancel.");
        if (selected_ == restore) return tr("Restore the original keys without changing the selected device.");
        if (selected_ == back_index()) return tr("Return to device selection.");
        const auto name = KeyboardBindings::default_key(selected_).name;
        return tr("Click a row or press Enter to rebind.   Default: %1").arg(QString::fromLatin1(name.data(), name.size()));
    }
    void hint(QPainter& painter, const QString& first, const QString& second) const {
        const QRectF area(110, editing_ ? 565 : 172, 804, 72);
        painter.fillRect(area, QColor(11, 24, 35, 220));
        auto font = painter.font();
        font.setPixelSize(19);
        painter.setFont(font);
        painter.setPen(Qt::white);
        painter.drawText(area.adjusted(0, 0, 0, -32), Qt::AlignCenter, first);
        painter.setPen(QColor(255, 215, 113));
        painter.drawText(area.adjusted(0, 32, 0, 0), Qt::AlignCenter, second);
    }
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.fillRect(rect(), QColor(11, 24, 35));
        const auto visible = set_menu_canvas(painter, size());
        background_.draw(painter, still_, visible);
        painter.setClipRect(menu_canvas);
        font_.draw(painter, title_, page().title, title_scale_, 820);
        font_.draw(painter, subtitle_, page().subtitle, subtitle_scale_, 820);
        page().empty.draw(painter);
        page().back.draw(painter, selected_ == back_index());
        if (highlight_ && selected_ == back_index()) draw_menu_focus(painter, page().back.bounds());
        const auto label = [&](const Plane& panel, std::string_view text, QPointF offset) {
            font_.draw_button(painter, panel.bounds(), offset, text);
        };
        if (!editing_) {
            // The stock radio press displacement is zero (Main_Menu US
            // 100321b0 / EU 100321a0); 1000e5f0 swaps the artwork instead.
            const auto shown = radio_press_ && radio_press_->inside ? radios_[radio_press_->index].device : device_;
            for (int i = 0; i < int(radios_.size()); ++i) {
                const auto& radio = radios_[i];
                const auto& panel = shown == radio.device ? radio.checked : radio.normal;
                // The shared navigation bridge requests a repaint on hotplug.
                if (i == joystick_radio && !gamepad_connected()) painter.setOpacity(.38);
                panel.draw(painter, selected_ == i);
                painter.setOpacity(1);
                label(panel, radio.label, radio_offset_);
            }
            configure_.draw(painter, selected_ == configure_keyboard);
            label(configure_, configure_label_, button_offset_);
            hint(painter, device_hint(shown),
                 qEnvironmentVariableIsSet("BZ_CONTROL_DEVICE") || qEnvironmentVariableIsSet("BZ_JOYSTICK")
                     ? tr("Device override active. Changes apply only to this session.")
                     : tr("Select a device to save it. Configure Keyboard shows all eight keys."));
            if (highlight_ && selected_ != back_index())
                draw_menu_focus(painter, selected_ == configure_keyboard ? configure_.bounds() : radio_focus_bounds(selected_));
            return;
        }
        for (int i = 0; i < int(rows_.size()); ++i) {
            const auto& row = rows_[i];
            row.name.draw(painter, selected_ == i && !capturing_);
            row.code.draw(painter, selected_ == i && capturing_);
            label(row.name, row.label, {7, 0});
            label(row.code, bindings_[i].name, {7, 0});
            if (highlight_ && selected_ == i) draw_menu_focus(painter, capturing_ ? row.code.bounds() : row.name.bounds());
        }
        configure_.draw(painter, selected_ == restore);
        label(configure_, "Restore defaults", button_offset_);
        if (highlight_ && selected_ == restore) draw_menu_focus(painter, configure_.bounds());
        hint(painter, key_hint(), qEnvironmentVariableIsSet("BZ_KEYBOARD")
            ? tr("Keyboard override active. Changes apply only to this session.")
            : selected_ == KeyboardBindings::menu
                ? tr("Esc always opens the menu. Riding actions take priority on shared keys.")
                : device_hint(device_));
    }
public:
    KeyboardMenu(QWidget* parent, const Installation& game, const MenuBackdrop& background, int still,
                 const ControlCuePlayer& play)
        : QDialog(parent), font_(game, {}), background_(background), play_(play), still_(still),
          device_(selected_control_device(game)) {
        const auto strings = menu_captions(game);
        const auto devices = menu_selection_page(game, strings, "ID_OPTIONS_CONTROLS");
        const auto keyboard = menu_selection_page(game, strings, "ID_OPTIONS_CONTROLS_KBD");
        if (devices.background_template != "mainmenu_black" || keyboard.background_template != devices.background_template)
            throw std::runtime_error("Unsupported keyboard menu background");
        const auto headlines = menu_headlines(game);
        title_ = point(headlines.title_position);
        subtitle_ = point(headlines.subtitle_position);
        title_scale_ = headlines.title_scale;
        subtitle_scale_ = headlines.subtitle_scale;
        background_.observe(this);

        const auto find = [](const MenuSelectionPage& page, std::string_view id) -> const MenuSelectionControl& {
            for (const auto& control : page.controls)
                if (control.id == id || control.kind == id) return control;
            throw std::runtime_error("Missing control: " + std::string(id));
        };
        const auto button = [&](const MenuSelectionControl& control) {
            return plane(game, control.mesh, point(control.position));
        };
        const auto layout = [&](const MenuSelectionPage& page) {
            font_.include(page.title);
            font_.include(page.subtitle);
            return Page{page.title, page.subtitle, button(find(page, "ID_BACK")), button(find(page, "ID_DUMMY"))};
        };
        devices_ = layout(devices);
        keyboard_ = layout(keyboard);
        const auto offsets = read_settings(game.require("supreme/main_menu/main_menu/menu_text_offsets.txt"));
        radio_offset_ = point(vector3(offsets, "radio_button_label_offset"));
        button_offset_ = point(vector3(offsets, "button_label_offset"));
        const auto radio = [&](std::string_view id, ControlDevice device) {
            const auto& control = find(devices, id);
            font_.include(control.label);
            return Radio{button(control), plane(game, control.selected_mesh, point(control.position)), control.label, device};
        };
        radios_[keyboard_radio] = radio("ID_CONTROL_DEVICE_SELECTION_KEYBOARD", ControlDevice::keyboard);
        radios_[joystick_radio] = radio("ID_CONTROL_DEVICE_SELECTION_JOYSTICK", ControlDevice::joystick);
        // B 442f86 knows the third ID. Prefer a supplied layout, adding a
        // native third row only for layouts such as retail that omit it.
        constexpr auto mouse_id = "ID_CONTROL_DEVICE_SELECTION_MOUSE";
        if (std::ranges::find(devices.controls, mouse_id, &MenuSelectionControl::id) != devices.controls.end()) {
            radios_[mouse_radio] = radio(mouse_id, ControlDevice::mouse);
        } else {
            const auto& mouse = strings.at(mouse_id);
            font_.include(mouse);
            const QPointF mouse_position(380, 568);
            radios_[mouse_radio] = {plane(game, "radio", mouse_position), plane(game, "radio_selected", mouse_position),
                                    mouse, ControlDevice::mouse};
        }
        const QPointF auto_position(380, 496);
        font_.include("Auto");
        radios_[auto_radio] = {plane(game, "radio", auto_position), plane(game, "radio_selected", auto_position),
                               "Auto", ControlDevice::automatic};
        const auto& configure = find(devices, "ID_OPTIONS_CONTROLS_KBD");
        configure_ = button(configure);
        font_.include(configure_label_ = configure.label);
        font_.include("Restore defaults");
        font_.include("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_");

        // Main_Menu 1002C0E0: stack one pair of adjacent planes per action.
        const auto& table = find(keyboard, "Keyboard_Configurer");
        auto pos = point(table.position);
        for (int i = 0; i < int(rows_.size()); ++i) {
            auto& row = rows_[i];
            row.name = plane(game, table.mesh, pos);
            const auto bounds = row.name.bounds();
            row.code = plane(game, table.plate_mesh, pos + QPointF(bounds.width(), 0));
            font_.include(row.label = strings.at(captions[i]));
            pos += QPointF(-table.line_gap.x * bounds.height(), bounds.height());
        }
        setMouseTracking(true);
        setWindowTitle(QString::fromLatin1(devices_.title.c_str()));
        size_menu_window(*this);
        set_raw_gamepad_navigation(device_ == ControlDevice::joystick);
    }
};
} // namespace

void show_keyboard_menu(QWidget* parent, const Installation& game, const MenuBackdrop& background, int still,
                        const ControlCuePlayer& play) {
    KeyboardMenu(parent, game, background, still, play).exec();
}
} // namespace boarder
