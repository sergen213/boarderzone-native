#include "network_game.hpp"
#include "network_endpoint.hpp"
#include "gamepad_navigation.hpp"
#include "graphics_menu.hpp"
#include "menu_progress.hpp"
#include "music_session.hpp"
#include <iostream>
#include <algorithm>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStackedWidget>
#include <QTabWidget>
#include <QThreadPool>
#include <QTimer>
#include <QVBoxLayout>

#include <nlohmann/json.hpp>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
QString title(QString name) {
    name.replace('_', ' ');
    if (!name.isEmpty()) name[0] = name.front().toUpper();
    return name;
}

QString equipment(const std::string& key) {
    return title(QString::fromStdString(key).section('/', -2, -2));
}

QString course_name(const std::string& key) {
    const auto path = QString::fromStdString(key);
    return title(path.section('/', 2, 2)) + " / " + title(path.section('/', -2, -2));
}

QString results_text(const nlohmann::json& report) {
    const auto score = [](const nlohmann::json& row) {
        return QString::fromStdString(row.at("name").get_ref<const std::string&>()) + "    ·    " +
               QString::number(row.at("points").get<unsigned>()) + " pts";
    };
    const bool aborted = report.at("aborted").get<bool>();
    QStringList lines{aborted ? "Race stopped" : "Race complete", "", "TOTAL POINTS"};
    for (const auto& row : report.at("standings")) lines << score(row);
    unsigned number = 0;
    for (const auto& round : report.at("rounds")) {
        lines << "" << QString("ROUND %1").arg(++number);
        for (const auto& rider : round.at("field").at("riders")) {
            const auto& place = rider.at("place");
            if (place.is_null()) {
                lines << (rider.at("disconnected").get<bool>() ? "Disconnected    " : "DNF    ") + score(rider);
            } else {
                lines << QString::number(place.get<unsigned>()) + ".    " + score(rider) + "    ·    " +
                         QString::number(rider.at("seconds").get<double>(), 'f', 2) + " s";
            }
        }
    }
    return lines.join('\n');
}

