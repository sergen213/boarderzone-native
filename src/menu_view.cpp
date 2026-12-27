#include "menu_view.hpp"
#include "menu_art.hpp"
#include "menu_keys.hpp"
#include "graphics_menu.hpp"
#include "detail_menu.hpp"
#include "detail_settings.hpp"
#include "intro_movie.hpp"
#include "keyboard_menu.hpp"
#include "profile_menu.hpp"
#include "club_menu.hpp"
#include "club_event.hpp"
#include "race_menu.hpp"
#include "network_flow.hpp"
#include "music_session.hpp"
#include <nlohmann/json.hpp>
#include "sound.hpp"
#include "sound_options.hpp"
#include "world_config.hpp"
#include <QCoreApplication>
#include <QProcess>
#include <QDialog>
#include <QFile>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QScreen>
#include <QSettings>
#include <QTimer>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
using Clock = std::chrono::steady_clock;
constexpr auto home = "ID_MAIN_MENU";
std::map<std::string, MenuPage> load_pages(const Installation& game, const MenuStrings& strings) {
    std::map<std::string, MenuPage> pages;
    for (const auto id : {home, "ID_ARCADE_MENU", "ID_OPTIONS_MENU", "ID_MULTIPLAYER_NETWORK_RACE_MENU"})
        pages.emplace(id, menu_page(game, strings, id));
    pages.emplace("ID_OEE_SEQUENCE", menu_page(game, strings, "ID_OEE_CHOOSE_HALF_PIPE_OR_STADIUM"));
    // The native host owns the listener for exactly the lobby and race.
    // There is no separately running Windows server to start or stop.
    auto& network = pages.at("ID_MULTIPLAYER_NETWORK_RACE_MENU").buttons;
    std::erase_if(network, [](const auto& button) {
        return button.action == "ID_MULTIPLAYER_NETWORK_RACE_START_SERVER" ||
               button.action == "ID_MULTIPLAYER_NETWORK_RACE_STOP_SERVER";
    });
    return pages;
}
QPointF point(glm::vec2 p) { return {p.x, p.y}; }

class MenuViewer final : public QDialog {
    const Installation& game_;
    const fs::path& root_;
    const std::vector<fs::path>& overlays_;
    const MenuStrings strings_;
    const std::map<std::string, MenuPage> pages_;
    const MenuSelectionPage prompt_dialog_;
    QPointF button_offset_;
    int prompt_focus_ = -1;
    enum class Prompt { exit, load, save } prompt_ = Prompt::exit;
    MenuFont font_;
    MenuPresentation presentation_ = menu_presentation();
    std::optional<IntroMovie> intro_;
    MenuSprites sprites_;
    MenuFilms films_;
    std::map<std::string, MenuBackdrop> backgrounds_;
    const MenuBackdrop* background_ = nullptr;
    const MenuBackdrop* incoming_ = nullptr;
    std::unique_ptr<RaceMenu> selection_;
    std::unique_ptr<ProfileMenu> profiles_;
    std::unique_ptr<ClubSession> session_;
    std::unique_ptr<ClubMenu> club_;
    NetworkRide& ride_;
    std::unique_ptr<NetworkFlow> network_;
    std::unique_ptr<DetailMenu> detail_;
    int return_focus_ = 0;
    QProcess child_;
    QImage loading_;
    QPointF title_, subtitle_;
    float title_scale_, subtitle_scale_;
    std::optional<MenuEntrance> entrance_;
    int last_out_;
    double frame_, out_seconds_;
    Clock::time_point started_;
    enum class Transition { enter, still, leave } transition_ = Transition::still;
    std::string current_ = home, next_;
    int selected_ = 0, pressed_ = -1;
    struct Cue { fs::path file; float volume; } focus_, press_, type_, change_;
    std::unique_ptr<SoundPlayback> sound_;
    float gain_ = 0;
    std::optional<SoundPlayback> music_;
    Clock::time_point music_started_;
    float music_volume_ = 0;
    QTimer tick_;
    QString warning_;

