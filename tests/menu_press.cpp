#include "menu_art.hpp"
#include "menu_view.hpp"
#include "world_config.hpp"
#include <QApplication>
#include <QDialog>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <algorithm>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <stdexcept>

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
void mouse(QWidget& menu, QEvent::Type type, QPointF menu_point, Qt::MouseButtons held) {
    const QPointF pos = menu_point * scale;
    QMouseEvent event(type, pos, menu.mapToGlobal(pos),
                      type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, held, Qt::NoModifier);
    QApplication::sendEvent(&menu, &event);
}
void down(QWidget& menu, QPointF p) { mouse(menu, QEvent::MouseButtonPress, p, Qt::LeftButton); }
void up(QWidget& menu, QPointF p) { mouse(menu, QEvent::MouseButtonRelease, p, Qt::NoButton); }
void drag(QWidget& menu, QPointF p) { mouse(menu, QEvent::MouseMove, p, Qt::LeftButton); }
void key(QWidget& menu, int code) {
    QKeyEvent event(QEvent::KeyPress, code, Qt::NoModifier);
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
} // namespace

int main(int argc, char** argv) try {
    QApplication app(argc, argv);
    QTemporaryDir temporary;
    if (!temporary.isValid() || argc != 2) return 1;
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, temporary.path());
    QSettings settings("boarderzone-native", "viewer");
    settings.setValue("openingMovie", 2);
    settings.setValue("reduceMenuMotion", true);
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
    write_sample(dir / "Sound_Config.txt", "pressed_sound = \"Data/Main_Menu/Sounds/test-press.au\";\n");
    write_sample(sample, "not AU");

    std::exception_ptr failure;
    bool checked = false;
    QTimer::singleShot(0, &app, [&] {
        auto* menu = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        try {
            require(menu != nullptr, "The game menu did not show a modal window");
            check_press_lifecycle(*menu, game, sample);
            checked = true;
        } catch (...) {
            failure = std::current_exception();
        }
        if (menu) menu->done(0);
        else QApplication::exit(1);
    });
    auto ride = +[](const Installation&, NetworkSession&) -> nlohmann::json {
        throw std::runtime_error("Unexpected race launch from the game menu");
    };
    show_original_menu(root, {overlay}, {}, *ride);
    if (failure) std::rethrow_exception(failure);
    return checked ? 0 : 1;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
