#pragma once
#include "menu_art.hpp"
#include "network_session.hpp"
#include <QThreadPool>
#include <chrono>
#include <nlohmann/json_fwd.hpp>

namespace boarder {
class NetworkPicker;
class NetworkWait;
class NetworkSummary;
class RaceMenu;

// One visit to Host or Join. The room stays connected through races,
// summaries and course selection until a player leaves.
class NetworkFlow final : public QObject {
public:
    NetworkFlow(const Installation& game, MenuFont& font, MenuSprites& sprites,
                const MenuStrings& strings, bool host);
    ~NetworkFlow() override;
    enum class Action { idle, update, focus, page, select, select_course, back, race };
    const MenuSelectionPage& page() const;
    int initial_focus() const;
    int hit(QPointF point) const;
    void hover(int index);
    int navigate(int from, int dx, int dy) const;
    QRectF focus_bounds(int index) const;
    void draw(QPainter& painter, int focus, double seconds, bool reduce_motion) const;
    Action choose(QWidget* parent, int index);
    Action back();
    Action stop();
    std::string_view sequence() const;
    std::optional<std::string>& player_name_draft() { return player_name_draft_; }
    Action connect_rider(const RaceMenu& selection);
    bool polling() const { return session_ || searching_; }
    Action poll();
    NetworkSession& session() { return *session_; }
    Action finish(const nlohmann::json& report);
    void disconnected(const std::exception& error);
    const QString& status() const { return status_; }
private:
    struct Notice;
    const Installation& game_;
    MenuFont& font_;
    MenuSprites& sprites_;
    const MenuStrings& strings_;
    NetworkOptions options_;
    // While revisiting setup, retain the field, even if the rider cleared it.
    // The nickname in preferences is still saved only on confirmation.
    std::optional<std::string> player_name_draft_;
    std::string discovery_address_ = "255.255.255.255";
    std::unique_ptr<NetworkPicker> picker_;
    std::unique_ptr<NetworkWait> wait_;
    std::unique_ptr<NetworkSummary> results_;
    std::unique_ptr<Notice> notice_;
    std::unique_ptr<NetworkSession> session_;
    struct ReadyRequest { unsigned revision; bool value; };
    std::optional<ReadyRequest> requested_ready_;
    QString status_;
    using Clock = std::chrono::steady_clock;
    Clock::time_point next_poll_{}, next_search_{};
    bool searching_ = false, search_complete_ = false;
    QThreadPool worker_;
    decltype(auto) panel(auto visit) const;
    void close_lobby();
    Action refresh_wait();
    void discover();
};
} // namespace boarder