    void size_menu() {
        const auto available = screen()->availableGeometry().size();
        const auto scale = std::min({presentation_.size_percent / 100., available.width() / 960.,
                                     available.height() / 720.});
        resize(qRound(960 * scale), qRound(720 * scale));
    }
    const MenuPage& page() const { return pages_.at(current_); }
    const auto& buttons() const { return page().buttons; }
    QTransform canvas() const {
        const double scale = std::min(width() / 1024., height() / 768.);
        QTransform transform;
        transform.translate((width() - 1024 * scale) / 2, (height() - 768 * scale) / 2);
        return transform.scale(scale, scale);
    }
    const MenuSprite& prompt_button(int index) const {
        const auto& mesh = prompt_dialog_.controls[index].mesh;
        return sprites_.at(index == prompt_focus_ ? mesh + "_focus" : mesh);
    }
    QPointF prompt_position(int index) const {
        return point(prompt_dialog_.position + prompt_dialog_.controls[index].position);
    }
    // A board or character selector temporarily covers the club or player page.
    decltype(auto) active_panel(auto visit) const {
        if (selection_) return visit(*selection_);
        if (network_) return visit(*network_);
        if (detail_) return visit(*detail_);
        if (club_) return visit(*club_);
        return visit(*profiles_);
    }
    bool has_panel() const { return selection_ || network_ || detail_ || profiles_; }
    bool choosing_player() const { return profiles_ && !club_ && !selection_; }
    int hit(QPointF cursor) const {
        const auto pos = canvas().inverted().map(cursor);
        if (!QRectF(0, 0, 1024, 768).contains(pos)) return -1;
        if (prompt_focus_ >= 0) {
            for (int i = int(prompt_dialog_.controls.size()) - 1; i >= 0; --i)
                if (prompt_button(i).bounds(prompt_position(i)).contains(pos)) return i;
            return -1;
        }
        if (has_panel()) return active_panel([&](const auto& panel) { return panel.hit(pos); });
        for (int i = int(buttons().size()) - 1; i >= 0; --i) {
            const auto& button = buttons()[i];
            if (button.action != "ID_DUMMY" && sprites_.at(button.mesh).bounds(point(button.position)).contains(pos)) return i;
        }
        return -1;
    }
    void play(const Cue& cue) {
        try {
            sound_.reset();
            gain_ = cue.volume * effects_gain();
            if (gain_ <= 0) return;
            sound_ = std::make_unique<SoundPlayback>(cue.file, SoundGroup::effects);
            tick_.start();
        } catch (const std::exception& error) { warning_ = QString::fromUtf8(error.what()); update(); }
    }
    void start_music() {
        const auto song = game_.files().find("data/music/menu.adp");
        music_volume_ = music_gain() * .2f;
        if (song == game_.files().end() || !music_volume_) return;
        try {
            music_.emplace(song->second, SoundGroup::music);
            music_started_ = Clock::now();
            tick_.start();
        } catch (const std::runtime_error& error) {
            warning_ = QString::fromUtf8(error.what());
        }
    }
    void move_to(int index) {
        auto& focus = prompt_focus_ >= 0 ? prompt_focus_ : selected_;
        if (index < 0 || focus == index) return;
        focus = index;
        play(focus_);
        update();
    }
    const MenuBackdrop* background(const std::string& name) {
        return &backgrounds_.try_emplace(name, game_, name, films_, this).first->second;
    }
    void launch(QStringList args, const RaceLoading& loading) {
        for (const auto& overlay : overlays_) args << "--overlay" << QFile::decodeName(overlay.c_str());
        loading_ = race_loading_picture(game_, font_, loading);
        sound_.reset();
        music_.reset();
        tick_.stop();
        background_->stop();
        setEnabled(false);
        update();
        child_.start(QCoreApplication::applicationFilePath(),
                     QStringList{"--game-dir", QFile::decodeName(root_.c_str())} + args);
    }
    void launch_club(const char* action) {
        launch(session_->arguments(action), session_->loading(strings_, action));
    }
    void returned(QString error) {
        loading_ = {};
        setEnabled(true);
        warning_ = error;
        background_->play(!presentation_.reduce_motion);
        start_music();
        if (error.isEmpty() && selection_) {
            selection_.reset();
            selected_ = return_focus_;
            background_ = background("mainmenu_black");
            enter();
        } else {
            tick_.start();
            update();
        }
    }
    void show_players() {
        if (club_) {
            profiles_->reload();
            club_.reset();
            session_.reset();
        }
        selected_ = profiles_->initial_focus();
        warning_ = profiles_->warning();
        leave(current_);
    }
    void close_players() {
        profiles_.reset();
        selected_ = return_focus_;
        warning_.clear();
        leave(current_);
    }
    void show_club() {
        selected_ = club_->initial_focus();
        leave(current_);
    }
    std::unique_ptr<ClubMenu> club_page(const ClubSession& session) {
        return std::make_unique<ClubMenu>(game_, font_, sprites_, strings_, session.player(), session.discipline());
    }
    void confirm(Prompt prompt) {
        pressed_ = -1;
        prompt_ = prompt;
        prompt_focus_ = prompt == Prompt::exit ? 0 : 1;
        update();
    }
    void dismiss_prompt() {
        pressed_ = -1;
        prompt_focus_ = -1;
        update();
    }
    void answer_prompt() {
        const bool yes = prompt_dialog_.controls[prompt_focus_].id == "ID_YES";
        dismiss_prompt();
        if (!yes) return;
        // US/EU 405e50, 406030: Save publishes the current player, Load
        // goes back to the corresponding Championship or Exhibition list.
        if (prompt_ == Prompt::exit) return leave({});
        if (prompt_ == Prompt::load) return show_players();
        session_->save();
        step(club_->back());
    }
    void step(ClubMenu::Action action) {
        using Action = ClubMenu::Action;
        switch (action) {
        case Action::page: return show_club();
        case Action::back: return show_players();
        case Action::load: return confirm(Prompt::load);
        case Action::save: return confirm(Prompt::save);
        case Action::equip:
            selection_ = std::make_unique<RaceMenu>(game_, font_, sprites_, strings_, session_->player(),
                                                    session_->discipline());
            return step(RaceMenu::Action::page);
        case Action::skip:
            session_->skip_qualification();
            club_ = club_page(*session_);
            return show_club();
        case Action::practice: return launch_club("practice");
        case Action::qualify_time: return launch_club("time");
        case Action::qualify_pipe: return launch_club("pipe");
        case Action::qualify_air: return launch_club("air");
        case Action::race: return launch_club("race");
        case Action::compete: return launch_club("event");
        }
    }
    void club_returned(const QByteArray& output) {
        loading_ = {};
        setEnabled(true);
        const auto result = finish_club_event(this, game_, session_->discipline(), output);
        session_->refresh();
        const auto& next = result.next_action;
        if (next == "ID_IN_GAME_QUALIFICATION_RACE" || next == "ID_IN_GAME_SKIP_QUALIFICATION")
            return launch_club("race");
        if (next == "ID_IN_GAME_NEXT_EXHIBITION") return launch_club("event");
        returned({});
        if (next == "ID_QUIT_CHAMPIONSHIP" || next == "ID_QUIT_OEE") return show_players();
        club_ = club_page(*session_);
        if (next == "ID_IN_GAME_NEXT_RACE") club_->qualification();
        show_club();
    }
    void choose_player() {
        switch (profiles_->choose(this, selected_)) {
        case ProfileMenu::Action::back: return close_players();
        case ProfileMenu::Action::create:
            selection_ = std::make_unique<RaceMenu>(game_, root_, font_, sprites_, strings_,
                                                    "ID_CREATE_PLAYER_SEQUENCE", false, profiles_->names());
            return step(RaceMenu::Action::page);
        case ProfileMenu::Action::open:
            if (auto session = profiles_->open(this)) {
                club_ = club_page(*session);
                session_ = std::move(session);
                return show_club();
            }
            break;
        case ProfileMenu::Action::update:
            if (profiles_->focus_bounds(selected_).isEmpty()) selected_ = profiles_->initial_focus();
            break;
        }
        if (warning_.isEmpty()) warning_ = profiles_->warning();
        update();
    }
    void open_detail() {
        const auto settings = read_original_graphics(QSettings("boarderzone-native", "viewer"));
        detail_ = std::make_unique<DetailMenu>(game_, font_, sprites_, strings_, settings);
        selected_ = detail_->initial_focus();
    }
    void step(DetailMenu::Action action) {
        if (action == DetailMenu::Action::update) return update();
        if (action == DetailMenu::Action::page) {
            selected_ = detail_->initial_focus();
            return leave(current_);
        }
        QSettings settings("boarderzone-native", "viewer");
        if (read_original_graphics(settings) != detail_->settings()) {
            save_original_graphics(settings, detail_->settings());
            settings.sync();
            if (settings.status() != QSettings::NoError) throw std::runtime_error("Cannot save graphics detail");
        }
        if (action == DetailMenu::Action::back) {
            detail_.reset();
            selected_ = return_focus_;
            return leave(current_);
        }
        show_graphics_menu(this);
        const auto previous = presentation_;
        presentation_ = menu_presentation();
        background_->play(!presentation_.reduce_motion);
        if (presentation_.size_percent != previous.size_percent && !isMaximized()) size_menu();
        open_detail();
        update();
    }
    void step(NetworkFlow::Action action) {
        using Action = NetworkFlow::Action;
        switch (action) {
        case Action::idle: return;
        case Action::focus:
            selected_ = network_->initial_focus();
            [[fallthrough]];
        case Action::update:
            warning_ = network_->status();
            if (network_->focus_bounds(selected_).isEmpty()) selected_ = network_->initial_focus();
            if (network_->polling()) tick_.start();
            return update();
        case Action::select:
            selection_ = std::make_unique<RaceMenu>(game_, root_, font_, sprites_, strings_, network_->sequence(), false);
            return step(RaceMenu::Action::page);
        case Action::back:
            network_.reset();
            warning_.clear();
            selected_ = return_focus_;
            return leave(current_);
        case Action::race:
            // The live session owns sockets and buffered messages. Hand it
            // directly to the native race, not to the solo child process.
            tick_.stop();
            background_->stop();
            sound_.reset();
            music_.reset();
            setEnabled(false);
            try {
                network_->finish(ride_(game_, network_->session()));
            } catch (const std::exception& error) {
                setEnabled(true);
                start_music();
                network_->disconnected(error);
                break;
            }
            setEnabled(true);
            start_music();
            break;
        case Action::page: break;
        }
        selected_ = network_->initial_focus();
        warning_ = network_->status();
        leave(current_);
    }
    void network_input(bool poll) {
        try {
            step(poll ? network_->poll() : network_->choose(this, selected_));
        } catch (const std::exception& error) {
            if (!network_->polling()) throw;
            network_->disconnected(error);
            step(NetworkFlow::Action::page);
        }
    }
    void step(RaceMenu::Action action) {
        switch (action) {
        case RaceMenu::Action::stop:
            selection_.reset();
            return step(NetworkFlow::Action::back);
        case RaceMenu::Action::play:
            if (network_) {
                const auto action = network_->connect_rider(*selection_);
                selection_.reset();
                return step(action);
            }
            if (!profiles_) return launch(selection_->arguments() + live_graphics_arguments(), selection_->loading());
            if (club_) {
                session_->equip(selection_->new_player());
                selection_.reset();
                return show_club();
            }
            profiles_->create(selection_->new_player());
            selection_.reset();
            return show_players();
        case RaceMenu::Action::update: update(); return;
        case RaceMenu::Action::back:
            selection_.reset();
            if (network_) return step(NetworkFlow::Action::page);
            if (club_) return show_club();
            if (profiles_) return show_players();
            selected_ = return_focus_;
            break;
        case RaceMenu::Action::page:
            selected_ = selection_->initial_focus();
            break;
        }
        leave(current_);
    }
    void leave(std::string next) {
        incoming_ = has_panel() ? active_panel([&](const auto& panel) {
            return background(panel.page().background_template);
        }) : background("mainmenu_black");
        if (incoming_->size() <= std::size_t(last_out_)) throw std::runtime_error("Incomplete menu animation");
        pressed_ = -1;
        next_ = std::move(next);
        started_ = Clock::now();
        if (presentation_.reduce_motion) return finish_leave();
        transition_ = Transition::leave;
        tick_.start();
    }
    void activate() {
        warning_.clear();
        play(press_);
        try {
            if (prompt_focus_ >= 0) return answer_prompt();
            if (selection_) return step(selection_->choose(selected_));
            if (network_) return network_input(false);
            if (detail_) return step(detail_->choose(selected_));
            if (club_) return step(club_->choose(selected_));
            if (profiles_) return choose_player();
            const auto& button = buttons()[selected_];
            const auto& action = button.action;
            if (action == "ID_BACK") return leave(home);
            if (action == "ID_EXIT_FROM_MAIN_MENU") return confirm(Prompt::exit);
            if (pages_.contains(action)) return leave(action);
            if (action == "ID_ARCADE_RACE_SEQUENCE" || action == "ID_ARCADE_TIME_ATTACK_SEQUENCE" ||
                action == "ID_ARCADE_HALF_PIPE_SEQUENCE" || action == "ID_ARCADE_STADIUM_RAMP_SEQUENCE" ||
                action == "ID_PRACTISE_MENU_SEQUENCE" || action == "ID_HALL_OF_FAME_SEQUENCE") {
                return_focus_ = selected_;
                selection_ = std::make_unique<RaceMenu>(game_, root_, font_, sprites_, strings_, action, !overlays_.empty());
                return step(RaceMenu::Action::page);
            }
            if (action == "ID_CHAMPIONSHIP_SEQUENCE" || action == "ID_OEE_HALF_PIPE" || action == "ID_OEE_STADIUM_RAMP") {
                if (!overlays_.empty()) throw std::runtime_error("Championship and Exhibition require unmodified data");
                const auto discipline = action == "ID_CHAMPIONSHIP_SEQUENCE" ? Discipline::Downhill :
                                        action == "ID_OEE_HALF_PIPE" ? Discipline::Halfpipe : Discipline::BigAir;
                return_focus_ = selected_;
                profiles_ = std::make_unique<ProfileMenu>(game_, root_, font_, sprites_, strings_, discipline);
                return show_players();
            }
            if (action == "ID_MULTIPLAYER_NETWORK_RACE_JOIN_GAME_SEQUENCE" ||
                action == "ID_MULTIPLAYER_NETWORK_RACE_START_GAME_SEQUENCE") {
                if (!overlays_.empty()) throw std::runtime_error("Network Race requires unmodified data");
                return_focus_ = selected_;
                network_ = std::make_unique<NetworkFlow>(game_, font_, sprites_, strings_,
                                                        action == "ID_MULTIPLAYER_NETWORK_RACE_START_GAME_SEQUENCE");
                return step(NetworkFlow::Action::page);
            }
            if (action == "ID_OPTIONS_CONTROLS")
                return show_keyboard_menu(this, game_, *background_, entrance_->still,
                                          [this](bool pressed) { play(pressed ? press_ : focus_); });
            if (action == "ID_OPTIONS_GRAPHICS") {
                return_focus_ = selected_;
                open_detail();
                return leave(current_);
            }
            if (action == "ID_OPTIONS_SOUND") {
                music_.reset();
                show_sound_options(this, game_, *background_, entrance_->still);
                start_music();
                return;
            }
            throw std::runtime_error("Unsupported menu action: " + action);
        } catch (const std::exception& error) {
            warning_ = QString::fromUtf8(error.what());
            update();
        }
    }
    void begin_menu() {
        intro_.reset();
        start_music();
        enter();
        update();
    }
    void advance() {
        if (intro_) {
            try {
                const auto step = intro_->advance();
                if (step == IntroMovie::Step::waiting) return;
                if (step == IntroMovie::Step::changed) return update();
            } catch (const std::runtime_error& error) {
                warning_ = QString::fromUtf8(error.what());
            }
            return begin_menu();
        }
        if (music_) {
            // B 4342cc: start again from the beginning after the race and
            // fade up for two seconds, independent of the page animation.
            const auto seconds = std::chrono::duration<float>(Clock::now() - music_started_).count();
            const auto gain = std::min(1.f, seconds * .5f) * music_volume_;
            try {
                music_->update(std::trunc(gain * 64) / 64, true);
            } catch (const std::runtime_error& error) {
                warning_ = QString::fromUtf8(error.what());
                music_.reset();
                update();
            }
        }
        if (sound_) {
            try {
                if (!sound_->update(gain_, false)) sound_.reset();
            } catch (const std::exception& error) {
                warning_ = QString::fromUtf8(error.what());
                sound_.reset();
                update();
            }
        }
        if (transition_ == Transition::still) {
            if (!presentation_.reduce_motion && (selection_ ? selection_->animated() : club_ && club_->animated())) update();
            else if (network_ && network_->polling()) {
                try {
                    network_input(true);
                } catch (const std::exception& error) {
                    selection_.reset();
                    network_.reset();
                    selected_ = return_focus_;
                    warning_ = QString::fromUtf8(error.what());
                    update();
                }
            } else if (!sound_ && !music_) tick_.stop();
            return;
        }
        const double elapsed = std::chrono::duration<double>(Clock::now() - started_).count();
        if (transition_ == Transition::leave) {
            if (elapsed >= out_seconds_) return finish_leave();
            frame_ = entrance_->still + (last_out_ - entrance_->still) * elapsed / out_seconds_;
        } else {
            frame_ = entrance_->frame(elapsed, false);
            if (entrance_->complete(elapsed)) transition_ = Transition::still;
        }
        update();
    }
    void finish_leave() {
        if (next_.empty()) return QDialog::reject();
        if (current_ != next_) {
            selected_ = 0;
            const auto& incoming = pages_.at(next_).buttons;
            for (int i = 0; i < int(incoming.size()); ++i)
                if (incoming[i].action == current_) selected_ = i;
            current_ = next_;
        }
        background_->stop();
        background_ = incoming_;
        enter();
        update();
    }
    void enter() {
        background_->play(!presentation_.reduce_motion);
        frame_ = entrance_->frame(0, presentation_.reduce_motion);
        transition_ = presentation_.reduce_motion ? Transition::still : Transition::enter;
        started_ = Clock::now();
        play(change_);
        tick_.start();
    }
    void reject() override {
        if (intro_) return begin_menu();
        if (!isEnabled() || transition_ != Transition::still) return;
        try {
            if (prompt_focus_ >= 0) dismiss_prompt();
            else if (selection_) step(selection_->back());
            else if (network_) step(network_->back());
            else if (detail_) step(detail_->back());
            else if (club_) step(club_->back());
            else if (profiles_) close_players();
            else if (current_ == home) confirm(Prompt::exit);
            else leave(home);
        } catch (const std::exception& error) { warning_ = QString::fromUtf8(error.what()); update(); }
    }
    bool event(QEvent* event) override {
        // Intro_Video 40132b: consume the skip itself, including Tab and
        // mouse buttons. Motion alone must not focus a menu item or skip.
        if (intro_ && (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::KeyPress)) {
            if (event->type() != QEvent::KeyPress || !static_cast<QKeyEvent*>(event)->isAutoRepeat())
                begin_menu();
            return true;
        }
        return QDialog::event(event);
    }
    void keyPressEvent(QKeyEvent* key) override {
        if (transition_ != Transition::still) return;
        if (selection_) {
            try {
                const auto action = selection_->edit(*key);
                // B/E Main_Menu 1000fa00: text-field edits use cue 2, not the button press.
                if (action == RaceMenu::KeyAction::typed) play(type_);
                if (action != RaceMenu::KeyAction::pass) return update();
            } catch (const std::exception& error) { warning_ = QString::fromUtf8(error.what()); return update(); }
        }
        if (menu_back_key(key->key())) {
            if (!key->isAutoRepeat()) reject();
            return;
        }
        if (menu_accept_key(key->key())) {
            if (!key->isAutoRepeat()) activate();
            return;
        }
        if (club_ && !selection_ && prompt_focus_ < 0 &&
            (key->key() == Qt::Key_PageUp || key->key() == Qt::Key_PageDown) &&
            club_->scroll(key->key() == Qt::Key_PageUp ? -1 : 1)) return update();
        const int dx = (key->key() == Qt::Key_Right) - (key->key() == Qt::Key_Left);
        const int dy = (key->key() == Qt::Key_Down) - (key->key() == Qt::Key_Up);
        if (!dx && !dy) return QDialog::keyPressEvent(key);
        if (prompt_focus_ >= 0) {
            return move_to(menu_neighbor(prompt_focus_, dx, dy, int(prompt_dialog_.controls.size()), [&](int i) {
                return prompt_button(i).bounds(prompt_position(i));
            }));
        }
        if (has_panel())
            return move_to(active_panel([&](auto& panel) { return panel.navigate(selected_, dx, dy); }));
        move_to(menu_neighbor(selected_, dx, dy, int(buttons().size()), [&](int i) {
            const auto& button = buttons()[i];
            if (button.action == "ID_DUMMY") return QRectF{};
            return sprites_.at(button.mesh).bounds(point(button.position));
        }));
    }
    void wheelEvent(QWheelEvent* event) override {
        const int delta = event->angleDelta().y();
        if (delta && transition_ == Transition::still && club_ && !selection_ && prompt_focus_ < 0 &&
            club_->scroll(delta > 0 ? -1 : 1)) return update();
        QDialog::wheelEvent(event);
    }
    void mouseMoveEvent(QMouseEvent* event) override {
        if (intro_ || transition_ != Transition::still) return;
        const auto index = hit(event->position());
        if (choosing_player()) profiles_->hover(index);
        if (network_ && !selection_) network_->hover(index);
        move_to(index);
    }
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton || transition_ != Transition::still) return;
        pressed_ = hit(event->position());
        move_to(pressed_);
        if (choosing_player() && profiles_->select_row(pressed_)) {
            pressed_ = -1;
            update();
        }
    }
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton) return;
        const auto start = std::exchange(pressed_, -1);
        if (start >= 0 && start == hit(event->position()) && transition_ == Transition::still) {
            move_to(start);
            activate();
        }
    }
    void draw_prompt(QPainter& painter) const {
        const auto anchor = point(prompt_dialog_.position);
        const auto& panel = sprites_.at(prompt_dialog_.mesh);
        panel.draw(painter, anchor);
        const QPointF title(16, 30);
        const auto text_id = prompt_ == Prompt::exit ? "TEXT_ID_REALLY_QUIT" : "ID_ARE_YOU_SURE";
        font_.draw(painter, anchor + title, strings_.at(text_id), 1,
                   panel.image.width() - 2 * (title.x() - panel.origin.x()));
        for (int i = 0; i < int(prompt_dialog_.controls.size()); ++i) {
            const auto& sprite = prompt_button(i);
            const auto position = prompt_position(i);
            sprite.draw(painter, position);
            const auto text = position + sprite.origin + button_offset_ + QPointF(0, (sprite.image.height() - 32) * .5);
            font_.draw(painter, text, prompt_dialog_.controls[i].label, 1, sprite.image.width() - 2 * button_offset_.x());
        }
    }
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        if (intro_) return intro_->draw(painter, rect());
        painter.fillRect(rect(), QColor(11, 24, 35));
        painter.setWorldTransform(canvas());
        painter.setClipRect(QRectF(0, 0, 1024, 768));
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        if (!loading_.isNull()) return painter.drawImage(QPointF(), loading_);
        painter.fillRect(QRectF(0, 0, 1024, 768), QColor(46, 76, 96));
        background_->draw(painter, frame_);
        if (transition_ == Transition::still && has_panel()) {
            active_panel([&](const auto& panel) {
                const auto& page = panel.page();
                font_.draw(painter, title_, page.title, title_scale_, 820);
                font_.draw(painter, subtitle_, page.subtitle, subtitle_scale_, 820);
                if constexpr (requires { panel.draw(painter, selected_); }) panel.draw(painter, selected_);
                else panel.draw(painter, selected_, std::chrono::duration<double>(Clock::now() - started_).count(),
                                presentation_.reduce_motion);
                if (presentation_.highlight_focus && prompt_focus_ < 0) draw_menu_focus(painter, panel.focus_bounds(selected_));
            });
        } else if (transition_ == Transition::still) {
            font_.draw(painter, title_, page().title, title_scale_, 820);
            font_.draw(painter, subtitle_, page().subtitle, subtitle_scale_, 820);
            for (int i = 0; i < int(buttons().size()); ++i) {
                const auto& button = buttons()[i];
                const auto& panel = sprites_.at(button.mesh + (selected_ == i ? "_focus" : ""));
                const auto location = point(button.position);
                panel.draw(painter, location);
                if (button.action != "ID_DUMMY" && button.action != "ID_BACK")
                    font_.draw(painter, location + QPointF(20, 6), button.label, 1.15f, panel.image.width() - 38);
            }
            if (presentation_.highlight_focus && prompt_focus_ < 0) {
                const auto& button = buttons()[selected_];
                draw_menu_focus(painter, sprites_.at(button.mesh).bounds(point(button.position)));
            }
        }
        if (prompt_focus_ >= 0) {
            draw_prompt(painter);
            if (presentation_.highlight_focus)
                draw_menu_focus(painter, prompt_button(prompt_focus_).bounds(prompt_position(prompt_focus_)));
        }
        if (warning_.isEmpty()) return;
        painter.setPen(Qt::white);
        QFont notice = painter.font();
        notice.setPixelSize(16);
        painter.setFont(notice);
        painter.fillRect(QRectF(12, 664, 700, 100), QColor(11, 24, 35, 240));
        painter.drawText(QRectF(22, 664, 680, 100), Qt::TextWordWrap | Qt::AlignVCenter, warning_);
    }
