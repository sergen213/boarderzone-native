#include "controller_name.hpp"
#include "menu_art.hpp"
#include "menu_view.hpp"
#include "player_profiles.hpp"
#include "race_menu.hpp"
#include "sound.hpp"
#include "sound_options.hpp"
#include "world_config.hpp"
#include <QApplication>
#include <QDialog>
#include <QFile>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <algorithm>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <vector>

namespace {
using namespace boarder;
constexpr int scale = 2;
constexpr QRect heading(280, 12, 1100, 100);
constexpr QRect warning(24, 1328, 1400, 192);

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
void write_sample(const fs::path& path, std::string_view bytes) {
    std::ofstream file(path, std::ios::binary);
    if (!file.write(bytes.data(), bytes.size())) throw std::runtime_error("Cannot write menu sound fixture");
}
QImage frame(QWidget& widget) {
    QImage picture(widget.size(), QImage::Format_RGB32);
    widget.render(&picture);
    return picture;
}
void mouse(QWidget& menu, QEvent::Type type, QPointF menu_point, Qt::MouseButtons held,
           double canvas_scale = scale, QPointF origin = {}) {
    const QPointF pos = origin + menu_point * canvas_scale;
    QMouseEvent event(type, pos, menu.mapToGlobal(pos),
                      type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, held, Qt::NoModifier);
    QApplication::sendEvent(&menu, &event);
}
void down(QWidget& menu, QPointF p) { mouse(menu, QEvent::MouseButtonPress, p, Qt::LeftButton); }
void up(QWidget& menu, QPointF p) { mouse(menu, QEvent::MouseButtonRelease, p, Qt::NoButton); }
void drag(QWidget& menu, QPointF p) { mouse(menu, QEvent::MouseMove, p, Qt::LeftButton); }
void key(QWidget& menu, int code, const QString& text = {}) {
    QKeyEvent event(QEvent::KeyPress, code, Qt::NoModifier, text);
    QApplication::sendEvent(&menu, &event);
}
QPointF pos(glm::vec2 xy) { return {xy.x, xy.y}; }
const MenuButton& button(const MenuPage& page, std::string_view id) {
    const auto it = std::ranges::find(page.buttons, id, &MenuButton::action);
    if (it == page.buttons.end()) throw std::runtime_error("Cannot find stock menu button");
    return *it;
}
QRect pixels(QRectF bounds) {
    return QRectF(bounds.topLeft() * scale, bounds.size() * scale).toAlignedRect().adjusted(-5, -5, 5, 5);
}
void check_translation(const QImage& before, const QImage& after, const MenuSprite& sprite, QPointF location,
                       const MenuFont& font, QPointF label_offset, std::string_view label) {
    const auto clip = pixels(sprite.bounds(location));
    const auto layer = [&](auto draw) {
        QImage image(clip.size(), QImage::Format_ARGB32);
        image.fill(Qt::transparent);
        {
            QPainter painter(&image);
            painter.translate(-clip.x(), -clip.y());
            painter.scale(scale, scale);
            painter.setRenderHint(QPainter::SmoothPixmapTransform);
            draw(painter);
        }
        return image;
    };
    const auto artwork = layer([&](QPainter& p) { sprite.draw(p, location); });
    const auto caption = layer([&](QPainter& p) { font.draw_button(p, sprite.bounds(location), label_offset, label); });
    const auto raised = before.copy(clip), lowered = after.copy(clip);
    constexpr int delta = 3; // Original 1.5 units at 2× canvas scale.
    const auto color_distance = [](QRgb a, QRgb b) {
        return std::max({std::abs(qRed(a) - qRed(b)), std::abs(qGreen(a) - qGreen(b)), std::abs(qBlue(a) - qBlue(b))});
    };
    int artwork_samples = 0, caption_edges = 0, moved_edges = 0;
    for (int y = delta; y + delta < clip.height(); ++y) for (int x = delta; x + delta < clip.width(); ++x) {
        const auto pixel = raised.pixel(x, y);
        const auto stationary = lowered.pixel(x, y);
        const bool follows_press = pixel == lowered.pixel(x + delta, y + delta);
        const auto text = qAlpha(caption.pixel(x, y));
        const auto old_text = qAlpha(caption.pixel(x - delta, y - delta));
        const auto plate = artwork.pixel(x, y);
        const auto old_plate = artwork.pixel(x - delta, y - delta);
        if (follows_press && pixel != stationary && text == 0 && old_text == 0 &&
            qAlpha(plate) == 255 && qAlpha(old_plate) == 0) ++artwork_samples;
        // The filtered glyph shadow extends past the opaque stroke. Sample
        // strong alpha changes over opaque plate pixels of similar colors,
        // then exclude any color change that moving only the plate could make.
        if (qAlpha(plate) != 255 || qAlpha(old_plate) != 255 || std::abs(text - old_text) < 80) continue;
        const auto plate_change = color_distance(plate, old_plate);
        if (plate_change > 16) continue;
        ++caption_edges;
        if (follows_press && color_distance(pixel, stationary) > plate_change + 1) ++moved_edges;
    }
    require(artwork_samples >= 8, "Button artwork did not move by the press displacement");
    require(caption_edges >= 8 && moved_edges == caption_edges, "Caption did not move with the button artwork");
}

void check_expanded_menu(QDialog& menu, const Installation& game) {
    const auto varied = [](const QImage& image, QRect area) {
        const auto first = image.pixel(area.topLeft());
        for (int y = area.top(); y <= area.bottom(); y += 3)
            for (int x = area.left(); x <= area.right(); x += 3)
                if (image.pixel(x, y) != first) return true;
        return false;
    };
    menu.resize(1024, 768);
    const auto classic = frame(menu);
    menu.resize(1366, 768);
    const auto wide = frame(menu);
    require(wide.copy(171, 0, 1024, 768) == classic, "Wide menu moved or stretched the original canvas");
    require(varied(wide, {0, 0, 171, 768}) && varied(wide, {1195, 0, 171, 768}),
            "Wide menu replaced the extended artwork with side bars");

    menu.resize(1024, 820);
    const auto tall = frame(menu);
    require(tall.copy(0, 26, 1024, 768) == classic, "Tall menu moved or stretched the original canvas");
    require(varied(tall, {0, 794, 1024, 26}), "Tall menu replaced the extended artwork with a bottom bar");

    menu.resize(1366, 768);
    const auto home = menu_page(game, menu_captions(game), "ID_MAIN_MENU");
    const auto& arcade = button(home, "ID_ARCADE_MENU");
    MenuSprites sprites;
    load_menu_sprites(sprites, game, arcade.mesh);
    const auto center = sprites.at(arcade.mesh).bounds(pos(arcade.position)).center();
    const auto click = [&](QPointF at) {
        mouse(menu, QEvent::MouseButtonPress, at, Qt::LeftButton, 1, {171, 0});
        mouse(menu, QEvent::MouseButtonRelease, at, Qt::NoButton, 1, {171, 0});
    };
    click({-100, center.y()});
    require(frame(menu) == wide, "Clicking extended artwork activated a control");
    click(center);
    require(frame(menu).copy(390, 12, 560, 62) != wide.copy(390, 12, 560, 62),
            "Clicking the centered Arcade button missed its wide-menu hit bounds");
}

void check_press_lifecycle(QDialog& menu, const Installation& game, const fs::path& sample) {
    menu.resize(1024 * scale, 768 * scale);
    const auto captions = menu_captions(game);
    const auto home = menu_page(game, captions, "ID_MAIN_MENU");
    const auto arcade = menu_page(game, captions, "ID_ARCADE_MENU");
    const auto dialog = menu_selection_page(game, captions, "ID_ARE_YOU_SURE_DIALOG");
    const auto& first = button(home, "ID_ARCADE_MENU");
    const auto& second = button(home, "ID_OPTIONS_MENU");
    const auto& dummy = button(arcade, "ID_DUMMY");
    MenuSprites sprites;
    for (const auto& mesh : {first.mesh, second.mesh, dummy.mesh, dialog.controls.front().mesh})
        if (!sprites.contains(mesh)) load_menu_sprites(sprites, game, mesh);
    load_menu_sprites(sprites, game, dialog.mesh, {}, dialog.mesh);
    const auto& plate = sprites.at(first.mesh + "_focus");
    const auto bounds = plate.bounds(pos(first.position));
    const auto first_center = bounds.center();
    const auto second_center = sprites.at(second.mesh).bounds(pos(second.position)).center();
    const auto first_clip = pixels(bounds);
    const auto dummy_center = sprites.at(dummy.mesh).bounds(pos(dummy.position)).center();
    const auto dialog_clip = pixels(sprites.at(dialog.mesh).bounds(pos(dialog.position)));
    const auto prompt_center = [&](int i) {
        const auto& item = dialog.controls[i];
        return sprites.at(item.mesh).bounds(pos(dialog.position + item.position)).center();
    };
    const auto offsets = read_settings(game.require("supreme/main_menu/main_menu/menu_text_offsets.txt"));
    const auto label_offset = vector3(offsets, "button_label_offset");
    MenuFont font(game, {});
    font.include(first.label);

    const auto rest = frame(menu);
    down(menu, first_center);
    const auto lowered = frame(menu);
    check_translation(rest, lowered, plate, pos(first.position), font, {label_offset.x, label_offset.y}, first.label);
    const auto first_warning = lowered.copy(warning);
    require(first_warning != rest.copy(warning), "Press cue was not requested on button down");

    // Invalid media is rejected before an audio device opens. Distinct decoding
    // errors let us observe when the configured cue is requested again.
    write_sample(sample, ".snd");
    drag(menu, first_center + QPointF(5, 0));
    require(frame(menu).copy(warning) == first_warning, "Holding within the button replayed the press cue");
    drag(menu, second_center);
    require(frame(menu).copy(first_clip) == rest.copy(first_clip), "Leaving the button did not raise it in place");
    drag(menu, first_center);
    const auto reentered = frame(menu);
    require(reentered.copy(first_clip) == lowered.copy(first_clip), "Reentry did not lower the original captured button");
    require(reentered.copy(warning) != first_warning, "Reentry did not request the cue for lowering");
    drag(menu, {-20, 300});
    up(menu, second_center);
    require(frame(menu).copy(heading) == rest.copy(heading), "Release over a different button changed the page");
    require(frame(menu).copy(first_clip) == rest.copy(first_clip), "Cancelled press left the button displaced");

    down(menu, first_center);
    QEvent lost_capture(QEvent::WindowDeactivate);
    QApplication::sendEvent(&menu, &lost_capture);
    up(menu, first_center);
    require(frame(menu).copy(first_clip) == rest.copy(first_clip), "Window deactivation did not cancel the held press");
    require(frame(menu).copy(heading) == rest.copy(heading), "Stale release after deactivation changed the page");

    down(menu, first_center);
    key(menu, Qt::Key_Escape);
    const auto prompt = frame(menu).copy(dialog_clip);
    require(prompt != rest.copy(dialog_clip), "Escape did not open the quit confirmation");
    up(menu, prompt_center(0));
    require(menu.isVisible() && frame(menu).copy(dialog_clip) == prompt, "Old press activated Yes on the new dialog");
    mouse(menu, QEvent::MouseMove, prompt_center(1), Qt::NoButton);
    const auto no_raised = frame(menu).copy(dialog_clip);
    down(menu, prompt_center(1));
    require(frame(menu).copy(dialog_clip) != no_raised, "Quit confirmation did not lower its button");
    up(menu, prompt_center(1));
    require(frame(menu).copy(dialog_clip) == rest.copy(dialog_clip), "Clicking No did not dismiss the dialog cleanly");

    down(menu, first_center);
    // This pixel overlaps only the still-lowered plate, not its raised bounds.
    up(menu, {bounds.right() + .75, first_center.y()});
    const auto arcade_frame = frame(menu);
    require(arcade_frame.copy(heading) != rest.copy(heading), "Release did not use the lowered button's hit bounds");
    require(arcade_frame.copy(warning) == rest.copy(warning), "The button click replayed its press cue on release");
    down(menu, dummy_center);
    require(frame(menu) == arcade_frame, "Dummy menu plate moved, played a cue or received focus");
    up(menu, dummy_center);
    require(frame(menu) == arcade_frame, "Dummy menu plate changed the page on release");

    key(menu, Qt::Key_Escape);
    require(frame(menu).copy(heading) == rest.copy(heading), "Keyboard back did not restore the main page");
    key(menu, Qt::Key_Control);
    const auto keyboard = frame(menu);
    require(keyboard.copy(heading) == arcade_frame.copy(heading) && keyboard.copy(warning) != arcade_frame.copy(warning),
            "Accept shortcut did not activate the focused button with its cue");
}

void check_arcade_key_cues(QDialog& menu, const Installation& game, const fs::path& press_sample,
                           const fs::path& type_sample) {
    const auto captions = menu_captions(game);
    const auto arcade = menu_page(game, captions, "ID_ARCADE_MENU");
    constexpr auto action = "ID_ARCADE_RACE_SEQUENCE";
    const auto pages = menu_sequence(game, action);
    const auto rider = menu_selection_page(game, captions, pages.at(1));
    const auto& entry = button(arcade, action);
    const auto field = std::ranges::find(rider.controls, std::string_view("ID_ARCADE_PLAYER_NAME"), &MenuSelectionControl::id);
    require(field != rider.controls.end(), "Cannot find the stock Arcade name field");
    MenuSprites sprites;
    for (const auto& mesh : {entry.mesh, field->mesh})
        if (!sprites.contains(mesh)) load_menu_sprites(sprites, game, mesh);
    QSettings prefs("boarderzone-native", "viewer");
    prefs.setValue("originalMenu/name", "123456789");
    const auto name = [&] { return prefs.value("originalMenu/name").toString(); };

    const auto entry_center = sprites.at(entry.mesh).bounds(pos(entry.position)).center();
    write_sample(press_sample, "not AU");
    down(menu, entry_center);
    up(menu, entry_center);
    // Both pages say Arcade. The second line identifies the active selector.
    const QRect subtitle(300, 160, 1100, 84);
    const auto track_subtitle = frame(menu).copy(subtitle);
    key(menu, Qt::Key_Return);
    const auto field_center = sprites.at(field->mesh).bounds(pos(field->position)).center();
    mouse(menu, QEvent::MouseMove, field_center, Qt::NoButton);
    const auto before = frame(menu);
    require(before.copy(subtitle) != track_subtitle, "Cannot reach the Arcade rider page");

    write_sample(type_sample, ".snd");
    key(menu, Qt::Key_A, "a");
    const auto rejected = frame(menu);
    require(rejected.copy(warning) != before.copy(warning) && name() == "123456789",
            "The full, focused name field failed to play the typing cue without accepting another letter");

    write_sample(press_sample, "not AU");
    down(menu, field_center);
    up(menu, field_center);
    require(frame(menu).copy(warning) == rejected.copy(warning), "Clicking the text field played a button press cue");

    write_sample(type_sample, "not AU");
    key(menu, Qt::Key_Return);
    const auto entered = frame(menu);
    require(entered.copy(subtitle) == before.copy(subtitle) && entered.copy(warning) != rejected.copy(warning),
            "Enter on the Arcade name field did not request the typing cue in place");
    write_sample(type_sample, ".snd");
    key(menu, Qt::Key_Escape);
    const auto escaped = frame(menu);
    require(escaped.copy(subtitle) == before.copy(subtitle) && escaped.copy(warning) != entered.copy(warning),
            "Escape on the focused name field left the page or did not request the typing cue");
    key(menu, Qt::Key_Backspace);
    require(name() == "12345678", "Enter or Escape dropped focus from the name field");
    key(menu, Qt::Key_Up);
    key(menu, Qt::Key_Escape);
    require(frame(menu).copy(subtitle) == track_subtitle && name() == "12345678",
            "Keyboard navigation could not leave the name field or backing out reverted the name");
}

void request_name(QDialog& menu, std::initializer_list<int> commands = {}) {
    struct EditorWatch : QObject {
        QDialog& menu;
        std::initializer_list<int> commands;
        std::exception_ptr failure;
        int shown = 0;
        bool closed = false;

        EditorWatch(QDialog& menu, std::initializer_list<int> commands) : menu(menu), commands(commands) {}

        bool eventFilter(QObject* object, QEvent* event) override {
            if (event->type() != QEvent::Show) return false;
            auto* editor = qobject_cast<QDialog*>(object);
            if (!editor || editor == &menu) return false;
            ++shown;
            // Dispatch only after this Show, once exec() is ready to handle Done or Cancel.
            QMetaObject::invokeMethod(editor, [this, editor] {
                try {
                    require(editor->objectName() == "controllerNameEditor" && editor->parentWidget() == &menu,
                            "The name request opened the wrong dialog");
                    for (const int command : commands) {
                        require(editor->isVisible(), "The controller name editor closed before the last command");
                        key(*editor, command);
                    }
                    closed = !editor->isVisible();
                } catch (...) {
                    failure = std::current_exception();
                }
                if (editor->isVisible()) editor->done(QDialog::Rejected);
            }, Qt::QueuedConnection);
            return false;
        }
    } watch(menu, commands);

    QEvent request(controller_name_request());
    request.ignore();
    qApp->installEventFilter(&watch);
    QApplication::sendEvent(&menu, &request);
    qApp->removeEventFilter(&watch);
    if (watch.failure) std::rethrow_exception(watch.failure);
    if (commands.size()) {
        require(watch.shown == 1 && request.isAccepted(), "The focused name did not open the controller editor");
        require(watch.closed, "The last controller name command did not close the editor");
    } else {
        require(watch.shown == 0 && !request.isAccepted(), "The name request was handled outside a focused name field");
    }
}

void check_controller_names(QDialog& menu, const Installation& game, const fs::path& root) {
    menu.resize(1024 * scale, 768 * scale);
    const auto captions = menu_captions(game);
    const auto home = menu_page(game, captions, "ID_MAIN_MENU");
    MenuSprites sprites;
    const auto bounds = [&](const auto& control) {
        if (!sprites.contains(control.mesh)) load_menu_sprites(sprites, game, control.mesh);
        return sprites.at(control.mesh).bounds(pos(control.position));
    };
    const auto control = [](const MenuSelectionPage& page, std::string_view id) -> const MenuSelectionControl& {
        const auto found = std::ranges::find(page.controls, id, &MenuSelectionControl::id);
        require(found != page.controls.end(), "Cannot find a stock player setup control");
        return *found;
    };
    const auto layout = [&](const auto& id) { return menu_selection_page(game, captions, id); };
    const auto click = [&](const auto& item) {
        const auto center = bounds(item).center();
        down(menu, center);
        up(menu, center);
    };
    const auto focus = [&](const auto& item) {
        mouse(menu, QEvent::MouseMove, bounds(item).center(), Qt::NoButton);
    };
    QSettings saved("boarderzone-native", "viewer");
    const auto solo_name = [&] { return saved.value("originalMenu/name").toString(); };
    saved.setValue("originalMenu/name", "12345678");

    request_name(menu);
    const auto arcade = menu_page(game, captions, "ID_ARCADE_MENU");
    constexpr auto race = "ID_ARCADE_RACE_SEQUENCE";
    const auto arcade_pages = menu_sequence(game, race);
    const auto track = layout(arcade_pages.at(0));
    const auto rider = layout(arcade_pages.at(1));
    const auto& arcade_field = control(rider, "ID_ARCADE_PLAYER_NAME");
    const auto enter_arcade_rider = [&] {
        click(button(arcade, race));
        request_name(menu);
        click(control(track, "ID_OK"));
        request_name(menu);
        focus(arcade_field);
    };
    const auto leave_arcade_setup = [&] {
        click(control(rider, "ID_BACK"));
        click(control(track, "ID_BACK"));
    };
    click(button(home, "ID_ARCADE_MENU"));
    enter_arcade_rider();
    request_name(menu, {Qt::Key_Space, Qt::Key_Down, Qt::Key_Down, Qt::Key_Right, Qt::Key_Right, Qt::Key_Right,
                        Qt::Key_Right, Qt::Key_Right, Qt::Key_Right, Qt::Key_Return, Qt::Key_Right, Qt::Key_Return,
                        Qt::Key_Tab});
    require(solo_name() == QStringLiteral("12345678å"),
            "Arcade did not save nine characters including the lowercase Latin-1 name letter");
    request_name(menu, {Qt::Key_PageUp, Qt::Key_Return, Qt::Key_Escape});
    require(solo_name() == QStringLiteral("12345678å"), "Cancel applied the controller's Arcade name draft");

    leave_arcade_setup();
    enter_arcade_rider();
    request_name(menu, {Qt::Key_Backspace, Qt::Key_Tab});
    require(solo_name() == "12345678", "The controller name did not survive backing out of Arcade setup");
    request_name(menu, {Qt::Key_PageUp, Qt::Key_Tab});
    require(solo_name() == "Your Name", "An empty controller name did not select the Arcade fallback");
    leave_arcade_setup();
    enter_arcade_rider();
    request_name(menu, {Qt::Key_Return, Qt::Key_Tab});
    require(solo_name() == "A", "Reopening the cleared Arcade field edited the fallback instead of the blank name");
    leave_arcade_setup();
    click(button(arcade, "ID_BACK"));

    click(button(home, "ID_CHAMPIONSHIP_SEQUENCE"));
    request_name(menu);
    constexpr auto create_profile = "ID_CREATE_PLAYER_SEQUENCE";
    click(control(layout("ID_CHOOSE_PLAYER"), create_profile));
    const auto profile_pages = menu_sequence(game, create_profile);
    const auto character = layout(profile_pages.at(0));
    focus(control(character, "ID_PLAYER_1_NAME"));
    request_name(menu, {Qt::Key_PageUp, Qt::Key_Return, Qt::Key_Right, Qt::Key_Return, Qt::Key_Tab});
    click(control(character, "ID_OK"));
    click(control(layout(profile_pages.at(1)), "ID_OK"));
    const PlayerProfiles profiles(game, root);
    const auto folders = profiles.folders();
    require(folders.size() == 1, "Championship did not create the new player profile");
    const auto profile = profiles.read(fs::path(QFile::encodeName(folders.front()).constData()));
    require(profile.career.human.name == "AB" && solo_name() == "A",
            "Championship did not save the controller-entered profile name separately from Arcade");
    key(menu, Qt::Key_Escape);

    constexpr auto network_menu = "ID_MULTIPLAYER_NETWORK_RACE_MENU";
    constexpr auto host_name = "originalMenu/network/hostName";
    constexpr auto guest_name = "originalMenu/network/guestName";
    saved.setValue(host_name, "HostRider");
    saved.setValue(guest_name, "Guest");
    click(button(home, network_menu));
    const auto network = menu_page(game, captions, network_menu);
    for (const auto* sequence : {"ID_MULTIPLAYER_NETWORK_RACE_START_GAME_SEQUENCE",
                                 "ID_MULTIPLAYER_NETWORK_RACE_JOIN_GAME_SEQUENCE"}) {
        const auto pages = menu_sequence(game, sequence);
        const auto player = layout(pages.at(1));
        const auto& field = control(player, "ID_NET_PLAYER_NAME");
        const auto field_pixels = pixels(bounds(field));
        const auto field_image = [&] { return frame(menu).copy(field_pixels); };

        click(button(network, sequence));
        request_name(menu);
        key(menu, Qt::Key_Return);
        focus(field);
        const auto original = field_image();
        request_name(menu, {Qt::Key_PageUp, Qt::Key_Return, Qt::Key_Tab});
        const auto draft = field_image();
        require(draft != original, "Accepting the controller editor did not change the visible network rider name");
        request_name(menu, {Qt::Key_PageUp, Qt::Key_Escape});
        require(field_image() == draft, "Cancel changed the visible network rider name");

        click(control(player, "ID_BACK"));
        key(menu, Qt::Key_Return);
        focus(field);
        require(field_image() == draft, "Returning from the network picker lost the rider name draft");
        request_name(menu, {Qt::Key_PageUp, Qt::Key_Tab});
        const auto blank = field_image();
        require(blank != draft && blank != original,
                "Clearing the network name restored a default instead of displaying an empty field");
        click(control(player, "ID_OK"));
        focus(field);
        key(menu, Qt::Key_A, "A");
        require(field_image() == draft, "The empty network name advanced setup, or the modal and keyboard names differ");
        click(control(player, "ID_BACK"));
        key(menu, Qt::Key_Escape);
    }
    require(saved.value(host_name).toString() == "HostRider" && saved.value(guest_name).toString() == "Guest" &&
            solo_name() == "A", "Leaving network setup saved its unconfirmed nickname or changed the Arcade name");
}

void check_sound_press(const Installation& game) {
    QSettings settings("boarderzone-native", "viewer");
    settings.setValue("sound/effects", 63);
    settings.setValue("sound/voices", 17);
    settings.setValue("sound/music", 62);
    const auto saved = [&](const char* key) { return settings.value(key).toInt(); };

    QWidget parent;
    parent.resize(1024 * scale, 768 * scale);
    const auto page = menu_selection_page(game, menu_captions(game), "ID_OPTIONS_SOUND");
    const auto templates = read_settings(game.require("data/main_menu/templates/page_list.txt"));
    MenuFilms films;
    MenuBackdrop backdrop(game, page.background_template, films, &parent, block(templates, page.background_template));
    MenuSprites sprites;
    const auto bounds = [&](std::string_view id) {
        const auto item = std::ranges::find(page.controls, id, &MenuSelectionControl::id);
        require(item != page.controls.end(), "Missing stock Sound control");
        if (!sprites.contains(item->mesh)) load_menu_sprites(sprites, game, item->mesh);
        return sprites.at(item->mesh).bounds(pos(item->position));
    };
    const auto music_off = bounds("ID_MUSIC_VOLUME_SELECTION_0").center();
    const auto music_checked = pixels(bounds("ID_MUSIC_VOLUME_SELECTION_2"));
    const auto sound_off = bounds("ID_SOUND_VOLUME_SELECTION_0").center();
    const auto sound_max = bounds("ID_SOUND_VOLUME_SELECTION_4").center();
    const auto back = bounds("ID_BACK").center();
    const QPointF outside(2, 2);

    std::vector<float> presses, masters;
    std::exception_ptr failure;
    QTimer::singleShot(0, &parent, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        try {
            require(dialog && dialog->parentWidget() == &parent, "Sound did not open a modal dialog");
            dialog->resize(parent.size());
            mouse(*dialog, QEvent::MouseMove, music_off, Qt::NoButton);
            const auto original = frame(*dialog).copy(music_checked);
            down(*dialog, music_off);
            const auto preview = frame(*dialog).copy(music_checked);
            require(preview != original && masters == std::vector{0.f} && saved("sound/music") == 62,
                    "Holding Music Off did not audition it without saving");
            drag(*dialog, outside);
            require(frame(*dialog).copy(music_checked) == original && masters == std::vector{0.f, .62f},
                    "Dragging off Music Off did not restore the previous choice and exact gain");
            drag(*dialog, music_off);
            require(frame(*dialog).copy(music_checked) == preview && masters.back() == 0.f,
                    "Dragging back into Music Off did not reapply the preview");
            up(*dialog, outside);
            require(masters.back() == .62f && saved("sound/music") == 62,
                    "Releasing outside Music Off retained its preview");
            down(*dialog, music_off);
            QEvent capture_lost(QEvent::WindowDeactivate);
            QApplication::sendEvent(dialog, &capture_lost);
            up(*dialog, music_off);
            require(masters.back() == .62f && saved("sound/music") == 62,
                    "Capture loss did not restore Music after a stale release");
            masters.clear();
            presses.clear();
            down(*dialog, music_off);
            up(*dialog, music_off);
            require(masters == std::vector{0.f} && presses == std::vector{.63f} && saved("sound/music") == 0,
                    "A completed Music click replayed its preview or failed to save");

            presses.clear();
            down(*dialog, sound_off);
            drag(*dialog, outside);
            drag(*dialog, sound_off);
            require(presses == std::vector{.63f, 0.f, .63f} &&
                    saved("sound/effects") == 63 && saved("sound/voices") == 17,
                    "Sound preview used the wrong pre-change cue gain or wrote settings");
            QEvent ungrab(QEvent::UngrabMouse);
            QApplication::sendEvent(dialog, &ungrab);
            up(*dialog, sound_off);
            down(*dialog, sound_off);
            up(*dialog, sound_off);
            require(presses == std::vector{.63f, 0.f, .63f, .63f} &&
                    saved("sound/effects") == 0 && saved("sound/voices") == 0,
                    "A lost Sound capture persisted or failed to restore the gain before the next press");
            mouse(*dialog, QEvent::MouseMove, sound_max, Qt::NoButton);
            key(*dialog, Qt::Key_Control);
            require(presses.back() == 0.f && saved("sound/effects") == 100 && saved("sound/voices") == 100,
                    "Accept did not change Sound using the still-muted cue gain");

            presses.clear();
            down(*dialog, back);
            require(dialog->isVisible() && presses == std::vector{1.f}, "Back did not request its cue on down");
            up(*dialog, back);
            require(!dialog->isVisible() && presses == std::vector{1.f}, "Back replayed its cue on release");
        } catch (...) {
            failure = std::current_exception();
            if (dialog) dialog->done(0);
        }
    });
    show_sound_options(&parent, game, backdrop, backdrop.transition().still_frame(),
                       [&](MenuSoundAction action, float gain) {
                           if (action == MenuSoundAction::press) presses.push_back(gain);
                       },
                       [&](float gain) { masters.push_back(gain); });
    if (failure) std::rethrow_exception(failure);
    require(saved("sound/music") == 0 && saved("sound/effects") == 100,
            "Committed volumes were not retained after closing Sound");
}

