#include "championship_menu.hpp"
#include "championship.hpp"
#include "club_event.hpp"
#include "controller_name.hpp"
#include "gamepad_navigation.hpp"
#include "ride_device.hpp"
#include "launcher_workspace.hpp"
#include "menu_progress.hpp"
#include "player_profiles.hpp"
#include "roster_items.hpp"

#include <QComboBox>
#include <QCheckBox>
#include <QCoreApplication>
#include <QDialog>
#include <QFile>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>

#include <nlohmann/json.hpp>
#include <stdexcept>

namespace boarder {
namespace {
using nlohmann::json;
QString display_path(const fs::path& path) { return QFile::decodeName(path.c_str()); }
fs::path local_path(const QString& path) { return QFile::encodeName(path).toStdString(); }

QString title(QString name) {
    if (!name.isEmpty()) name[0] = name.front().toUpper();
    return name;
}

QString profile_progress(const Championship& profile) {
    const auto& career = profile.career;
    QString progress = QString("%1  /  %2").arg(QString::fromStdString(career.human.character),
                                                QString::fromStdString(career.human.board));
    if (profile.qualifier) progress += "  •  Downhill grid ready";
    const auto series = [&](const char* name, Discipline discipline, unsigned counter) {
        const auto& standing = career.human.standings[static_cast<std::size_t>(discipline)];
        progress += QString("\n%1  •  Club %2  •  %3 pts  •  %4/3 complete")
            .arg(name).arg(standing.club).arg(standing.points).arg(career.completed[counter]);
    };
    series("Downhill", Discipline::Downhill, 0);
    series("Big air", Discipline::BigAir, 2);
    series("Halfpipe", Discipline::Halfpipe, 3);
    return progress;
}

class ChampionshipMenu final : public QDialog {
public:
    ChampionshipMenu(QWidget* parent, const fs::path& root)
        : QDialog(parent), root_(fs::canonical(root)), game_(root_) {
        if (!parent) set_raw_gamepad_navigation(raw_navigation_selected(game_));
        setWindowTitle("Championship");
        resize(760, 540);

        auto* layout = tool_.layout();
        tool_.load(game_);
        auto* setup = new QHBoxLayout;
        name_->setPlaceholderText("Player name");
        name_->setAccessibleName("Player name");
        name_->setProperty(controller_name_property, true);
        setup->addWidget(name_, 1);
        setup->addWidget(new QLabel("Rider"));
        rider_->setAccessibleName("Rider");
        setup->addWidget(rider_);
        setup->addWidget(new QLabel("Board"));
        board_->setAccessibleName("Board");
        setup->addWidget(board_);
        button(setup, "&New…", [this] { create(false); });
        layout->addLayout(setup);

        auto* files = new QHBoxLayout;
        button(files, "&Profiles…", [this] { browse(); });
        button(files, "&Resume folder…", [this] { resume_folder(); });
        button(files, "&Import .sav…", [this] { create(true); });
        copy_ = button(files, "&Copy as…", [this] { copy_profile(); });
        export_ = button(files, "E&xport .sav…", [this] { export_profile(); });
        files->addStretch();
        layout->addLayout(files);
        folder_->setReadOnly(true);
        folder_->setAccessibleName("Current championship folder");
        folder_->setPlaceholderText("No profile open");
        layout->addWidget(folder_);
        auto* series = new QHBoxLayout;
        series->addWidget(new QLabel("Discipline"));
        discipline_->setAccessibleName("Discipline");
        discipline_->addItem("Downhill championship", "");
        discipline_->addItem("Exhibition — Big air", "air");
        discipline_->addItem("Exhibition — Halfpipe", "pipe");
        series->addWidget(discipline_);
        equipment_->setAccessibleName("Unlocked boards");
        series->addWidget(equipment_);
        series->addWidget(goofy_);
        equip_ = button(series, "Equip", [this] {
            if (equipment_->currentIndex() < 0 || equipment_->currentText().toStdString() == state_.at("board").get<std::string>()) return;
            start(current_, {"--equip-board", display_path(current_), equipment_->currentText()});
        });
        series->addStretch();
        layout->addLayout(series);
        connect(discipline_, &QComboBox::currentIndexChanged, this, [this] { show_discipline(); });
        summary_->setTextFormat(Qt::PlainText);
        summary_->setWordWrap(true);
        layout->addWidget(summary_);
        grid_->setAccessibleName("Championship riders");
        layout->addWidget(grid_, 1);
        result_->setTextFormat(Qt::PlainText);
        result_->setWordWrap(true);
        layout->addWidget(result_);

        auto* play = new QHBoxLayout;
        practice_ = button(play, "Practice", [this] {
            const auto event = exhibition();
            run(event.isEmpty() ? QString("practice") : event + "-practice");
        });
        qualifier_->setAccessibleName("Qualifier");
        qualifier_->addItem("Time trial", "time");
        qualifier_->addItem("Big air", "air");
        qualifier_->addItem("Halfpipe", "pipe");
        qualifier_->addItem("Skip qualifying", "skip");
        play->addWidget(qualifier_);
        qualify_ = button(play, "Qualify", [this] { run(qualifier_->currentData().toString()); });
        race_ = button(play, "Race", [this] {
            const auto event = exhibition();
            run(event.isEmpty() ? QString("race") : event + "-event");
        });
        play->addStretch();
        button(play, "Close", [this] { reject(); });
        layout->addLayout(play);
        enable_events(false);

        for (const auto id : playable_riders) {
            const auto config = resource_key("data/characters/" + std::string(id) + "/plrcnf.txt");
            game_.require(config);
            rider_->addItem(QString::fromLatin1(id.data()), QString::fromStdString(config));
        }
        goofy_->setChecked(QSettings("boarderzone-native", "viewer")
                               .value("originalMenu/goofy", read_course_defaults(game_).goofy).toBool());
        refresh_boards();

        connect(&child_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) {
                setEnabled(true);
                failure(child_.errorString());
            }
        });
        connect(&child_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
            setEnabled(true);
            const auto output = child_.readAllStandardOutput();
            const auto errors = QString::fromUtf8(child_.readAllStandardError()).trimmed();
            if (code || status != QProcess::NormalExit) {
                if (pending_ == current_) load(current_);
                failure(errors.isEmpty() ? QString("Championship process failed (exit %1).").arg(code) : errors);
                return;
            }
            const auto discipline = static_cast<Discipline>(discipline_->currentIndex());
            ClubEventResult result;
            try {
                result = finish_club_event(this, discipline, json::parse(output.begin(), output.end()));
            } catch (const json::exception& error) {
                failure(QString("Cannot read event report: %1").arg(QString::fromUtf8(error.what())));
            }
            const auto& [message, next_action] = result;
            if (!load(pending_)) return;
            result_->setText(message);
            if (next_action == "ID_IN_GAME_QUALIFICATION_RACE" || next_action == "ID_IN_GAME_SKIP_QUALIFICATION")
                run("race");
            else if (next_action == "ID_IN_GAME_NEXT_EXHIBITION")
                race_->setFocus();
            else if (next_action == "ID_IN_GAME_NEXT_RACE")
                qualifier_->setFocus();
            else if (next_action == "ID_QUIT_CHAMPIONSHIP" || next_action == "ID_QUIT_OEE")
                accept();
        });
    }