class NetworkMenu final : public QWidget {
public:
    NetworkMenu(const Installation& game, const fs::path& root, bool join_tab) : game_(game) {
        setWindowTitle("Boarder Zone  /  Network Race");
        resize(760, 560);
        setObjectName("network");
        setStyleSheet(R"(
            #network, QTabWidget::pane { background: #102437; color: #e5f5ff; }
            QLabel, QCheckBox { color: #d5e8f4; }
            QLabel#title { color: #70e4df; font-weight: bold; font-style: italic; }
            QLineEdit, QListView, QPlainTextEdit, QSpinBox, QComboBox {
                background: #091826; color: #e5f5ff; border: 1px solid #36536b; padding: 5px;
                selection-background-color: #166579; selection-color: white;
            }
            QLineEdit { placeholder-text-color: #a0bbcf; }
            QListView::item { padding: 4px; }
            QPushButton, QTabBar::tab {
                background: #203e56; color: #e5f5ff; padding: 6px 11px; border: 1px solid #36536b;
            }
            QPushButton:hover, QTabBar::tab:hover { background: #29536d; }
            QPushButton#action:enabled, QTabBar::tab:selected { background: #70e4df; color: #091826; }
            QPushButton:disabled, QCheckBox:disabled { color: #88a2b5; }
            QPushButton:focus, QLineEdit:focus, QListView:focus { border-color: #ffa956; }
            QTabWidget::pane { border: 1px solid #36536b; }
        )");
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(18, 16, 18, 16);
        auto* heading = new QLabel("BOARDER ZONE    /    NETWORK RACE");
        heading->setObjectName("title");
        auto heading_font = font();
        heading_font.setPointSizeF(heading_font.pointSizeF() * 1.5);
        heading->setFont(heading_font);
        layout->addWidget(heading);
        layout->addWidget(pages_, 1);
        build_setup(root, join_tab);
        build_lobby();
        auto* results = new QVBoxLayout(summary_);
        results_->setReadOnly(true);
        results_->setAccessibleName("Race results");
        results->addWidget(results_, 1);
        auto* back = new QPushButton("Back to setup");
        connect(back, &QPushButton::clicked, this, [this] { pages_->setCurrentWidget(setup_); });
        results->addWidget(back);
        pages_->addWidget(summary_);
    }

private:
    enum class Action { Host, Join, Poll, Ready, Start };

    void build_setup(const fs::path& root, bool join_tab) {
        pages_->addWidget(setup_);
        auto* setup = new QVBoxLayout(setup_);
        auto* identity = new QHBoxLayout;
        name_->setMaxLength(19);
        name_->setPlaceholderText("Player name (Latin-1)");
        name_->setAccessibleName("Player name");
        identity->addWidget(name_, 1);
        identity->addWidget(new QLabel("Character"));
        player_->setAccessibleName("Character");
        identity->addWidget(player_);
        identity->addWidget(new QLabel("Board"));
        board_->setAccessibleName("Board");
        identity->addWidget(board_);
        identity->addWidget(goofy_);
        setup->addLayout(identity);

        const auto catalog = inspect_installation(game_);
        const auto unlocks = menu_unlocks(game_, root);
        const auto defaults = read_course_defaults(game_);
        goofy_->setChecked(defaults.goofy);
        const auto selected = default_course(defaults);
        populate_equipment(*player_, *board_, catalog, unlocks);
        for (const auto& key : catalog.tracks) {
            if (!valid_race_course(key) || !course_unlocked(unlocks, key)) continue;
            course_->addItem(course_name(key), QString::fromStdString(key));
            if (key == selected) course_->setCurrentIndex(course_->count() - 1);
        }

        auto* tabs = new QTabWidget;
        setup->addWidget(tabs, 1);
        auto* host = new QWidget;
        tabs->addTab(host, "Host");
        auto* options = new QFormLayout(host);
        NetworkOptions host_defaults;
        host_defaults.host = true;
        host_fields_ = new NetworkEndpointFields(host_defaults);
        options->addRow(host_fields_);
        course_->setAccessibleName("Course");
        options->addRow("Course", course_);
        weather_->setAccessibleName("Lighting");
        weather_->addItems({"Sunset", "Day", "Cloudy", "Night"});
        weather_->setCurrentText(title(QString::fromStdString(defaults.weather)));
        options->addRow("Lighting", weather_);
        auto* create = new QPushButton("Host race");
        create->setObjectName("action");
        create->setEnabled(course_->count() && player_->count() && board_->count());
        connect(create, &QPushButton::clicked, this, [this] { pump(Action::Host); });
        options->addRow(create);

        auto* join = new QWidget;
        tabs->addTab(join, "Join");
        if (join_tab) tabs->setCurrentWidget(join);
        auto* guest = new QVBoxLayout(join);
        auto* connect_to_host = new QPushButton("Join race");
        connect_to_host->setObjectName("action");
        connect_to_host->setEnabled(player_->count() && board_->count());
        connect(connect_to_host, &QPushButton::clicked, this, [this] { pump(Action::Join); });
        join_fields_ = new NetworkEndpointFields(NetworkOptions{}, "255.255.255.255", connect_to_host, search_);
        guest->addWidget(join_fields_);
        connect(search_, &QPushButton::clicked, this, [this] { discover(); });
        listings_->setAccessibleName("Advertised races");
        guest->addWidget(listings_, 1);
        connect(listings_, &QListWidget::currentRowChanged, this, [this](int row) {
            if (row < 0) return;
            auto* item = listings_->item(row);
            join_fields_->select_host(item->data(Qt::UserRole).toString(),
                                      static_cast<std::uint16_t>(item->data(Qt::UserRole + 1).toUInt()));
        });
        status_->setTextFormat(Qt::PlainText);
        status_->setWordWrap(true);
        setup->addWidget(status_);
        if (!player_->count() || !board_->count() || !course_->count())
            status_->setText("Missing riders, boards or downhill courses. Check the game data in the launcher.");
    }

    void discover() {
        listings_->clear();
        std::string destination;
        try {
            destination = join_fields_->discovery_address();
        } catch (const std::invalid_argument& error) {
            status_->setText(QString::fromUtf8(error.what()));
            return;
        }
        status_->setText("Looking for advertised races…");
        setup_->setEnabled(false);
        search_->setEnabled(false);
        const auto port = join_fields_->port();
        worker_.start([this, destination = std::move(destination), port] {
            std::vector<ListedRace> races;
            QString error;
            try {
                races = discover_races(destination, port, 500);
            } catch (const std::exception& exception) {
                error = QString::fromUtf8(exception.what());
            }
            QMetaObject::invokeMethod(this, [this, races = std::move(races), error] {
                for (const auto& race : races) {
                    const auto address = QString::fromStdString(race.address);
                    auto* item = new QListWidgetItem(QString::fromStdString(race.host) + "    ·    " +
                        course_name(race.course) + QString("    ·    %1/%2    ·    ").arg(race.players).arg(race.capacity) +
                        address + "    port " + QString::number(race.port), listings_);
                    item->setData(Qt::UserRole, address);
                    item->setData(Qt::UserRole + 1, race.port);
                }
                status_->setText(error.isEmpty() && races.empty() ? "No advertised races found on this port." : error);
                setup_->setEnabled(true);
                QTimer::singleShot(1500, search_, [this] { search_->setEnabled(true); });
            });
        });
    }

    NetworkOptions options(bool host) const {
        NetworkOptions out;
        out.host = host;
        (host ? host_fields_ : join_fields_)->apply(out);
        out.rider.name = name_->text().trimmed().toStdString();
        if (!valid_race_name(out.rider.name))
            throw std::runtime_error("Enter a player name using 1–19 printable Latin-1 characters.");
        out.rider.player = player_->currentData().toString().toStdString();
        out.rider.board = board_->currentData().toString().toStdString();
        out.rider.goofy = goofy_->isChecked();
        if (host) {
            out.rules.course = course_->currentData().toString().toStdString();
            out.rules.weather = weather_->currentText().toLower().toStdString();
        }
        return out;
    }

    void build_lobby() {
        pages_->addWidget(lobby_);
        auto* layout = new QVBoxLayout(lobby_);
        endpoint_->setTextFormat(Qt::PlainText);
        layout->addWidget(endpoint_);
        details_->setTextFormat(Qt::PlainText);
        layout->addWidget(details_);
        riders_->setAccessibleName("Lobby riders");
        layout->addWidget(riders_, 1);
        layout->addWidget(new QLabel("At least two riders are needed. When everyone is ready, the host can start."));
        auto* actions = new QHBoxLayout;
        auto* leave = new QPushButton("Disconnect");
        connect(leave, &QPushButton::clicked, this, [this] { disconnect_race(); });
        actions->addWidget(leave);
        actions->addStretch();
        connect(ready_, &QCheckBox::clicked, this, [this] { pump(Action::Ready); });
        actions->addWidget(ready_);
        start_->setObjectName("action");
        connect(start_, &QPushButton::clicked, this, [this] { pump(Action::Start); });
        actions->addWidget(start_);
        layout->addLayout(actions);
        poll_.setSingleShot(true);
        connect(&poll_, &QTimer::timeout, this, [this] { pump(Action::Poll); });
    }

    void open_lobby(const NetworkOptions& setup) {
        session_ = std::make_unique<NetworkSession>(game_, setup);
        QString address = setup.host ? "Hosting on " : "Host: ";
        address += QString::fromStdString(setup.address) + "    ·    port " + QString::number(session_->port());
        if (!setup.allowlist.empty()) address += "    ·    Private";
        if (setup.advertise) address += "    ·    LAN discovery on";
        endpoint_->setText(address);
        details_->setText("Connecting…");
        riders_->clear();
        seats_.clear();
        ready_->setChecked(false);
        ready_->setEnabled(false);
        start_->setVisible(setup.host);
        start_->setEnabled(false);
        status_->clear();
        pages_->setCurrentWidget(lobby_);
    }

    void refresh_lobby() {
        const auto& lobby = session_->lobby();
        if (lobby.seats == seats_) return;
        seats_ = lobby.seats;
        const auto& rules = lobby.rules;
        details_->setText(course_name(rules.course) + "    ·    " + title(QString::fromStdString(rules.weather)) +
                          QString("    ·    Rounds: %1    ·    Riders: %2/%3").arg(rules.rounds).arg(seats_.size()).arg(rules.capacity));
        riders_->clear();
        for (unsigned i = 0; i < seats_.size(); ++i) {
            const auto& seat = seats_[i];
            QString line = seat.ready ? "Ready    ·    " : "Waiting    ·    ";
            line += QString::fromStdString(seat.rider.name);
            if (!i) line += " (host)";
            if (i == lobby.local_lane) line += " (you)";
            riders_->addItem(line + "    ·    " + equipment(seat.rider.player) + " / " + equipment(seat.rider.board));
        }
        // Keep a guest's requested state disabled until the host echoes it.
        ready_->setEnabled(ready_->isChecked() == seats_.at(lobby.local_lane).ready);
        start_->setEnabled(session_->can_start());
    }

    void disconnect_race() {
        poll_.stop();
        session_.reset();
        pages_->setCurrentWidget(setup_);
    }

    void pump(Action action) {
        // Only rearm after a complete lobby update. No timer runs during SDL or error handling.
        poll_.stop();
        try {
            if (action == Action::Host || action == Action::Join) open_lobby(options(action == Action::Host));
            else if (action == Action::Ready) {
                ready_->setEnabled(false);
                session_->ready(ready_->isChecked());
            } else if (action == Action::Start) session_->start();
            if (!session_->poll_lobby()) {
                refresh_lobby();
                poll_.start(25);
                return;
            }
            hide();
            const auto report = play_network_session(game_, *session_);
            session_.reset();
            results_->setPlainText(results_text(report));
            pages_->setCurrentWidget(summary_);
            show();
        } catch (const std::exception& error) {
            disconnect_race();
            status_->setText(QString::fromUtf8(error.what()));
            show();
        }
    }

    const Installation& game_;
    QStackedWidget* pages_ = new QStackedWidget;
    QWidget* setup_ = new QWidget;
    QLineEdit* name_ = new QLineEdit;
    QComboBox* player_ = new QComboBox;
    QComboBox* board_ = new QComboBox;
    QCheckBox* goofy_ = new QCheckBox("Goofy");
    NetworkEndpointFields* host_fields_ = nullptr;
    NetworkEndpointFields* join_fields_ = nullptr;
    QComboBox* course_ = new QComboBox;
    QComboBox* weather_ = new QComboBox;
    QPushButton* search_ = new QPushButton("Search LAN");
    QListWidget* listings_ = new QListWidget;
    QLabel* status_ = new QLabel;
    QWidget* lobby_ = new QWidget;
    QLabel* endpoint_ = new QLabel;
    QLabel* details_ = new QLabel;
    QListWidget* riders_ = new QListWidget;
    QCheckBox* ready_ = new QCheckBox("Ready");
    QPushButton* start_ = new QPushButton("Start race");
    QWidget* summary_ = new QWidget;
    QPlainTextEdit* results_ = new QPlainTextEdit;
    std::unique_ptr<NetworkSession> session_;
    std::vector<LobbySeat> seats_;
    QTimer poll_;
    QThreadPool worker_;
};
} // namespace

nlohmann::json play_network_session(const Installation& game, NetworkSession& session) {
    ViewOptions view;
    apply_live_graphics(view);
    return run_network_game(game, session, std::move(view));
}

int show_network_menu(const fs::path& destination, int argc, char** argv, bool join_tab) {
    QApplication application(argc, argv);
    QApplication::setApplicationName("boarderzone-native");
    QApplication::setApplicationDisplayName("Boarder Zone");
    install_gamepad_navigation();
    const auto root = destination.empty() ? default_installation() : destination;
    const Installation game(root);
    NetworkMenu menu(game, root, join_tab);
    menu.show();
    const int status = application.exec();
    if (music_counters().tracks || music_counters().halfpipe)
        std::cout << nlohmann::json{{"music", music_position()}} << '\n';
    return status;
}
} // namespace boarder