void check_hall_return(const Installation& game, const fs::path& root) {
    using Action = RaceMenu::Action;
    constexpr auto hall = "ID_HALL_OF_FAME_SEQUENCE";
    constexpr auto credits = "TEXT_ID_CREDITS";
    QSettings prefs("boarderzone-native", "viewer");
    prefs.setValue("originalMenu/environment", "alpine");
    prefs.setValue("originalMenu/difficulty", "easy");
    prefs.setValue("originalMenu/hallTrack", 0);

    MenuFont font(game, {});
    MenuSprites sprites;
    const auto captions = menu_captions(game);
    const auto choose = [](RaceMenu& menu, std::string_view id, std::string_view mesh = {}) {
        const auto& controls = menu.page().controls;
        const auto found = std::ranges::find_if(controls, [&](const auto& control) {
            return control.id == id && (mesh.empty() || control.mesh == mesh);
        });
        require(found != controls.end(), "Cannot find stock Hall of Fame control");
        return menu.choose(int(found - controls.begin()));
    };
    const auto render_setup = [](const RaceMenu& menu) {
        require(menu.page().subtitle_id == "ID_LABEL_CHOOSE_TRACK", "Did not return to the Hall of Fame track setup");
        QImage image(1024, 768, QImage::Format_ARGB32);
        image.fill(Qt::transparent);
        {
            QPainter painter(&image);
            menu.draw(painter, -1, 0, true);
        }
        return image;
    };

    QImage selected_setup;
    {
        RaceMenu menu(game, root, font, sprites, captions, hall, true);
        choose(menu, "ID_ENVIRONMENT_SELECTION_ENVIRONMENT_3");
        const auto village_easy = render_setup(menu);
        choose(menu, "ID_HALL_OF_FAME_TRACK_SELECTION_TRACK_2");
        selected_setup = render_setup(menu);
        require(selected_setup != village_easy, "Hall of Fame could not select Hard independently of Arcade");
        require(choose(menu, credits) == Action::page && menu.page().title_id == credits,
                "Credits did not open from Hall of Fame setup");
        require(choose(menu, "ID_BACK", "forward_button") == Action::page && render_setup(menu) == selected_setup,
                "The Credits forward arrow did not return to the selected Hall of Fame setup");
        require(menu.back() == Action::back, "Cancel did not leave Hall of Fame setup without opening results");
    }

    RaceMenu arcade(game, root, font, sprites, captions, "ID_ARCADE_RACE_SEQUENCE", true);
    require(arcade.loading().course == "data/levels/village/tracks/easy/resource_config.txt",
            "Arcade did not retain its Easy track and the village from the canceled Hall of Fame setup");

    RaceMenu reopened(game, root, font, sprites, captions, hall, true);
    require(render_setup(reopened) == selected_setup, "Reopening Hall of Fame lost the selected venue or track");
    require(choose(reopened, "ID_OK") == Action::page &&
            std::ranges::any_of(reopened.page().controls, [](const auto& control) {
                return control.id == "TEXT_ID_SELECTED_TRACK";
            }), "Hall of Fame Forward did not open the selected track's standings");
    require(choose(reopened, "ID_BACK") == Action::page && render_setup(reopened) == selected_setup,
            "Back from Hall of Fame standings did not restore the track selection");
    require(choose(reopened, "ID_OK") == Action::page && choose(reopened, "ID_OK") == Action::back,
            "Forward from Hall of Fame standings did not leave the sequence");
}
void with_original_menu(const fs::path& root, const std::vector<fs::path>& overlays, auto check) {
    std::exception_ptr failure;
    bool checked = false;
    QTimer::singleShot(0, qApp, [&] {
        auto* menu = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        try {
            require(menu != nullptr, "The game menu did not show a modal window");
            check(*menu);
            checked = true;
        } catch (...) {
            failure = std::current_exception();
        }
        if (menu) menu->done(0);
        else QApplication::exit(1);
    });
    auto ride = +[](const Installation&, NetworkSession&, const QScreen*) -> nlohmann::json {
        throw std::runtime_error("Unexpected network race launch from the game menu");
    };
    auto race = +[](const QStringList&) -> nlohmann::json {
        throw std::runtime_error("Unexpected solo race launch from the game menu");
    };
    show_original_menu(root, overlays, {}, *ride, *race);
    if (failure) std::rethrow_exception(failure);
    require(checked, "The game menu closed before running its checks");
}
} // namespace

