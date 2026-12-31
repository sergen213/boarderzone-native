#include "menu_view.hpp"
#include "menu_art.hpp"
#include "menu_keys.hpp"
#include "menu_surface.hpp"
#include "display_modes.hpp"
#include "course_view.hpp"
#include "enhanced_art.hpp"
#include "graphics_menu.hpp"
#include "detail_menu.hpp"
#include "intro_movie.hpp"
#include "keyboard_menu.hpp"
#include "gamepad_navigation.hpp"
#include "ride_device.hpp"
#include "profile_menu.hpp"
#include "club_menu.hpp"
#include "club_event.hpp"
#include "controller_name.hpp"
#include "race_menu.hpp"
#include "network_flow.hpp"
#include "music_session.hpp"
#include <nlohmann/json.hpp>
#include "sound.hpp"
#include "sound_options.hpp"
#include "world_config.hpp"
#include <QApplication>
#include <QDialog>
#include <QScopedValueRollback>
#include <QFile>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPointer>
#include <QWheelEvent>
#include <QScreen>
#include <QSettings>
#include <QTimer>
#include <QWindow>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <utility>

namespace boarder {
ArtPack menu_art_pack(const std::vector<fs::path>& overlays, bool skip_art_pack) {
    ViewOptions view;
    apply_live_graphics(view);
    return use_enhanced_art(view.quality, skip_art_pack || !overlays.empty()) ? ArtPack::load() : ArtPack{};
}

void size_menu_window(QDialog& menu, int size_percent) {
    if (const auto* parent = menu.parentWidget()) {
        menu.resize(parent->size());
        if (parent->isFullScreen()) menu.setWindowState(Qt::WindowFullScreen);
        return;
    }

    const auto& monitor = *menu.screen();
    const auto native = current_screen_resolution(monitor);
    const auto selected = selected_display_resolution();
    const auto resolution = selected.isEmpty() ? native : selected;
    const double fraction = size_percent / 100.;
    const auto platform = QGuiApplication::platformName();
    const bool wayland = platform.startsWith(u"wayland");
    // The exact native mode and Wayland's logical output can differ by a
    // fractional scale even before the dialog has a QWindow of its own.
    const double scale = wayland ? double(native.width()) / monitor.size().width() : monitor.devicePixelRatio();
    const QSize native_logical = wayland ? monitor.size() : native / scale;
    const QRect full(monitor.geometry().topLeft(), native_logical);
    const bool native_aspect = qint64(resolution.width()) * native.height() ==
                               qint64(resolution.height()) * native.width();
    if (native_aspect && resolution.width() * fraction >= native.width()) {
        // Size the client even on an X server without a window manager,
        // where the fullscreen state request alone need not resize it.
        if (!menu.isFullScreen()) {
            menu.setGeometry(full);
            if (menu.isVisible()) menu.showFullScreen();
            else menu.setWindowState(Qt::WindowFullScreen);
        }
        // RandR's reported monitor can extend past the real framebuffer.
        if (platform == u"xcb" && native_logical != monitor.size()) {
            QTimer::singleShot(0, &menu, [&menu, full, output = QPointer(menu.screen())] {
                if (output && menu.screen() == output && menu.isFullScreen() && menu.geometry() != full)
                    menu.setGeometry(full);
            });
        }
        return;
    }

    if (menu.isFullScreen() || menu.isMaximized()) {
        if (menu.isVisible()) menu.showNormal();
        else menu.setWindowState(Qt::WindowNoState);
    }
    const auto work_area = monitor.availableGeometry().intersected(full);
    const auto available = work_area.isEmpty() ? full : work_area;
    auto preferred = QSizeF(resolution) * (fraction / scale);
    if (preferred.width() > available.width() || preferred.height() > available.height())
        preferred.scale(available.size(), Qt::KeepAspectRatio);
    QRect target(QPoint{}, preferred.toSize());
    target.moveCenter(available.center());
    menu.setGeometry(target);
}

namespace {
using Clock = std::chrono::steady_clock;
constexpr auto home = "ID_MAIN_MENU";
// US 10032160 / EU 10032150 initialize the press displacement. The
// installed Menu_Text_Offsets.txt controls label alignment, not this motion.
constexpr QPointF button_press_offset(1.5, 1.5);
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
    ArtPack pack_;
    const MenuStrings strings_;
    const std::map<std::string, MenuPage> pages_;
    const MenuSelectionPage prompt_dialog_;
    const Settings templates_;
    QPointF button_label_offset_;
    int prompt_focus_ = -1;
    enum class Prompt { exit, load, save, quit_club } prompt_ = Prompt::exit;
    MenuFont font_;
    MenuPresentation presentation_ = menu_presentation();
    std::optional<IntroMovie> intro_;
    MenuSprites sprites_;
    MenuFilms films_;
    std::map<std::string, MenuBackdrop> backgrounds_;
    MenuBackdrop* background_ = nullptr;
    MenuBackdrop* incoming_ = nullptr;
    std::optional<std::string> arcade_text_;
    std::unique_ptr<RaceMenu> selection_;
    CareerRosterCursor roster_cursor_;
    std::unique_ptr<ProfileMenu> profiles_;
    fs::path selected_player_path_;
    std::unique_ptr<ClubSession> session_;
    std::unique_ptr<ClubMenu> club_;
    NetworkRide& ride_;
    MenuRide& race_;
    std::unique_ptr<NetworkFlow> network_;
    QSettings detail_preferences_{"boarderzone-native", "viewer"};
    std::unique_ptr<DetailMenu> detail_;
    int return_focus_ = 0;
    bool race_active_ = false, resize_after_race_ = false;
    QPointer<QScreen> menu_screen_;
    QMetaObject::Connection screen_geometry_;
    std::optional<MenuLoadingScreen> loading_;
    QPointF title_, subtitle_;
    float title_scale_, subtitle_scale_;
    Clock::time_point started_, animation_tick_;
    std::string current_ = home, next_;
    int selected_ = 0, pressed_ = -1;
    bool button_lowered_ = false;
    MenuSoundPlayer sounds_;
    MenuPageSounds page_sounds_;
    MenuMusic music_;
    std::optional<MenuSurface> surface_;
    QTimer tick_;
    QString warning_;

