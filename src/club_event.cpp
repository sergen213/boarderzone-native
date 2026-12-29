#include "club_event.hpp"
#include "graphics_menu.hpp"
#include "music_session.hpp"

#include <QFile>
#include <QMessageBox>

#include <iostream>
#include <nlohmann/json.hpp>

namespace boarder {
QStringList club_event_arguments(const fs::path& folder, QString action, bool goofy) {
    QStringList arguments{"--career-run", QFile::decodeName(folder.c_str()), action};
    if (goofy) arguments << "--goofy";
    if (action == "race" || action.endsWith("-event")) {
        const auto records = default_installation().parent_path() / "records";
        arguments << "--record-book" << QFile::decodeName(records.c_str());
    }
    return arguments + live_graphics_arguments();
}

void show_club_warning(QWidget* parent, const QString& message) {
    QMessageBox box(QMessageBox::Warning, "Championship", message, QMessageBox::Ok, parent);
    box.setTextFormat(Qt::PlainText);
    box.exec();
}

ClubEventResult finish_club_event(QWidget* parent, Discipline discipline, const QByteArray& output) {
    using nlohmann::json;
    ClubEventResult result;
    try {
        const auto report = json::parse(output.begin(), output.end());
        if (report.contains("ride")) {
            const auto& ride = report.at("ride");
            remember_music_position(ride);
            result.next_action = QString::fromStdString(ride.value("menu_action", ""));
        }
        // Both hosts log missing judge settings (421307, 42142c, 439afc)
        // and continue without a dialog interrupting the chosen action.
        if (report.contains("defaulted_file"))
            std::cerr << "Missing opponent settings: " << report.at("defaulted_file").get<std::string>()
                      << "; using defaults\n";
        if (!report.contains("round")) return result;

        const auto& round = report.at("round");
        const int previous_club = round.at("previous_club").get<int>();
        const int standing = round.at("standing").get<int>();
        result.message = QString("Club %1  •  Finish: %2  •  Points: %3  •  Standing: %4")
            .arg(previous_club).arg(round.at("place").get<int>())
            .arg(round.at("points").get<int>()).arg(standing);
        if (discipline != Discipline::Downhill) {
            for (const auto& row : report.at("results")) {
                if (!row.at("human").get<bool>()) continue;
                result.message += QString("  •  Score: %1").arg(row.at("score").get<double>(), 0, 'f', 2);
                break;
            }
        }
    } catch (const json::exception& error) {
        show_club_warning(parent, QString("Cannot read event report: %1").arg(QString::fromUtf8(error.what())));
    } catch (const std::exception& error) {
        show_club_warning(parent, QString("Cannot show results: %1").arg(QString::fromUtf8(error.what())));
    }
    return result;
}
} // namespace boarder
