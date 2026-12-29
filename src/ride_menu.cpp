#include "ride_menu.hpp"
#include "menu_art.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
bool music(std::string_view action) {
    return action == "ID_IN_GAME_PREV_MUSIC" || action == "ID_IN_GAME_NEXT_MUSIC";
}

bool asks_first(std::string_view action, bool finished) {
    // Quitting the whole series has a separate callback, including during replay.
    if (action == "ID_QUIT_CHAMPIONSHIP" || action == "ID_QUIT_OEE") return true;
    return !finished && (action == "ID_IN_GAME_QUIT_GAME" || action == "ID_QUIT_NETWORK_GAME" ||
                         action == "ID_IN_GAME_RETIRE_RACE" || action == "ID_IN_GAME_SKIP_QUALIFICATION");
}

} // namespace

struct RideMenu::Canvas {
    float scale;
    glm::vec2 offset;

    Canvas(int width, int height)
        : scale(std::min(width / 1024.f, height / 768.f)),
          offset((width - 1024 * scale) * .5f, (height - 768 * scale) * .5f) {}

    glm::vec2 project(glm::vec2 point) const { return offset + scale * point; }
    glm::vec2 pixel(glm::vec2 point) const { return glm::round(project(point)); }
};

RideMenu::RideMenu(const CourseSource& source, std::string_view prefix, bool allow_restart, bool has_music,
                   bool can_save_ghost) {
    const auto& game = source.game;
    const auto strings = menu_captions(game);
    const auto base = "ID_" + std::string(prefix) + "_IN_GAME_";
    const auto offsets = read_settings(game.require("supreme/main_menu/main_menu/menu_text_offsets.txt"));
    const auto label_offset = vector3(offsets, "button_label_offset");
    MenuFont font(game, {});
    MenuSprites sprites;
    std::map<std::string, Picture> pictures;
    const auto upload = [&](const QImage& image, const std::string& name) {
        render::TextureDesc desc;
        desc.width = image.width();
        desc.height = image.height();
        desc.wrapU = desc.wrapV = render::Wrap::Clamp;
        desc.debugName = name;
        desc.pixels = {image.constBits(), static_cast<std::size_t>(image.sizeInBytes())};
        const auto texture = source.renderer.createTexture(desc);
        if (!texture) throw std::runtime_error("Cannot upload menu image: " + name);
        return texture;
    };

    // Bake the FRNK label into each distinct button state once, sharing it
    // between live and finish pages. Neither the painter nor images survive setup.
    auto picture = [&](const std::string& mesh, const std::string& id, const std::string& label,
                       glm::vec2 position, bool dialog = false) {
        auto [entry, inserted] = pictures.try_emplace(mesh + '/' + id);
        if (inserted) {
            const auto& panel = sprites.at(mesh);
            auto image = panel.image.convertToFormat(QImage::Format_RGBA8888);
            if (image.isNull()) throw std::runtime_error("Cannot allocate menu image: " + mesh);
            font.include(label);
            {
                QPainter painter(&image);
                painter.setRenderHint(QPainter::SmoothPixmapTransform);
                if (dialog) {
                    // Menu_Dialog::Locate uses the dialog's own anchor.
                    const auto title = QPointF(16, 30) - panel.origin;
                    font.draw(painter, title, label, 1, image.width() - 2 * title.x());
                } else {
                    font.draw_button(painter, image.rect(), {label_offset.x, label_offset.y}, label);
                }
            }
            entry->second = {upload(image, entry->first), {panel.origin.x(), panel.origin.y()}, {image.width(), image.height()}};
        }
        auto result = entry->second;
        result.position += position;
        return result;
    };

    auto load = [&](Page& page, const std::string& name) {
        auto layout = menu_selection_page(game, strings, name);
        page.reserve(layout.controls.size());
        for (auto& control : layout.controls) {
            const auto& id = control.id;
            if ((!allow_restart && id == "ID_IN_GAME_RESTART") || (!has_music && music(id))) continue;
            const auto& mesh = control.mesh;
            if (!sprites.contains(mesh)) load_menu_sprites(sprites, game, mesh);
            const auto point = layout.position + control.position;
            auto normal = picture(mesh, id, control.label, point);
            auto focused = picture(mesh + "_focus", id, control.label, point);
            // SR_UIT 100107a0/10010909 gets the normal mesh's bounds, not the
            // current render style or the baked texture's padded extent.
            const auto& sprite = sprites.at(mesh);
            const glm::vec2 end(sprite.origin.x() + sprite.mesh_size.width(),
                                sprite.origin.y() + sprite.mesh_size.height());
            page.push_back({std::move(control.id), normal, focused, normal.position, point + end, control.depth});
        }
        if (page.empty()) throw std::runtime_error("No enabled buttons on " + name);
        return layout;
    };
    const auto find_button = [](Page& page, std::string_view action) {
        return std::ranges::find(page, action, &Button::action);
    };
    const auto dialog = [&](Dialog& target, const std::string& name, const std::string& prompt) {
        auto& buttons = target.buttons;
        const auto layout = load(buttons, name);
        // Dialog.HX also contains unused editor samples with unrelated materials.
        if (!sprites.contains(layout.mesh)) load_menu_sprites(sprites, game, layout.mesh, {}, layout.mesh);
        target.panel = picture(layout.mesh, name, strings.at(prompt), layout.position, true);
        const auto yes = find_button(buttons, "ID_YES");
        const auto no = find_button(buttons, "ID_NO");
        if (yes == buttons.end() || no == buttons.end())
            throw std::runtime_error("Incomplete ride dialog: " + name);
        target.yes = int(yes - buttons.begin());
        target.no = int(no - buttons.begin());
    };
    load(live_, base + "MENU");
    load(finish_, base + "FINISH_MENU");
    dialog(confirmation_, "ID_ARE_YOU_SURE_DIALOG", "ID_ARE_YOU_SURE");
    // B 419a4c..419aaa: top-five Time Attack uses its own panel and button positions.
    if (can_save_ghost) dialog(ghost_, "ID_SAVE_ATTACK_PLR_DIALOG", "TEXT_ID_SAVE_GHOST");

    if (prefix == "NETWORK") {
        // G 10121a9c..10121b38: server pause adds its own PAUSE display.
        constexpr std::string_view message = "PAUSE";
        constexpr float scale = 1.25f;
        font.include(message);
        QImage image(int(std::ceil(font.width(message) * scale)) + 32, 64, QImage::Format_RGBA8888);
        if (image.isNull()) throw std::runtime_error("Cannot allocate the network pause label");
        image.fill(QColor(0, 0, 0, 176));
        {
            QPainter painter(&image);
            painter.setRenderHint(QPainter::SmoothPixmapTransform);
            font.draw(painter, {12, 8}, message, scale, image.width());
        }
        pause_label_ = {upload(image, "Network pause"), {(1024 - image.width()) * .5f, 16},
                        {image.width(), image.height()}};
    }

    // Both editions put Quit directly on top of Prev Music on network
    // finish. Reuse the live Quit placement only for that collision.
    auto quit = find_button(finish_, "ID_QUIT_NETWORK_GAME");
    auto prev = find_button(finish_, "ID_IN_GAME_PREV_MUSIC");
    if (quit != finish_.end() && prev != finish_.end() && quit->normal.position == prev->normal.position) {
        const auto live = find_button(live_, quit->action);
        if (live != live_.end()) {
            const auto shift = live->normal.position - quit->normal.position;
            quit->normal.position += shift;
            quit->focused.position += shift;
            quit->hit_min += shift;
            quit->hit_max += shift;
        }
    }
}