    void size_menu() {
        if (screen() != menu_screen_) {
            disconnect(screen_geometry_);
            menu_screen_ = screen();
            screen_geometry_ = connect(screen(), &QScreen::geometryChanged, this, &MenuViewer::size_menu,
                                       Qt::QueuedConnection);
        }
        if (race_active_) resize_after_race_ = true;
        else size_menu_window(*this, presentation_.size_percent);
    }
    void end_race() {
        race_active_ = false;
        if (std::exchange(resize_after_race_, false)) size_menu();
    }
    void showEvent(QShowEvent* event) override {
        QDialog::showEvent(event);
        connect(windowHandle(), &QWindow::screenChanged, this, &MenuViewer::size_menu,
                static_cast<Qt::ConnectionType>(Qt::QueuedConnection | Qt::UniqueConnection));
        if (screen() != menu_screen_) size_menu();
    }
    const MenuPage& page() const { return pages_.at(current_); }
    const auto& buttons() const { return page().buttons; }
    QTransform canvas() const { return menu_canvas_transform(size()); }
    const MenuSprite& prompt_button(int index) const {
        const auto& mesh = prompt_dialog_.controls[index].mesh;
        return sprites_.at(index == prompt_focus_ ? mesh + "_focus" : mesh);
    }
    QPointF press_offset(int index) const {
        return button_lowered_ && index == pressed_ ? button_press_offset : QPointF{};
    }
    QPointF prompt_position(int index) const {
        return point(prompt_dialog_.position + prompt_dialog_.controls[index].position) + press_offset(index);
    }
    QPointF button_position(int index) const {
        return point(buttons()[index].position) + (prompt_focus_ < 0 ? press_offset(index) : QPointF{});
    }
    QRectF button_bounds(int index) const {
        if (prompt_focus_ >= 0) return prompt_button(index).bounds(prompt_position(index));
        return sprites_.at(buttons()[index].mesh).bounds(button_position(index));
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
    bool button_capture() const { return pressed_ >= 0 && (prompt_focus_ >= 0 || !has_panel()); }
    bool over_pressed_button(QPointF cursor) const {
        const auto pos = canvas().inverted().map(cursor);
        return menu_canvas.contains(pos) && button_bounds(pressed_).contains(pos);
    }
    int hit(QPointF cursor) const {
        const auto pos = canvas().inverted().map(cursor);
        if (!menu_canvas.contains(pos)) return -1;
        if (prompt_focus_ >= 0) {
            for (int i = int(prompt_dialog_.controls.size()) - 1; i >= 0; --i)
                if (button_bounds(i).contains(pos)) return i;
            return -1;
        }
        if (has_panel()) return active_panel([&](const auto& panel) { return panel.hit(pos); });
        for (int i = int(buttons().size()) - 1; i >= 0; --i) {
            if (buttons()[i].action != "ID_DUMMY" && button_bounds(i).contains(pos)) return i;
        }
        return -1;
    }
    void play(MenuSoundAction action, float sample_master) {
        try {
            if (sounds_.play(action, sample_master)) tick_.start();
        } catch (const std::exception& error) { warning_ = QString::fromUtf8(error.what()); update(); }
    }
    void play(MenuSoundAction action) { play(action, effects_gain()); }
    void set_button_lowered(bool lowered) {
        if (std::exchange(button_lowered_, lowered) == lowered) return;
        // Main_Menu 1000cbc0/1000cc40: cue 1 belongs to lowering, not
        // the click. UIT 100113d0 also lowers when a held pointer returns.
        if (lowered) play(MenuSoundAction::press);
        update();
    }
    void cancel_press() {
        pressed_ = -1;
        set_button_lowered(false);
    }
    void set_music_master(float master) {
        try {
            music_.set_master(master);
            if (music_ && !tick_.isActive()) tick_.start();
        } catch (const std::runtime_error& error) {
            warning_ = QString::fromUtf8(error.what());
            update();
        }
    }
    void start_music() { set_music_master(music_gain()); }
    void move_to(int index) {
        auto& focus = prompt_focus_ >= 0 ? prompt_focus_ : selected_;
        if (index < 0 || focus == index) return;
        if (button_capture()) cancel_press();
        focus = index;
        play(MenuSoundAction::focus);
        update();
    }
    MenuSprites load_controls(const ArtPack& pack) const {
        MenuSprites sprites;
        auto load_button = [&](const std::string& mesh) {
            if (!sprites.contains(mesh)) load_menu_sprites(sprites, game_, mesh, {}, {}, pack);
            if (!sprites.contains(mesh) || !sprites.contains(mesh + "_focus"))
                throw std::runtime_error("Missing menu focus states for " + mesh);
        };
        for (const auto& [id, page] : pages_) for (const auto& button : page.buttons) load_button(button.mesh);
        load_menu_sprites(sprites, game_, prompt_dialog_.mesh, {}, prompt_dialog_.mesh, pack);
        for (const auto& button : prompt_dialog_.controls) load_button(button.mesh);
        return sprites;
    }
    MenuBackdrop* background(const std::string& name) {
        return &backgrounds_.try_emplace(name, game_, name, films_, this, block(templates_, name), pack_).first->second;
    }
    void refresh_art() {
        auto pack = menu_art_pack(overlays_, surface_->skip_art_pack);
        if (pack.empty() == pack_.empty()) return open_detail();
        // Switching presets invalidates the cached planes, not their VUE pose
        // or the playing movie. Only the detail page is open at this point.
        auto sprites = load_controls(pack);
        const auto& name = detail_->page().background_template;
        std::map<std::string, MenuBackdrop> backgrounds;
        auto& current = backgrounds.try_emplace(name, game_, name, films_, this, block(templates_, name), pack).first->second;
        current.transition() = background_->transition();
        // DetailMenu keeps pointers to the planes. Swapping the maps
        // preserves those pointers even as the old cache goes away.
        detail_ = std::make_unique<DetailMenu>(game_, font_, sprites, strings_, detail_preferences_);
        selected_ = detail_->initial_focus();
        sprites_.swap(sprites);
        backgrounds_.swap(backgrounds);
        background_ = &current;
        pack_ = std::move(pack);
    }
    bool page_ready() const {
        return !race_active_ && !incoming_ && background_->transition().phase() == MenuTransition::Phase::idle;
    }
    void launch(QStringList args, const RaceLoading& loading) {
        for (const auto& overlay : overlays_) args << "--overlay" << QFile::decodeName(overlay.c_str());
        args.prepend(QFile::decodeName(root_.c_str()));
        args.prepend("--game-dir");
        loading_.emplace(game_, font_, loading, pack_);
        race_active_ = true;
        sounds_.stop();
        music_.stop();
        tick_.stop();
        background_->stop();
        // Leave the initiating input event before drawing and handing the
        // still-enabled host widget to the course renderer.
        QTimer::singleShot(0, this, [this, args = std::move(args)] {
            try {
                repaint();
                const auto report = [&] {
                    QScopedValueRollback<MenuMusic*> music(surface_->music, &music_);
                    QScopedValueRollback<ClubHandoff*> club(surface_->club_handoff,
                        session_ && session_->discipline() == Discipline::Downhill ? &session_->handoff() : nullptr);
                    try {
                        return race_(args);
                    } catch (const std::exception&) {
                        restore_music_position();
                        throw;
                    }
                }();
                if (club_) return club_returned(report);
                remember_music_position(report);
                returned({});
            } catch (const std::exception& failure) {
                if (session_) session_->handoff().clear();
                const auto message = QString::fromUtf8(failure.what());
                returned(message.isEmpty() ? tr("Could not start race") : message);
            }
        });
    }
    void launch_club(const char* action) try {
        launch(session_->arguments(action, screen()), session_->loading(strings_, action));
    } catch (const std::exception&) {
        session_->handoff().clear();
        throw;
    }
    void returned(QString error) {
        loading_.reset();
        end_race();
        warning_ = error;
        start_music();
        if (error.isEmpty() && selection_) {
            selection_.reset();
            selected_ = return_focus_;
            background_ = background("mainmenu_black");
            enter();
        } else {
            background_->play(!presentation_.reduce_motion);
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
    void close_players(bool to_main_menu = false) {
        selected_player_path_ = profiles_->selected_path();
        profiles_.reset();
        selected_ = return_focus_;
        warning_.clear();
        leave(to_main_menu ? home : current_);
    }
    void show_club() {
        selected_ = club_->initial_focus();
        leave(current_);
    }
    void close_club() {
        club_.reset();
        session_.reset();
        close_players(true);
    }
    std::unique_ptr<ClubMenu> club_page(const ClubSession& session) {
        return std::make_unique<ClubMenu>(game_, font_, sprites_, strings_, session.player(), session.discipline());
    }
    void confirm(Prompt prompt) {
        cancel_press();
        prompt_ = prompt;
        // Main_Menu 1002bc70/1002bc60 focuses the first child of this dialog
        // (Yes); 10015ac0 plays the focus cue as the dialog gains focus.
        prompt_focus_ = 0;
        play(MenuSoundAction::focus);
        update();
    }
    void dismiss_prompt() {
        cancel_press();
        prompt_focus_ = -1;
        update();
    }
    void answer_prompt() {
        const bool yes = prompt_dialog_.controls[prompt_focus_].id == "ID_YES";
        dismiss_prompt();
        if (!yes) return;
        // B/E 405e50 returns to Disk Operations on either answer. Load Yes
        // (406030) reopens the chooser; Quit Yes (4066d0/406960) stops the
        // outer career sequence (433390), returning to the main menu.
        switch (prompt_) {
        case Prompt::exit: return leave({});
        case Prompt::load: return show_players();
        case Prompt::quit_club: return close_club();
        case Prompt::save: return session_->save();
        }
    }
    void step(ClubMenu::Action action) {
        using Action = ClubMenu::Action;
        switch (action) {
        case Action::page: return show_club();
        case Action::quit: return confirm(Prompt::quit_club);
        case Action::load: return confirm(Prompt::load);
        case Action::save: return confirm(Prompt::save);
        case Action::equip:
            selection_ = std::make_unique<RaceMenu>(game_, font_, sprites_, strings_, session_->player(),
                                                    session_->discipline(), pack_);
            return step(RaceMenu::Action::page);
        case Action::skip:
            session_->skip_qualification();
            // The saved grid is also the retry point if the race cannot launch.
            club_ = club_page(*session_);
            selected_ = club_->initial_focus();
            return launch_club("race");
        case Action::practice: return launch_club("practice");
        case Action::qualify_time: return launch_club("time");
        case Action::qualify_pipe: return launch_club("pipe");
        case Action::qualify_air: return launch_club("air");
        case Action::race: return launch_club("race");
        case Action::compete: return launch_club("event");
        }
    }
    void club_returned(const nlohmann::json& report) {
        loading_ = {};
        const auto result = finish_club_event(this, session_->discipline(), report);
        using Target = ClubResume::Target;
        auto [menu, target] = resume_club(game_, font_, sprites_, strings_, *session_, result.next_action);
        if (menu) club_ = std::move(menu);
        if (target == Target::race) {
            selected_ = club_->initial_focus();
            return step(ClubMenu::Action::race);
        }
        returned({});
        if (target == Target::home) return close_club();
        show_club();
    }
    void choose_player() {
        switch (profiles_->choose(this, selected_)) {
        case ProfileMenu::Action::refocus:
            selected_ = profiles_->initial_focus();
            break;
        case ProfileMenu::Action::back: return close_players();
        case ProfileMenu::Action::create:
            selection_ = std::make_unique<RaceMenu>(game_, root_, font_, sprites_, strings_,
                                                    "ID_CREATE_PLAYER_SEQUENCE", false, profiles_->names(), nullptr, pack_);
            return step(RaceMenu::Action::page);
        case ProfileMenu::Action::open:
            if (auto session = profiles_->open(this)) {
                club_ = club_page(*session);
                // Both hosts' 43a580 activate the rider, but the board stays
                // with the career rather than replacing the solo selection.
                detail_preferences_.setValue("originalMenu/character",
                                             QString::fromStdString(session->player().career.human.character));
                session_ = std::move(session);
                return show_club();
            }
            [[fallthrough]];
        case ProfileMenu::Action::update:
            if (profiles_->focus_bounds(selected_).isEmpty()) selected_ = profiles_->initial_focus();
            break;
        }
        if (warning_.isEmpty()) warning_ = profiles_->warning();
        update();
    }
    void open_detail() {
        detail_ = std::make_unique<DetailMenu>(game_, font_, sprites_, strings_, detail_preferences_);
        selected_ = detail_->initial_focus();
    }
    void step(DetailMenu::Action action) {
        if (action == DetailMenu::Action::refocus || action == DetailMenu::Action::page)
            selected_ = detail_->initial_focus();
        if (action == DetailMenu::Action::update || action == DetailMenu::Action::refocus) return update();
        if (action == DetailMenu::Action::page) return leave(current_);
        if (action == DetailMenu::Action::back) {
            detail_.reset();
            selected_ = return_focus_;
            return leave(current_);
        }
        const auto resolution = selected_display_resolution();
        show_graphics_menu(this);
        refresh_art();
        const auto previous = presentation_;
        presentation_ = menu_presentation();
        background_->play(!presentation_.reduce_motion);
        if (presentation_.size_percent != previous.size_percent || selected_display_resolution() != resolution)
            size_menu();
        update();
    }
    void step(NetworkFlow::Action action) {
        using Action = NetworkFlow::Action;
        // The room refreshes while the course picker owns the focus.
        if (selection_ && (action == Action::focus || action == Action::update)) return;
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
        case Action::select_course:
            selection_ = std::make_unique<RaceMenu>(game_, root_, font_, sprites_, strings_, network_->sequence(),
                                                    false, std::span<const std::string>{}, &network_->player_name_draft(), pack_);
            if (action == Action::select_course) selection_->select_network_course(network_->session().lobby().rules);
            return step(RaceMenu::Action::page);
        case Action::back:
            network_.reset();
            warning_.clear();
            selected_ = return_focus_;
            return leave(current_);
        case Action::race: {
            // The live session owns sockets and buffered messages. Keep
            // that session for both the course and the return to its lobby.
            const auto* monitor = screen();
            race_active_ = true;
            tick_.stop();
            background_->stop();
            sounds_.stop();
            music_.stop();
            try {
                const auto report = ride_(game_, network_->session(), monitor);
                if (const auto rounds = report.find("rounds"); rounds != report.end() && !rounds->empty())
                    remember_music_position(rounds->back());
                action = network_->finish(report);
            } catch (const std::exception& error) {
                end_race();
                start_music();
                network_->disconnected(error);
                break;
            }
            end_race();
            start_music();
            return step(action);
        }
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
            if (!network_ || !network_->polling()) throw;
            selection_.reset();
            network_->disconnected(error);
            step(NetworkFlow::Action::page);
        }
    }
    void step(RaceMenu::Action action) {
        switch (action) {
        case RaceMenu::Action::stop:
            selection_.reset();
            return step(network_->stop());
        case RaceMenu::Action::play:
            if (network_) {
                const auto action = network_->connect_rider(*selection_);
                selection_.reset();
                return step(action);
            }
            if (!profiles_) return launch(selection_->arguments() + live_graphics_arguments(screen()), selection_->loading());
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
        cancel_press();
        next_ = std::move(next);
        started_ = animation_tick_ = Clock::now();
        if (presentation_.reduce_motion) return finish_leave();
        background_->transition().start(MenuTransition::Phase::exit);
        tick_.start();
    }
    void activate(bool play_press_cue) {
        // The original text field takes focus, not button presses.
            if (selection_ && selection_->focused_name_field(selected_)) return;
        warning_.clear();
        if (play_press_cue) play(MenuSoundAction::press);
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
                selection_ = std::make_unique<RaceMenu>(game_, root_, font_, sprites_, strings_, action, !overlays_.empty(),
                                                        std::span<const std::string>{}, &arcade_text_, pack_);
                return step(RaceMenu::Action::page);
            }
            if (action == "ID_CHAMPIONSHIP_SEQUENCE" || action == "ID_OEE_HALF_PIPE" || action == "ID_OEE_STADIUM_RAMP") {
                if (!overlays_.empty()) throw std::runtime_error("Championship and Exhibition require unmodified data");
                const auto discipline = action == "ID_CHAMPIONSHIP_SEQUENCE" ? Discipline::Downhill :
                                        action == "ID_OEE_HALF_PIPE" ? Discipline::Halfpipe : Discipline::BigAir;
                return_focus_ = selected_;
                profiles_ = std::make_unique<ProfileMenu>(game_, root_, font_, sprites_, strings_, discipline,
                                                          selected_player_path_, &roster_cursor_);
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
                return show_keyboard_menu(this, game_, *background_, background_->transition().still_frame(),
                                          [this](bool pressed) {
                                              play(pressed ? MenuSoundAction::press : MenuSoundAction::focus);
                                          });
            if (action == "ID_OPTIONS_GRAPHICS") {
                return_focus_ = selected_;
                open_detail();
                return leave(current_);
            }
            if (action == "ID_OPTIONS_SOUND")
                return show_sound_options(this, game_, *background_, background_->transition().still_frame(),
                                          [this](MenuSoundAction cue, float sample_master) { play(cue, sample_master); },
                                          [this](float master) { set_music_master(master); });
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
    }
    void advance() {
        if (race_active_) return;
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
            try {
                music_.update();
            } catch (const std::runtime_error& error) {
                warning_ = QString::fromUtf8(error.what());
                music_.stop();
                update();
            }
        }
        bool sounds_playing = true;
        try {
            sounds_playing = sounds_.update() != 0;
        } catch (const std::exception& error) {
            warning_ = QString::fromUtf8(error.what());
            update();
        }
        auto& transition = background_->transition();
        // Keep the outgoing crossing sample for one tick before switching pages.
        if (incoming_ && transition.phase() == MenuTransition::Phase::idle) return finish_leave();
        const bool ready = page_ready();
        const auto now = Clock::now();
        if (transition.advance(std::chrono::duration<float>(now - std::exchange(animation_tick_, now)).count())) update();
        if (ready) {
            const bool animated = !presentation_.reduce_motion &&
                                  (selection_ ? selection_->animated() : club_ && club_->animated());
            if (animated) update();
            if (network_ && network_->polling()) {
                try {
                    network_input(true);
                } catch (const std::exception& error) {
                    selection_.reset();
                    network_.reset();
                    selected_ = return_focus_;
                    warning_ = QString::fromUtf8(error.what());
                    update();
                }
            } else if (!animated && !sounds_playing && !music_) tick_.stop();
        }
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
        // The original transfers a shared movie before disposing of the old
        // template's remaining players; setting its repeat option is not a restart.
        background_->stop_unshared_movie(*incoming_);
        background_ = std::exchange(incoming_, nullptr);
        enter();
    }
    void enter() {
        background_->play(!presentation_.reduce_motion);
        background_->transition().start(presentation_.reduce_motion ? MenuTransition::Phase::idle :
                                                                    MenuTransition::Phase::entrance);
        started_ = animation_tick_ = Clock::now();
        try {
            for (const auto& [name, backdrop] : backgrounds_) {
                if (&backdrop != background_) continue;
                const auto sample = page_sounds_.sample(name);
                if (sample.file) sounds_.play_page(sample, effects_gain());
                break;
            }
        } catch (const std::exception& error) { warning_ = QString::fromUtf8(error.what()); }
        tick_.start();
        // A still page has no animation tick to replace the race loading frame.
        update();
    }
    void reject() override {
        if (intro_) return begin_menu();
        if (!isEnabled() || !page_ready()) return;
        cancel_press();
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
        if (event->type() == controller_name_request()) {
            event->ignore();
            if (intro_ || !isVisible() || !isEnabled() || !page_ready() || prompt_focus_ >= 0 ||
                pressed_ >= 0 || !selection_) return false;
            const auto* modal = QApplication::activeModalWidget();
            if (modal && modal != this) return false;
            try {
                const auto action = selection_->edit_controller_focused_name(this, selected_);
                if (action == RaceMenu::KeyAction::pass) return false;
                if (action == RaceMenu::KeyAction::typed) play(MenuSoundAction::type);
            } catch (const std::exception& error) { warning_ = QString::fromUtf8(error.what()); }
            event->accept();
            update();
            return true;
        }
        // Intro_Video 40132b: consume the skip itself, including Tab and
        // mouse buttons. Motion alone must not focus a menu item or skip.
        if (intro_ && (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::KeyPress)) {
            if (event->type() != QEvent::KeyPress || !static_cast<QKeyEvent*>(event)->isAutoRepeat())
                begin_menu();
            return true;
        }
        if (event->type() == QEvent::KeyPress && page_ready() && selection_ && selection_->focused_name_field(selected_)) {
            auto* key = static_cast<QKeyEvent*>(event);
            // Let the text field see the press before Qt tries widget traversal.
            if (key->key() == Qt::Key_Tab || key->key() == Qt::Key_Backtab) {
                keyPressEvent(key);
                return true;
            }
        }
        if (button_capture()) {
            switch (event->type()) {
            case QEvent::Leave: set_button_lowered(false); break;
            case QEvent::FocusOut:
            case QEvent::WindowDeactivate:
            case QEvent::UngrabMouse:
            case QEvent::Hide: cancel_press(); break;
            default: break;
            }
        }
        return QDialog::event(event);
    }
    void keyPressEvent(QKeyEvent* key) override {
        if (!page_ready()) return;
        if (selection_) {
            try {
                using KeyAction = RaceMenu::KeyAction;
                const auto action = selection_->edit(*key, selected_);
                if (action == KeyAction::typed || action == KeyAction::typed_and_pass) play(MenuSoundAction::type);
                if (action == KeyAction::typed || action == KeyAction::update) return update();
            } catch (const std::exception& error) { warning_ = QString::fromUtf8(error.what()); return update(); }
        }
        if (menu_back_key(key->key())) {
            if (!key->isAutoRepeat()) reject();
            return;
        }
        if (menu_accept_key(key->key())) {
            if (!key->isAutoRepeat()) {
                cancel_press();
                activate(true);
            }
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
        if (delta && page_ready() && club_ && !selection_ && prompt_focus_ < 0 &&
            club_->scroll(delta > 0 ? -1 : 1)) return update();
        QDialog::wheelEvent(event);
    }
    void mouseMoveEvent(QMouseEvent* event) override {
        if (intro_ || !page_ready()) return;
        // Qt routes movement and release to this widget while the button is
        // held. Keep the original target even when crossing another button.
        if (button_capture()) {
            if (event->buttons().testFlag(Qt::LeftButton))
                return set_button_lowered(over_pressed_button(event->position()));
            cancel_press();
        }
        const auto index = hit(event->position());
        if (choosing_player()) profiles_->hover(index);
        if (network_ && !selection_) network_->hover(index);
        move_to(index);
    }
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton || !page_ready() || button_capture()) return;
        const auto index = hit(event->position());
        move_to(index);
        pressed_ = index;
        if (button_capture()) return set_button_lowered(true);
        if (choosing_player() && profiles_->select_row(pressed_)) {
            pressed_ = -1;
            update();
        }
    }
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton) return;
        if (button_capture()) {
            // UIT 10011280 tests the still-lowered button's location, then
            // raises it before delivering the click. Never hit another page.
            const bool click = page_ready() && button_lowered_ && over_pressed_button(event->position());
            cancel_press();
            if (click) activate(false);
            return;
        }
        const auto start = std::exchange(pressed_, -1);
        if (start >= 0 && page_ready() && start == hit(event->position())) {
            move_to(start);
            activate(true);
        }
    }
    void draw_prompt(QPainter& painter) const {
        const auto anchor = point(prompt_dialog_.position);
        const auto& panel = sprites_.at(prompt_dialog_.mesh);
        panel.draw(painter, anchor);
        const QPointF title(16, 30);
        const auto text_id = prompt_ == Prompt::exit ? "TEXT_ID_REALLY_QUIT" : "ID_ARE_YOU_SURE";
        font_.draw(painter, anchor + title, strings_.at(text_id), 1,
                    panel.bounds(anchor).width() - 2 * (title.x() - panel.origin.x()));
        for (int i = 0; i < int(prompt_dialog_.controls.size()); ++i) {
            const auto& sprite = prompt_button(i);
            const auto position = prompt_position(i);
            sprite.draw(painter, position);
            font_.draw_button(painter, sprite.bounds(position), button_label_offset_, prompt_dialog_.controls[i].label);
        }
    }
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        if (intro_) return intro_->draw(painter, rect());
        painter.fillRect(rect(), QColor(46, 76, 96));
        const auto visible = set_menu_canvas(painter, size());
        if (loading_) return loading_->draw(painter, font_, visible);
        background_->draw(painter, background_->transition().pose(), visible);
        painter.setClipRect(menu_canvas);
        const bool ready = page_ready();
        if (ready && has_panel()) {
            active_panel([&](const auto& panel) {
                const auto& page = panel.page();
                font_.draw(painter, title_, page.title, title_scale_, 820);
                font_.draw(painter, subtitle_, page.subtitle, subtitle_scale_, 820);
                if constexpr (requires { panel.draw(painter, selected_); }) panel.draw(painter, selected_);
                else panel.draw(painter, selected_, std::chrono::duration<double>(Clock::now() - started_).count(),
                                presentation_.reduce_motion);
                if (presentation_.highlight_focus && prompt_focus_ < 0) draw_menu_focus(painter, panel.focus_bounds(selected_));
            });
        } else if (ready) {
            font_.draw(painter, title_, page().title, title_scale_, 820);
            font_.draw(painter, subtitle_, page().subtitle, subtitle_scale_, 820);
            for (int i = 0; i < int(buttons().size()); ++i) {
                const auto& button = buttons()[i];
                const auto& panel = sprites_.at(button.mesh + (selected_ == i ? "_focus" : ""));
                const auto location = button_position(i);
                panel.draw(painter, location);
                if (button.action != "ID_DUMMY" && button.action != "ID_BACK")
                    font_.draw_button(painter, panel.bounds(location), button_label_offset_, button.label);
            }
            if (presentation_.highlight_focus && prompt_focus_ < 0)
                draw_menu_focus(painter, button_bounds(selected_));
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
               NetworkRide& ride, MenuRide& race, bool skip_art_pack)
        : game_(game), root_(root), overlays_(overlays), pack_(menu_art_pack(overlays, skip_art_pack)),
          strings_(menu_captions(game)),
          pages_(load_pages(game, strings_)), prompt_dialog_(menu_selection_page(game, strings_, "ID_ARE_YOU_SURE_DIALOG")),
          templates_(read_settings(game.require("data/main_menu/templates/page_list.txt"))),
          font_(game, pages_), ride_(ride), race_(race), sounds_(game), page_sounds_(game, templates_), music_(game) {
        setWindowTitle("Boarder Zone — Game menus");
        if (interactive) size_menu();
        else resize(960, 720);
        setMouseTracking(true);
        const auto headlines = menu_headlines(game);
        title_ = point(headlines.title_position);
        subtitle_ = point(headlines.subtitle_position);
        title_scale_ = headlines.title_scale;
        subtitle_scale_ = headlines.subtitle_scale;
        const auto& choices = prompt_dialog_.controls;
        if (choices.size() != 2 || choices[0].id != "ID_YES" || choices[1].id != "ID_NO")
            throw std::runtime_error("Invalid confirmation buttons");
        sprites_ = load_controls(pack_);
        const auto offsets = read_settings(game.require("supreme/main_menu/main_menu/menu_text_offsets.txt"));
        button_label_offset_ = point(vector3(offsets, "button_label_offset"));
        font_.include(strings_.at("TEXT_ID_REALLY_QUIT"));
        font_.include(strings_.at("ID_ARE_YOU_SURE"));
        for (const auto& button : choices) font_.include(button.label);
        background_ = background("mainmenu_black");
        tick_.setInterval(10);
        connect(&tick_, &QTimer::timeout, this, [this] { advance(); });
        if (interactive) {
            surface_.emplace(*this).prepare_menu();
            surface_->skip_art_pack = skip_art_pack || !overlays.empty();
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

void show_original_controls(const fs::path& root, const std::vector<fs::path>& overlays, bool skip_art_pack) {
    const Installation game(root, overlays);
    const auto presentation = menu_presentation();
    // Match the size inherited from the menu without running its intro,
    // starting music or loading unrelated pages.
    QDialog host;
    size_menu_window(host, presentation.size_percent);
    const auto templates = read_settings(game.require("data/main_menu/templates/page_list.txt"));
    MenuFilms films;
    MenuBackdrop background(game, "mainmenu_black", films, &host, block(templates, "mainmenu_black"),
                            menu_art_pack(overlays, skip_art_pack));
    background.play(!presentation.reduce_motion);
    MenuSoundPlayer sounds(game);
    QTimer tick;
    tick.setInterval(10);
    QObject::connect(&tick, &QTimer::timeout, [&] {
        try {
            if (!sounds.update()) tick.stop();
        } catch (const std::exception& error) {
            qWarning("%s", error.what());
        }
    });
    show_keyboard_menu(&host, game, background, background.transition().still_frame(), [&](bool pressed) {
        try {
            if (sounds.play(pressed ? MenuSoundAction::press : MenuSoundAction::focus, effects_gain())) tick.start();
        } catch (const std::exception& error) {
            qWarning("%s", error.what());
        }
    });
}

void show_original_menu(const fs::path& root, const std::vector<fs::path>& overlays, const fs::path& capture,
                        NetworkRide& ride, MenuRide& race, bool skip_art_pack) {
    const Installation game(root, overlays);
    if (capture.empty()) set_raw_gamepad_navigation(raw_navigation_selected(game));
    MenuViewer viewer(game, root, overlays, capture.empty(), ride, race, skip_art_pack);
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