int main(int argc, char** argv) try {
    QApplication app(argc, argv);
    QTemporaryDir temporary;
    if (!temporary.isValid() || argc != 2) return 1;
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, temporary.path());
    qputenv("XDG_DATA_HOME", temporary.path().toUtf8());
    QSettings settings("boarderzone-native", "viewer");
    settings.setValue("openingMovie", 2);
    settings.setValue("reduceMenuMotion", true);
    settings.setValue("menuSize", 75);
    settings.setValue("sound/music", 0);
    settings.sync();
    qputenv("SDL_AUDIO_DRIVER", "dummy");

    const fs::path work(temporary.path().toStdString());
    fs::path root = fs::canonical(argv[1]);
    if (!fs::is_directory(root)) {
        import_game(root, work / "Game", {});
        root = work / "Game";
    }
    const Installation game(root);
    const auto overlay = work / "Overlay";
    const auto dir = overlay / "Data/Main_Menu/Sounds";
    fs::create_directories(dir);
    const auto sample = dir / "test-press.au";
    const auto type_sample = dir / "test-type.au";
    write_sample(dir / "Sound_Config.txt", "pressed_sound = \"Data/Main_Menu/Sounds/test-press.au\";\n"
                                          "key_pressed_sound = \"Data/Main_Menu/Sounds/test-type.au\";\n");
    write_sample(sample, "not AU");
    write_sample(type_sample, ".snd");

    with_original_menu(root, {}, [&](QDialog& menu) { check_expanded_menu(menu, game); });
    with_original_menu(root, {overlay}, [&](QDialog& menu) {
        check_press_lifecycle(menu, game, sample);
        check_arcade_key_cues(menu, game, sample, type_sample);
        check_hall_return(game, root);
    });
    with_original_menu(root, {}, [&](QDialog& menu) { check_controller_names(menu, game, root); });
    check_sound_press(game);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