void RideMenu::open(RideMenuState state, bool can_restart) {
    // B/E 422480 and 439440: finish runout still uses game mode, not replay mode.
    const bool finish = state.replaying || state.continue_starts_replay();
    auto& buttons = finish ? finish_ : live_;
    for (auto& button : buttons) button.enabled = can_restart || button.action != "ID_IN_GAME_RESTART";
    // These pages have no preferred ID. The first enabled child in the file
    // wins, even when another button is higher on the screen.
    const auto first = std::ranges::find(buttons, true, &Button::enabled);
    if (first == buttons.end()) throw std::runtime_error("No enabled ride menu commands");
    focus_ = int(first - buttons.begin());
    finished_ = finish;
    saving_ghost_ = false;
    back_released_ = true;
    pending_ = -1;
    press_ = Press::idle;
    visible_ = true;
}

bool RideMenu::open_for_shortcut(SDL_Keycode shortcut, RideMenuState state, bool can_restart) {
    // B/E 453770/453760: either Control key opens the finish page only in replay.
    // Backspace remains a recovery key outside playback.
    if (shortcut != SDLK_ESCAPE &&
        (!state.replaying || (shortcut != SDLK_BACKSPACE && shortcut != SDLK_LCTRL && shortcut != SDLK_RCTRL)))
        return false;
    open(state, can_restart);
    return true;
}

void RideMenu::offer_ghost() {
    saving_ghost_ = visible_ = true;
    back_released_ = true;
    focus_ = ghost_.yes;
    pending_ = -1;
    press_ = Press::idle;
}

const RideMenu::Page& RideMenu::page() const {
    if (saving_ghost_) return ghost_.buttons;
    if (pending_ >= 0) return confirmation_.buttons;
    return finished_ ? finish_ : live_;
}

