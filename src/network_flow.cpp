#include "network_flow.hpp"
#include "network_endpoint.hpp"
#include "network_picker.hpp"
#include "network_summary.hpp"
#include "network_wait.hpp"
#include "race_menu.hpp"
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace boarder {
using namespace std::chrono_literals;

// B/E 413730 has a separate name rejection page. B/E 40a520 uses
// ID_NETWORK_DISCONNECTED when the remote game is no longer available.
struct NetworkFlow::Notice {
    MenuSelectionPage layout;
    MenuFont& font;
    MenuSprites& sprites;
    int button;
    const Action return_action;
    explicit Notice(NetworkFlow& flow, bool duplicate)
        : layout(menu_selection_page(flow.game_, flow.strings_, duplicate ? "ID_NETWORK_NAME_RESERVED" : "ID_NETWORK_DISCONNECTED")),
          font(flow.font_), sprites(flow.sprites_), button(-1), return_action(duplicate ? Action::page : Action::back) {
        font.include(layout.title);
        font.include(layout.subtitle);
        for (int i = 0; i < int(layout.controls.size()); ++i) {
            const auto& c = layout.controls[i];
            if (c.kind == "Text_Shower") font.include(c.label);
            if (c.id != "ID_BACK") continue;
            button = i;
            if (!sprites.contains(c.mesh)) load_menu_sprites(sprites, flow.game_, c.mesh);
            if (!sprites.contains(c.mesh + "_focus")) throw std::runtime_error("Missing network Back button");
        }
        if (button < 0) throw std::runtime_error("Missing network error controls");
    }
    const MenuSelectionPage& page() const { return layout; }
    int initial_focus() const { return button; }
    int navigate(int, int, int) const { return button; }
    QRectF focus_bounds(int) const {
        const auto& c = layout.controls[button];
        return sprites.at(c.mesh + "_focus").bounds({c.position.x, c.position.y});
    }
    int hit(QPointF point) const { return focus_bounds(button).contains(point) ? button : -1; }
    void draw(QPainter& painter, int, double, bool) const {
        for (const auto& c : layout.controls) {
            const QPointF point(c.position.x, c.position.y);
            if (c.kind == "Text_Shower") font.draw(painter, point, c.label, c.scale, c.width);
            if (c.id == "ID_BACK") sprites.at(c.mesh + "_focus").draw(painter, point);
        }
    }
};

NetworkFlow::NetworkFlow(const Installation& game, MenuFont& font, MenuSprites& sprites,
                         const MenuStrings& strings, bool host)
    : game_(game), font_(font), sprites_(sprites), strings_(strings) {
    options_.host = host;
    options_.live_room = true;
    picker_ = std::make_unique<NetworkPicker>(game, font, sprites, strings, options_);
}
NetworkFlow::~NetworkFlow() = default;

std::string_view NetworkFlow::sequence() const {
    return options_.host ? "ID_MULTIPLAYER_NETWORK_RACE_START_GAME_SEQUENCE" : "ID_MULTIPLAYER_NETWORK_RACE_JOIN_GAME_SEQUENCE";
}

decltype(auto) NetworkFlow::panel(auto visit) const {
    if (notice_) return visit(*notice_);
    if (results_) return visit(*results_);
    if (wait_) return visit(*wait_);
    return visit(*picker_);
}
const MenuSelectionPage& NetworkFlow::page() const {
    return panel([](const auto& view) -> const MenuSelectionPage& { return view.page(); });
}
int NetworkFlow::initial_focus() const { return panel([](const auto& view) { return view.initial_focus(); }); }
int NetworkFlow::navigate(int from, int dx, int dy) const {
    return panel([&](const auto& view) { return view.navigate(from, dx, dy); });
}
int NetworkFlow::hit(QPointF point) const { return panel([&](const auto& view) { return view.hit(point); }); }
void NetworkFlow::hover(int index) {
    if (!notice_ && !results_ && !wait_) picker_->hover(index);
}
QRectF NetworkFlow::focus_bounds(int index) const {
    return panel([&](const auto& view) { return view.focus_bounds(index); });
}
void NetworkFlow::draw(QPainter& painter, int focus, double seconds, bool reduce_motion) const {
    panel([&](const auto& view) { view.draw(painter, focus, seconds, reduce_motion); });
}

void NetworkFlow::discover() {
    if (Clock::now() < next_search_) return;
    searching_ = true;
    status_ = "Looking for advertised races…";
    // The worker owns only its request and result. Destruction joins the pool
    // before any controls are released; queued replies belong to this visit.
    worker_.start([this, target = discovery_address_, port = options_.port] {
        std::vector<ListedRace> races;
        QString error;
        try {
            races = discover_races(target, port, 500);
        } catch (const std::exception& failure) {
            error = QString::fromUtf8(failure.what());
        }
        QMetaObject::invokeMethod(this, [this, races = std::move(races), error]() mutable {
            status_ = error.isEmpty() && races.empty() ? "No advertised races found on this port." : error;
            try {
                picker_->discovered(std::move(races));
            } catch (const std::exception& failure) {
                status_ = QString::fromUtf8(failure.what());
            }
            search_complete_ = true;
            next_search_ = Clock::now() + 1500ms;
        });
    });
}

NetworkFlow::Action NetworkFlow::back() {
    status_.clear();
    if (notice_) {
        const auto action = notice_->return_action;
        notice_.reset();
        return action;
    }
    if (results_) {
        if (results_->back()) results_.reset();
        return Action::page;
    }
    if (!wait_) return Action::back;
    // Both originals step back to the host's track page without closing
    // the connection (40b170, 43344f); the guest's Stop exits the sequence.
    return options_.host ? Action::select_course : stop();
}

NetworkFlow::Action NetworkFlow::stop() {
    close_lobby();
    return Action::back;
}

NetworkFlow::Action NetworkFlow::choose(QWidget* parent, int index) {
    if (notice_) return back();
    if (results_) {
        if (results_->choose(index)) results_.reset();
        return Action::page;
    }
    if (wait_) {
        if (wait_->focus_bounds(index).isEmpty()) return Action::update;
        switch (wait_->choose(index)) {
        case NetworkWait::Action::back: return back();
        case NetworkWait::Action::start:
            session_->start();
            next_poll_ = {};
            return poll(); // Consume Load before accepting another button press.
        case NetworkWait::Action::ready: {
            const auto& lobby = session_->lobby();
            const auto requested = !lobby.seats.at(lobby.local_lane).ready;
            session_->ready(requested);
            if (!options_.host) requested_ready_ = ReadyRequest{lobby.revision, requested};
            return refresh_wait();
        }
        }
    }
    if (searching_) return Action::idle;
    status_.clear();
    switch (picker_->choose(index, options_)) {
    case NetworkPicker::Action::back: return Action::back;
    case NetworkPicker::Action::update: break;
    case NetworkPicker::Action::proceed: return Action::select;
    case NetworkPicker::Action::discover: discover(); break;
    case NetworkPicker::Action::settings:
        if (edit_network_endpoint(parent, options_, discovery_address_)) {
            picker_ = std::make_unique<NetworkPicker>(game_, font_, sprites_, strings_, options_);
            return Action::page;
        }
        break;
    }
    return Action::update;
}

NetworkFlow::Action NetworkFlow::connect_rider(const RaceMenu& selection) {
    if (session_) {
        NetworkOptions choices;
        selection.network_choices(choices);
        session_->select_course(std::move(choices.rules.course), std::move(choices.rules.weather));
        refresh_wait();
        return Action::page;
    }
    selection.network_choices(options_);
    // Unlike the separate Windows server, the native listener needs the
    // final course and capacity before it can accept a join or advertise.
    auto wait = std::make_unique<NetworkWait>(game_, font_, sprites_, strings_, options_);
    auto session = std::make_unique<NetworkSession>(game_, options_);
    wait->refresh(session->lobby(), session->port(), false, false);
    session_ = std::move(session);
    wait_ = std::move(wait);
    return Action::page;
}

NetworkFlow::Action NetworkFlow::refresh_wait() {
    const auto& lobby = session_->lobby();
    const auto focus = wait_->initial_focus();
    if (requested_ready_ && (requested_ready_->revision != lobby.revision || lobby.seats.empty() ||
                             lobby.seats.at(lobby.local_lane).ready == requested_ready_->value))
        requested_ready_.reset();
    if (!wait_->refresh(lobby, session_->port(), session_->can_start(), requested_ready_.has_value()))
        return Action::idle;
    if (results_) return results_->refresh_roster(lobby) ? Action::update : Action::idle;
    return focus != wait_->initial_focus() ? Action::focus : Action::update;
}
NetworkFlow::Action NetworkFlow::poll() {
    if (search_complete_) {
        searching_ = search_complete_ = false;
        return Action::update;
    }
    if (!session_ || Clock::now() < next_poll_) return Action::idle;
    next_poll_ = Clock::now() + 25ms;
    if (session_->poll_lobby()) return Action::race;
    return refresh_wait();
}

void NetworkFlow::close_lobby() {
    session_.reset();
    wait_.reset();
    requested_ready_.reset();
}
NetworkFlow::Action NetworkFlow::finish(const nlohmann::json& report) {
    // B/E 40a8c0 returns ID_STOP_SEQUENCE for ABORTED without a results or error page.
    if (report.at("aborted").get<bool>()) return stop();
    // B/E 40a8c0: OK returns to the waiting room. Keep the local rider's
    // confirmed race lane even when the lobby has already compacted.
    const auto lane = report.at("local_lane").get<unsigned>();
    refresh_wait();
    results_ = std::make_unique<NetworkSummary>(game_, font_, sprites_, strings_, report, lane);
    results_->refresh_roster(session_->lobby());
    next_poll_ = {};
    return Action::page;
}
void NetworkFlow::disconnected(const std::exception& error) {
    close_lobby();
    results_.reset();
    const bool duplicate = dynamic_cast<const NetworkNameReserved*>(&error) != nullptr;
    status_ = duplicate ? QString{} : QString::fromUtf8(error.what());
    notice_ = std::make_unique<Notice>(*this, duplicate);
}
} // namespace boarder