private:
    QPushButton* button(QHBoxLayout* row, const QString& label, auto action) {
        auto* control = new QPushButton(label);
        row->addWidget(control);
        connect(control, &QPushButton::clicked, this, action);
        return control;
    }

    void reject() override {
        if (child_.state() == QProcess::NotRunning) QDialog::reject();
    }

    void failure(const QString& message) {
        show_club_warning(this, message);
    }

    void refresh_boards() {
        const auto selected = board_->currentData();
        const auto available = menu_unlocks(game_, root_);
        board_->clear();
        for (const auto& [id, unlocked] : available.boards) {
            if (unlocked) board_->addItem(title(QString::fromStdString(id)),
                QString::fromStdString("data/boards/" + resource_key(id) + "/boardcnf.txt"));
        }
        if (const int index = board_->findData(selected); index >= 0) board_->setCurrentIndex(index);
    }

    void resume_folder() {
        const auto folder = QFileDialog::getExistingDirectory(this, "Open championship folder", display_path(home_),
            QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
        if (!folder.isEmpty()) load(local_path(folder));
    }

    void browse() {
        QDialog dialog(this);
        dialog.setWindowTitle("Championship and Exhibition profiles");
        dialog.resize(500, 340);
        auto* layout = new QVBoxLayout(&dialog);
        auto* profiles = new QListWidget;
        profiles->setAccessibleName("Previously opened profiles");
        layout->addWidget(profiles, 1);
        auto* progress = new QLabel;
        progress->setTextFormat(Qt::PlainText);
        progress->setWordWrap(true);
        layout->addWidget(progress);
        auto* path = new QLineEdit;
        path->setAccessibleName("Selected championship folder");
        path->setReadOnly(true);
        layout->addWidget(path);

        const auto paths = profiles_.folders();
        int skipped = 0;
        for (const auto& entry : paths) {
            try {
                const auto directory = local_path(entry);
                const auto profile = profiles_.read(directory);
                auto* item = new QListWidgetItem(QString::fromStdString(profile.career.human.name)
                                                  + "  —  " + display_path(directory.filename()), profiles);
                item->setData(Qt::UserRole, entry);
                item->setData(Qt::UserRole + 1, profile_progress(profile));
            } catch (const std::exception&) {
                ++skipped;
            }
        }
        if (skipped) layout->addWidget(new QLabel(QString("Unavailable or invalid profiles: %1").arg(skipped)));
        connect(profiles, &QListWidget::currentItemChanged, &dialog, [=](QListWidgetItem* item) {
            if (!item) return;
            path->setText(item->data(Qt::UserRole).toString());
            progress->setText(item->data(Qt::UserRole + 1).toString());
        });
        auto* actions = new QHBoxLayout;
        layout->addLayout(actions);
        auto* open = button(actions, "&Open", [&dialog] { dialog.accept(); });
        auto* folder = button(actions, "&Resume folder…", [&dialog] { dialog.done(2); });
        actions->addStretch();
        button(actions, "Cancel", [&dialog] { dialog.reject(); });
        if (profiles->count()) {
            profiles->setCurrentRow(0);
            profiles->setFocus();
            open->setDefault(true);
            connect(profiles, &QListWidget::itemDoubleClicked, &dialog, &QDialog::accept);
        } else {
            profiles->hide();
            path->hide();
            progress->setText("No profiles for this installation yet. Resume a folder, start a new player or import a save.");
            open->setEnabled(false);
            folder->setFocus();
        }
        const int choice = dialog.exec();
        if (choice == QDialog::Accepted) load(local_path(path->text()));
        else if (choice == 2) resume_folder();
    }

    static void check_name(const QString& player) {
        if (player.isEmpty() || player.startsWith("--"))
            throw std::runtime_error("Enter a player name that does not start with --.");
        for (const auto c : player) {
            if (!c.isPrint() || c.unicode() > 255 || c == '"')
                throw std::runtime_error("Use printable Latin-1 characters without double quotes.");
        }
    }

    fs::path new_folder(const QString& initial, const QString& caption = "Name a NEW championship folder") {
        const auto chosen = QFileDialog::getSaveFileName(this, caption, initial, {}, nullptr,
            QFileDialog::DontConfirmOverwrite | QFileDialog::DontResolveSymlinks);
        if (chosen.isEmpty()) return {};
        const auto directory = championship_profile_path(root_, local_path(chosen));
        if (fs::exists(fs::symlink_status(directory)))
            throw std::runtime_error("Choose a folder name that does not exist yet.");
        return directory;
    }

    void copy_profile() {
        QString player;
        {
            QInputDialog dialog(this);
            dialog.setWindowTitle("Copy championship and Exhibition progress");
            dialog.setLabelText("Player name for the new profile:");
            dialog.setInputMode(QInputDialog::TextInput);
            if (auto* name = dialog.findChild<QLineEdit*>())
                name->setProperty(controller_name_property, true);
            if (dialog.exec() != QDialog::Accepted) return;
            player = dialog.textValue().trimmed();
        }
        try {
            check_name(player);
            const auto directory = new_folder(display_path(current_.parent_path()) + '/');
            if (directory.empty()) return;
            copy_championship(root_, current_, state_.at("revision").get<unsigned>(), directory, player.toStdString());
            load(directory);
        } catch (const std::exception& error) {
            failure(QString::fromUtf8(error.what()));
        }
    }

    void export_profile() {
        try {
            const auto directory = new_folder(display_path(current_.parent_path()) + '/',
                                              "Name a NEW Windows save export folder");
            if (directory.empty()) return;
            export_championship(game_, root_, current_, directory, menu_promotions(root_),
                                state_.at("revision").get<unsigned>());
            QMessageBox::information(this, "Windows save exported",
                "Saved_Data contains your player in slot 0,\n"
                "opponents and unlocks. Keep it separate from\n"
                "your original saves; this is not a merge.\n\n"
                "Windows rounds opponent ratings to six significant digits.\n"
                "Windows saves do not keep the starting grid,\n"
                "race lighting, random sequence or native save history.\n"
                "Use Resume folder to continue your native game.");
        } catch (const std::exception& error) {
            failure(QString::fromUtf8(error.what()));
        }
    }

    void create(bool import_save) {
        try {
            QString source;
            const auto player = name_->text().trimmed();
            if (import_save) {
                source = QFileDialog::getOpenFileName(this, "Import a copy of a saved player", display_path(root_),
                                                      "Saved players (*.sav *.SAV)");
                if (source.isEmpty()) return;
            } else check_name(player);
            std::error_code error;
            fs::create_directories(championship_profile_path(root_, home_), error);
            const auto directory = new_folder(error ? QString{} : display_path(home_) + '/');
            if (directory.empty()) return;
            if (import_save) start(directory, {"--import-career", display_path(directory), source});
            else start(directory, {"--new-career", display_path(directory), player, "--rider",
                                   rider_->currentData().toString(), board_->currentData().toString()});
        } catch (const std::exception& error) {
            failure(QString::fromUtf8(error.what()));
        }
    }

    QString exhibition() const { return discipline_->currentData().toString(); }

    void enable_events(bool qualified) {
        const bool loaded = !current_.empty();
        const bool downhill = exhibition().isEmpty();
        copy_->setEnabled(loaded);
        export_->setEnabled(loaded);
        discipline_->setEnabled(loaded);
        equipment_->setEnabled(loaded && !qualified);
        equip_->setEnabled(loaded && !qualified && equipment_->count());
        practice_->setEnabled(loaded && (downhill || !qualified));
        qualifier_->setVisible(downhill);
        qualify_->setVisible(downhill);
        qualifier_->setEnabled(loaded && !qualified);
        qualify_->setEnabled(loaded && !qualified);
        race_->setText(downhill ? "Race" : "Compete");
        race_->setEnabled(loaded && (downhill ? qualified : !qualified));
    }

    void show_discipline() {
        const auto key = exhibition();
        const bool downhill = key.isEmpty();
        const bool ready = state_.contains("qualifier");
        const auto& series = downhill ? state_ : state_.at("exhibitions").at(key.toStdString());
        const auto course = QString::fromStdString(series.at("course").get<std::string>());
        const auto field = [&](const char* name) { return QString::fromStdString(state_.at(name).get<std::string>()); };
        QString stage;
        if (downhill) {
            stage = ready ? "Starting grid (" + field("qualifier") + ")  •  " + title(field("lighting"))
                          : "Qualify or skip to set the grid";
            if (state_.contains("defaulted_file"))
                stage += "\nUsed default opponent settings. Missing: " + field("defaulted_file");
        } else {
            stage = QString("Event %1 of 3  •  Club standings").arg(series.at("completed").get<int>() + 1);
            if (ready) stage += "\nFinish your qualified downhill race before entering an Exhibition.";
        }
        summary_->setText(QString("%1  •  %2 / %3  •  Club %4  •  %5 points\n%6 — %7  •  %8")
            .arg(field("name"), field("character"), field("board"), QString::number(series.at("club").get<int>()),
                 QString::number(series.at("points").get<int>()), title(course.section('/', 2, 2)),
                 downhill ? title(course.section('/', 4, 4)) : key == "air" ? "Big air" : "Halfpipe", stage));
        grid_->clear();
        for (const auto& row : series.at(downhill ? "grid" : "standings")) {
            QString line;
            if (!downhill || ready) line = QString("%1.  ").arg(grid_->count() + 1);
            line += QString::fromStdString(row.at("name").get<std::string>());
            if (row.at("human").get<bool>()) line += "  (you)";
            line += QString("    %1 pts").arg(row.at("points").get<int>());
            if (row.contains("seconds")) line += QString("    %1 s").arg(row.at("seconds").get<double>(), 0, 'f', 2);
            if (row.contains("score")) line += QString("    Score: %1").arg(row.at("score").get<double>());
            grid_->addItem(line);
            if (row.at("human").get<bool>()) grid_->setCurrentRow(grid_->count() - 1);
        }
        result_->clear();
        enable_events(ready);
    }

    bool load(const fs::path& directory) {
        try {
            auto profile = profiles_.read(directory);
            profile.recover_unlocks(game_);
            menu_promotions(root_).apply(*profile.unlocks);
            if (directory == current_ && profile.career.human.standings[0].club > state_.at("club").get<int>())
                refresh_boards();
            state_ = profile.summary();
            equipment_->clear();
            for (const auto& [id, enabled] : profile.unlocks->boards)
                if (enabled) equipment_->addItem(QString::fromStdString(id), QString::fromStdString(id));
            equipment_->setCurrentIndex(equipment_->findData(QString::fromStdString(profile.career.human.board)));
            current_ = directory;
            folder_->setText(display_path(directory));
            show_discipline();
            if (!profiles_.remember(directory))
                failure("Profile opened, but its location could not be saved. Use Resume folder to reopen it.");
            return true;
        } catch (const std::exception& error) {
            if (directory == current_) {
                current_.clear();
                folder_->clear();
                summary_->setText("Reopen a championship folder to continue.");
                grid_->clear();
                result_->clear();
                enable_events(false);
            }
            failure(QString::fromUtf8(error.what()));
            return false;
        }
    }

    void run(const QString& action) {
        start(current_, club_event_arguments(current_, action, goofy_->isChecked(), screen()));
    }

    void start(const fs::path& directory, const QStringList& options) {
        pending_ = directory;
        setEnabled(false);
        child_.start(QCoreApplication::applicationFilePath(), QStringList{"--game-dir", display_path(root_)} + options);
    }

    const fs::path root_, home_ = default_installation().parent_path() / "championships";
    const Installation game_;
    LauncherTool tool_{this};
    const PlayerProfiles profiles_{game_, root_};
    fs::path current_, pending_;
    QProcess child_;
    json state_;
    QComboBox* discipline_ = new QComboBox;
    QComboBox* equipment_ = new QComboBox;
    QCheckBox* goofy_ = new QCheckBox("Goofy");
    QPushButton* equip_ = nullptr;
    QLineEdit* name_ = new QLineEdit;
    QComboBox* rider_ = new QComboBox;
    QComboBox* board_ = new QComboBox;
    QComboBox* qualifier_ = new QComboBox;
    QPushButton* copy_ = nullptr;
    QPushButton* export_ = nullptr;
    QLineEdit* folder_ = new QLineEdit;
    QLabel* summary_ = new QLabel("Start a new championship, import a saved player or resume a championship folder.");
    QLabel* result_ = new QLabel;
    QListWidget* grid_ = new QListWidget;
    QPushButton* practice_;
    QPushButton* qualify_;
    QPushButton* race_;
};
} // namespace

void show_championship_menu(QWidget* parent, const fs::path& game_root) {
    ChampionshipMenu(parent, game_root).exec();
}
} // namespace boarder