glm::vec2 RideMenu::press_offset(int index) const {
    // Main_Menu 1000cbc0/1000cc40 moves both the renderer and its hit box.
    return glm::vec2(index == focus_ && press_ == Press::inside ? 1.5f : 0.f);
}

bool RideMenu::contains(int index, glm::vec2 point, const Canvas& canvas) const {
    if (index < 0) return false;
    const auto& button = page()[index];
    if (!button.enabled) return false;
    const auto offset = press_offset(index);
    const auto start = canvas.project(button.hit_min + offset);
    const auto end = canvas.project(button.hit_max + offset);
    // The stock mesh renderer's Axis_Box enables X/Y (SR_UIT 10010488).
    // UIT 10003f10 includes both endpoints; there is no pointer Z test here.
    return point.x >= start.x && point.x <= end.x && point.y >= start.y && point.y <= end.y;
}

int RideMenu::hit(glm::vec2 point, const Canvas& canvas) const {
    const auto& buttons = page();
    // UIT 1001a6b0 keeps the first eligible hit at the lowest authored Z.
    int best = -1;
    for (int i = 0; i < int(buttons.size()); ++i) {
        if ((best < 0 || buttons[i].depth < buttons[best].depth) && contains(i, point, canvas)) best = i;
    }
    return best;
}

void RideMenu::focus(int index) {
    if (index == focus_) return;
    press_ = Press::idle; // UIT 10011620 cancels a press when its owner loses focus.
    focus_ = index;
}

void RideMenu::navigate(glm::vec2 direction) {
    if (focus_ < 0) return;
    // UIT Find::Component_In_Dir samples the facing edge and both sides of
    // the inset candidate rectangle, penalizing points on the far side.
    // Work in (forward, transverse) coordinates for all four directions.
    const auto& buttons = page();
    const auto& origin = buttons[focus_].normal;
    const auto center = origin.position + origin.size * .5f;
    const bool vertical = direction.y != 0;
    const glm::vec2 across(vertical, !vertical);
    const float half = glm::dot(origin.size, glm::abs(direction)) * .5f;
    const float reach = half + glm::dot(origin.size, across) * .5f / std::sin(glm::radians(35.f));
    const float slope = std::tan(glm::radians(35.f));
    float best = std::numeric_limits<float>::infinity();
    const int from = focus_;
    int next = from;
    for (int i = 0; i < int(buttons.size()); ++i) {
        if (i == from || !buttons[i].enabled) continue;
        const auto& candidate = buttons[i].normal;
        const auto offset = candidate.position + candidate.size * .5f - center;
        const float along = glm::dot(offset, direction), side = glm::dot(offset, across);
        const float depth = glm::dot(candidate.size, glm::abs(direction)) * .4f;
        const float span = glm::dot(candidate.size, across) * .4f;
        auto sample = [&](float x, float y, float weight) {
            if (x < half - 8 || std::abs(y) > (x + reach) * slope) return;
            const float score = (x * x + y * y) * weight * weight;
            if (score < best) { best = score; next = i; }
        };
        const int rows = vertical ? 4 : 10, columns = vertical ? 10 : 4;
        for (int j = 0; j <= columns; ++j)
            sample(along - depth, side - span + 2 * span * j / columns, 1);
        for (int j = 1; j <= rows; ++j) {
            const float x = along - depth + 2 * depth * j / rows;
            const float weight = 1 + 1.11f * j / rows;
            sample(x, side - span, weight);
            if (j < rows) sample(x, side + span, weight);
        }
    }
    focus(next);
}

std::string_view RideMenu::activate() {
    if (focus_ < 0) return {};
    press_ = Press::idle;
    std::string_view action = page()[focus_].action;
    if (saving_ghost_) {
        saving_ghost_ = false;
    } else if (pending_ >= 0) {
        focus_ = std::exchange(pending_, -1);
        if (action != "ID_YES") return {};
        action = page()[focus_].action;
    } else if (asks_first(action, finished_)) {
        pending_ = focus_;
        focus_ = confirmation_.yes;
        return {};
    }
    if (!music(action)) visible_ = false;
    return action;
}

