#include "club_event.hpp"
#include "championship_menu.hpp"
#include "graphics_menu.hpp"
#include "menu_keys.hpp"
#include "menu_results.hpp"
#include "music_session.hpp"

#include <QDialog>
#include <QFile>
#include <QKeyEvent>
#include <QMessageBox>
#include <QMouseEvent>
#include <QScreen>
#include <algorithm>

#include <nlohmann/json.hpp>

namespace boarder {
namespace {
class ExhibitionResults final : public QDialog {
    const MenuPresentation options_ = menu_presentation();
    MenuFont font_;
    MenuSprites sprites_;
    MenuSelectionControl table_;
    MenuResults results_;
    std::string title_, summary_;
    // ID_IN_GAME_RESULTS supplies just the overlay. Use the Exhibition
    // forward control at the same anchor as ID_OEE_CEREMONY_1.
    const QPointF forward_{872, 656};

    QTransform canvas() const {
        const double scale = std::min(width() / 1024., height() / 768.);
        QTransform transform;
        transform.translate((width() - 1024 * scale) / 2, (height() - 768 * scale) / 2);
        return transform.scale(scale, scale);
    }
    const MenuSprite& button() const { return sprites_.at("forward_button_focus"); }
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton &&
            button().bounds(forward_).contains(canvas().inverted().map(event->position())))
            accept();
    }
    void keyPressEvent(QKeyEvent* event) override {
        if (menu_accept_key(event->key())) {
            if (!event->isAutoRepeat()) accept();
        } else if (event->key() == Qt::Key_Up || event->key() == Qt::Key_Down) {
            if (results_.scroll(event->key() == Qt::Key_Up ? -1 : 1)) update();
        } else QDialog::keyPressEvent(event);
    }
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.fillRect(rect(), QColor(11, 24, 35));
        painter.setWorldTransform(canvas());
        painter.setClipRect(QRectF(0, 0, 1024, 768));
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        font_.draw(painter, {60, 45}, title_, 1.5f, 904);
        results_.draw(painter, font_, sprites_, table_, 0, true);
        font_.draw(painter, {60, 690}, summary_, 1, 775);
        button().draw(painter, forward_);
        if (options_.highlight_focus) draw_menu_focus(painter, button().bounds(forward_));
    }
public:
    ExhibitionResults(QWidget* parent, const Installation& game, const MenuStrings& strings,
                      Discipline discipline, const nlohmann::json& report)
        : QDialog(parent), font_(game, {}),
          table_(menu_selection_page(game, strings, "ID_IN_GAME_RESULTS").controls.front()),
          results_(font_, table_, EventStandings(strings, discipline, report.at("results"))) {
        const auto& round = report.at("round");
        const auto field = [&](const char* key, const char* value) {
            return strings.at(key) + " " + std::to_string(round.at(value).get<int>());
        };
        title_ = strings.at("ID_OEE_RACE_SEQUENCE") + "   " +
                 strings.at(discipline == Discipline::BigAir ? "ID_OEE_STADIUM_RAMP" : "ID_OEE_HALF_PIPE") +
                 "   " + strings.at("ID_OEE_RESULTS");
        summary_ = field("TEXT_ID_CLUB", "previous_club") + "    " + field("TEXT_ID_POSITION", "place") +
                   "    " + field("TEXT_ID_POINTS", "points") + "    " + field("ID_OEE_RANKING", "standing");
        font_.include(title_);
        font_.include(summary_);
        load_menu_sprites(sprites_, game, "forward_button");
        if (!sprites_.contains("forward_button_focus")) throw std::runtime_error("Missing forward button focus");
        setWindowTitle(QString::fromLatin1(title_.c_str()));
        const auto available = screen()->availableGeometry().size();
        const auto scale = std::min({options_.size_percent / 100., available.width() / 960., available.height() / 720.});
        resize(qRound(960 * scale), qRound(720 * scale));
    }
};
} // namespace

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

ClubEventResult finish_club_event(QWidget* parent, const Installation& game, Discipline discipline,
                                  const QByteArray& output) {
    using nlohmann::json;
    ClubEventResult result;
    bool ceremony = false;
    try {
        const auto report = json::parse(output.begin(), output.end());
        if (report.contains("ride")) {
            const auto& ride = report.at("ride");
            remember_music_position(ride);
            result.next_action = QString::fromStdString(ride.value("menu_action", ""));
        }
        if (!report.contains("round")) return result;

        const auto& round = report.at("round");
        result.message = QString("Club %1  •  Finish: %2  •  Points: %3  •  Standing: %4")
            .arg(round.at("previous_club").get<int>()).arg(round.at("place").get<int>())
            .arg(round.at("points").get<int>()).arg(round.at("standing").get<int>());
        const bool exhibition = discipline != Discipline::Downhill;
        const bool big_air = discipline == Discipline::BigAir;
        ceremony = round.at("ceremony").get<bool>();
        if (exhibition) {
            if (report.contains("defaulted_file"))
                show_club_warning(parent, QString("Missing opponent settings: %1\nUsed the original default values for this event.")
                    .arg(QString::fromStdString(report.at("defaulted_file").get<std::string>())));
            for (const auto& row : report.at("results")) {
                if (!row.at("human").get<bool>()) continue;
                result.message += QString("  •  Score: %1").arg(row.at("score").get<double>(), 0, 'f', 2);
                break;
            }
            if (!ceremony) ExhibitionResults(parent, game, menu_strings(game), discipline, report).exec();
        }
        if (ceremony) {
            const auto& career = report.at("championship");
            const auto& series = exhibition ? career.at("exhibitions").at(big_air ? "air" : "pipe") : career;
            show_club_ceremony(parent, game, round, exhibition, series.at("club").get<int>());
        }
    } catch (const json::exception& error) {
        show_club_warning(parent, QString("Cannot read event report: %1").arg(QString::fromUtf8(error.what())));
    } catch (const std::exception& error) {
        show_club_warning(parent, QString(ceremony ? "Cannot show ceremony: %1" : "Cannot show results: %1")
                                      .arg(QString::fromUtf8(error.what())));
    }
    return result;
}
} // namespace boarder