public:
    MenuViewer(const Installation& game, const fs::path& root, const std::vector<fs::path>& overlays, bool interactive,
               NetworkRide& ride)
        : game_(game), root_(root), overlays_(overlays), strings_(menu_strings(game)),
          pages_(load_pages(game, strings_)), prompt_dialog_(menu_selection_page(game, strings_, "ID_ARE_YOU_SURE_DIALOG")),
          font_(game, pages_), ride_(ride) {
        setWindowTitle("Boarder Zone — Game menus");
        connect(&child_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) returned(child_.errorString());
        });
        connect(&child_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
            const auto error = QString::fromUtf8(child_.readAllStandardError()).trimmed();
            const auto output = child_.readAllStandardOutput();
            if (code || status != QProcess::NormalExit)
                return returned(error.isEmpty() ? tr("Could not start race") : error.right(400));
            try {
                if (club_) return club_returned(output);
                if (!output.isEmpty()) remember_music_position(nlohmann::json::parse(output.begin(), output.end()));
                returned({});
            } catch (const std::exception& failure) {
                returned(QString::fromUtf8(failure.what()));
            }
        });
        if (interactive) size_menu();
        else resize(960, 720);
        setMouseTracking(true);
        const auto headline = read_settings(game.require("supreme/main_menu/main_menu/headlines.txt"));
        title_ = point(vector3(headline, "title_pos"));
        subtitle_ = point(vector3(headline, "subtitle_pos"));
        title_scale_ = number(headline, "title_scale");
        subtitle_scale_ = number(headline, "subtitle_scale");
        auto load_button = [&](const std::string& mesh) {
            if (!sprites_.contains(mesh)) load_menu_sprites(sprites_, game, mesh);
            if (!sprites_.contains(mesh) || !sprites_.contains(mesh + "_focus"))
                throw std::runtime_error("Missing menu focus states for " + mesh);
        };
        for (const auto& [id, page] : pages_) for (const auto& button : page.buttons) load_button(button.mesh);
        const auto& choices = prompt_dialog_.controls;
        if (choices.size() != 2 || choices[0].id != "ID_YES" || choices[1].id != "ID_NO")
            throw std::runtime_error("Invalid quit confirmation buttons");
        load_menu_sprites(sprites_, game, prompt_dialog_.mesh, {}, prompt_dialog_.mesh);
        const auto offsets = read_settings(game.require("supreme/main_menu/main_menu/menu_text_offsets.txt"));
        button_offset_ = point(vector3(offsets, "button_label_offset"));
        font_.include(strings_.at("TEXT_ID_REALLY_QUIT"));
        font_.include(strings_.at("ID_ARE_YOU_SURE"));
        for (const auto& button : choices) {
            load_button(button.mesh);
            font_.include(button.label);
        }
        background_ = background("mainmenu_black");
        const auto templates = read_settings(game.require("data/main_menu/templates/page_list.txt"));
        const auto& animation = block(templates, "Mainmenu_Black");
        entrance_.emplace(animation, background_->size());
        frame_ = entrance_->still;
        const auto last = number(animation, "last_fade_out_frame");
        out_seconds_ = number(animation, "fade_out_time");
        if (last < entrance_->still || last >= background_->size() || last != std::floor(last) ||
            number(animation, "reverse_fade_out") || out_seconds_ < 0 || out_seconds_ > 30)
            throw std::runtime_error("Unsupported menu transition settings");
        last_out_ = int(last);
        const auto cues = read_settings(game.require("data/main_menu/sounds/sound_config.txt"));
        focus_ = {game.require(text(cues, "focused_sound")), number(cues, "focused_volume")};
        press_ = {game.require(text(cues, "pressed_sound")), number(cues, "pressed_volume")};
        type_ = {game.require(text(cues, "key_pressed_sound")), number(cues, "key_pressed_volume")};
        change_ = {game.require(text(animation, "sound")), number(animation, "sound_volume")};
        tick_.setInterval(10);
        connect(&tick_, &QTimer::timeout, this, [this] { advance(); });
        if (interactive) {
            try {
                const auto movie = opening_movie(game_, presentation_);
                if (!movie.empty()) intro_.emplace(movie, music_gain());
            } catch (const std::runtime_error& error) {
                warning_ = QString::fromUtf8(error.what());
            }
            if (intro_) tick_.start();
            else begin_menu();
        } else {
            background_->play(false);
            for (const auto& [path, film] : films_)
                if (!film.error().isEmpty()) throw std::runtime_error(film.error().toStdString());
        }
    }
};
} // namespace

void show_original_menu(const fs::path& root, const std::vector<fs::path>& overlays, const fs::path& capture,
                        NetworkRide& ride) {
    const Installation game(root, overlays);
    MenuViewer viewer(game, root, overlays, capture.empty(), ride);
    if (capture.empty()) {
        viewer.exec();
        return;
    }
    QFile target(QFile::decodeName(capture.c_str()));
    if (!target.open(QIODevice::WriteOnly | QIODevice::NewOnly)) throw std::runtime_error("Select a new PNG filename: " + capture.string());
    if (!viewer.grab().save(&target, "PNG") || !target.flush()) {
        target.remove();
        throw std::runtime_error("Cannot save menu capture: " + capture.string());
    }
}
} // namespace boarder