std::string_view RideMenu::input(const SDL_Event& event, glm::ivec2 window_size, glm::ivec2 drawable_size) {
    if (!visible_) return {};
    const auto pixels = [&](float x, float y) {
        return glm::vec2(x, y) * (glm::vec2(drawable_size) / glm::vec2(window_size));
    };
    if (event.type == SDL_EVENT_KEY_UP) {
        if (event.key.key == SDLK_ESCAPE || event.key.key == SDLK_BACKSPACE) back_released_ = true;
    } else if (event.type == SDL_EVENT_KEY_DOWN) {
        if (event.key.repeat) return {};
        const auto key = event.key.key;
        if (key == SDLK_ESCAPE || key == SDLK_BACKSPACE) {
            // US 453770 / EU 453760: either physical key release rearms the
            // shared shortcut. Controller commands are already discrete edges.
            const bool physical = event.key.scancode != SDL_SCANCODE_UNKNOWN;
            if (physical && !back_released_) return {};
            if (saving_ghost_ || pending_ >= 0) {
                focus_ = (saving_ghost_ ? ghost_ : confirmation_).no;
            } else {
                const auto& buttons = page();
                const auto resume = std::ranges::find(buttons, std::string_view{"ID_CONTINUE"}, &Button::action);
                if (resume == buttons.end()) return {};
                focus_ = int(resume - buttons.begin());
            }
            if (physical) back_released_ = false;
            return activate();
        }
        if (saving_ghost_ && (key == SDLK_Y || key == SDLK_N)) {
            focus_ = key == SDLK_Y ? ghost_.yes : ghost_.no;
            return activate();
        }
        switch (key) {
        case SDLK_UP: navigate({0, -1}); break;
        case SDLK_DOWN: navigate({0, 1}); break;
        case SDLK_LEFT: navigate({-1, 0}); break;
        case SDLK_RIGHT: navigate({1, 0}); break;
        case SDLK_TAB: {
            const auto& buttons = page();
            const int count = int(buttons.size());
            const bool backwards = event.key.mod & SDL_KMOD_SHIFT;
            const int step = backwards ? count - 1 : 1;
            int next = focus_ < 0 ? (backwards ? 0 : count - 1) : focus_;
            do { next = (next + step) % count; } while (!buttons[next].enabled);
            focus(next);
            break;
        }
        // Main_Menu 10019f70: Control, Return and Space trigger the focused control on press.
        case SDLK_LCTRL: case SDLK_RCTRL:
        case SDLK_SPACE:
        case SDLK_RETURN: case SDLK_KP_ENTER: return activate();
        }
    } else if (event.type == SDL_EVENT_MOUSE_MOTION) {
        const int index = hit(pixels(event.motion.x, event.motion.y), Canvas(drawable_size.x, drawable_size.y));
        if (index >= 0 && index != focus_) focus(index);
        else if (press_ != Press::idle)
            // UIT 100113f0/100113d0 raises on exit and lowers again on entry if still armed.
            press_ = index >= 0 ? Press::inside : Press::outside;
    } else if ((event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) &&
               event.button.button == SDL_BUTTON_LEFT) {
        // UIT 100018d0 generates command edges only from pointer button zero.
        const Canvas canvas(drawable_size.x, drawable_size.y);
        const auto point = pixels(event.button.x, event.button.y);
        if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
            if (press_ != Press::idle) return {};
            // UIT 1001a890 tries the active leaf first, then performs a depth pick.
            if (!contains(focus_, point, canvas)) focus(hit(point, canvas));
            if (focus_ >= 0) press_ = Press::inside;
        } else {
            // UIT 1001a860/10011280 releases the armed leaf, never a fresh hit.
            const bool clicked = press_ == Press::inside && contains(focus_, point, canvas);
            press_ = Press::idle;
            if (clicked) return activate();
        }
    } else if (event.type == SDL_EVENT_WINDOW_MOUSE_LEAVE) {
        if (press_ == Press::inside) press_ = Press::outside;
    } else if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
        press_ = Press::idle;
        back_released_ = true;
    }
    return {};
}

void RideMenu::draw(render::IRenderer& renderer, int width, int height, bool shared_pause) const {
    if (!visible_ && !shared_pause) return;
    const Canvas canvas(width, height);
    renderer.setCanvas({width, height}, {0, 0, width, height});
    auto draw = [&](const Picture& picture, glm::vec2 offset = {}) {
        const auto position = picture.position + offset;
        const auto start = canvas.pixel(position);
        const auto end = canvas.pixel(position + picture.size);
        if (end.x > start.x && end.y > start.y)
            renderer.sprite({.texture = picture.texture, .pos = start, .size = end - start});
    };
    if (visible_) {
        if (saving_ghost_) {
            draw(ghost_.panel);
        } else if (pending_ >= 0) {
            for (const auto& button : finished_ ? finish_ : live_)
                if (button.enabled) draw(button.normal);
            draw(confirmation_.panel);
        }
        const auto& buttons = page();
        for (int i = 0; i < int(buttons.size()); ++i)
            if (buttons[i].enabled) draw(i == focus_ ? buttons[i].focused : buttons[i].normal, press_offset(i));
    }
    if (shared_pause) draw(pause_label_);
}
} // namespace boarder
