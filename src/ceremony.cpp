#include "championship_menu.hpp"
#include "graphics_menu.hpp"
#include "menu_keys.hpp"
#include "menu_results.hpp"
#include <QDialog>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QScreen>
#include <algorithm>
#include <chrono>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
using Clock = std::chrono::steady_clock;
QPointF point(glm::vec2 position) { return {position.x, position.y}; }

class ClubCeremony final : public QDialog {
    const MenuPresentation options_ = menu_presentation();
    MenuSelectionPage page_;
    MenuFilms films_;
    MenuBackdrop background_;
    MenuFont font_;
    MenuSprites sprites_;
    const MenuSelectionControl& forward_;
    MenuResults results_;
    QPointF title_, subtitle_;
    float title_scale_, subtitle_scale_;
    bool pressed_ = false;
    QTimer transition_, scroll_;
    Clock::time_point opened_, animation_tick_;

    double elapsed() const {
        return std::chrono::duration<double>(Clock::now() - opened_).count();
    }

    const MenuSelectionControl& find(std::string_view id) const {
        for (const auto& control : page_.controls) if (control.id == id) return control;
        throw std::runtime_error("Missing ceremony control: " + std::string(id));
    }
    QTransform canvas() const {
        const double scale = std::min(width() / 1024., height() / 768.);
        QTransform transform;
        transform.translate((width() - 1024 * scale) / 2, (height() - 768 * scale) / 2);
        return transform.scale(scale, scale);
    }
    QRectF forward_bounds() const {
        return sprites_.at(forward_.mesh + "_focus").bounds(point(forward_.position));
    }
    bool over_forward(const QMouseEvent* event) const {
        return forward_bounds().contains(canvas().inverted().map(event->position()));
    }
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton) pressed_ = over_forward(event);
    }
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && std::exchange(pressed_, false) && over_forward(event)) accept();
    }
    void keyPressEvent(QKeyEvent* key) override {
        // The ceremony offers ID_OK, not a Back target. Don't let QDialog
        // turn Escape into a way of advancing past the standings.
        if (menu_back_key(key->key())) return;
        if (menu_accept_key(key->key())) {
            if (!key->isAutoRepeat()) accept();
            return;
        }
        switch (key->key()) {
        case Qt::Key_Up: case Qt::Key_Down:
            if (results_.scroll(key->key() == Qt::Key_Up ? -1 : 1)) {
                scroll_.stop();
                update();
            }
            return;
        default: QDialog::keyPressEvent(key);
        }
    }
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.fillRect(rect(), QColor(11, 24, 35));
        painter.setWorldTransform(canvas());
        painter.setClipRect(QRectF(0, 0, 1024, 768));
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        const auto seconds = elapsed();
        background_.draw(painter, background_.transition().pose());
        // Both series enter B 4286e0. Input is live while the template
        // moves; Button_Pressed (42e4a0) ends the loop at 428902 without
        // starting Main_Menu's separate fade-out state (1001ea50).
        font_.draw(painter, title_, page_.title, title_scale_, 820);
        font_.draw(painter, subtitle_, page_.subtitle, subtitle_scale_, 820);
        for (const auto& control : page_.controls) {
            const auto pos = point(control.position);
            if (control.kind == "Menu_Results_Shower") {
                results_.draw(painter, font_, sprites_, control, seconds, options_.reduce_motion);
            } else {
                if (!control.mesh.empty()) sprites_.at(control.mesh + (&control == &forward_ ? "_focus" : "")).draw(painter, pos);
                if (control.kind == "Text_Shower") font_.draw(painter, pos, control.label, control.scale, control.width);
            }
        }
        if (options_.highlight_focus) draw_menu_focus(painter, forward_bounds());
    }
public:
    ClubCeremony(QWidget* parent, const Installation& game, const MenuStrings& strings,
                 const nlohmann::json& round, bool exhibition, int next_club)
        : QDialog(parent), page_(menu_selection_page(game, strings,
              (exhibition ? "ID_OEE_CEREMONY_" : "ID_CHAMPIONSHIP_CEREMONY_") + std::to_string(round.at("previous_club").get<int>()))),
          background_(game, page_.background_template, films_, this,
                      block(read_settings(game.require("data/main_menu/templates/page_list.txt")), page_.background_template)),
          font_(game, {}), forward_(find("ID_OK")),
          results_(strings, font_, find("Results"), round.at("ranking")) {
        const auto previous = round.at("previous_club").get<int>();
        // B 455e40 and 456cb0 select the transfer message for each series.
        const auto prefix = next_club > previous ? "TEXT_ID_RISE_TO_" :
                            next_club < previous ? "TEXT_ID_DROP_TO_" : "TEXT_ID_STAY_IN_";
        for (auto& control : page_.controls) {
            if (!control.mesh.empty()) {
                if (!sprites_.contains(control.mesh)) load_menu_sprites(sprites_, game, control.mesh);
                if (!sprites_.contains(control.mesh)) throw std::runtime_error("Missing ceremony mesh: " + control.mesh);
            }
            if (control.id.ends_with("_YOUR_RESULT")) control.label = strings.at(prefix + std::to_string(next_club));
            if (control.kind == "Text_Shower") font_.include(control.label);
        }
        if (!sprites_.contains(forward_.mesh + "_focus")) throw std::runtime_error("Missing forward button focus");
        const auto headlines = menu_headlines(game);
        title_ = point(headlines.title_position);
        subtitle_ = point(headlines.subtitle_position);
        title_scale_ = headlines.title_scale;
        subtitle_scale_ = headlines.subtitle_scale;
        font_.include(page_.title);
        font_.include(page_.subtitle);
        setWindowTitle(QString::fromLatin1(page_.title.c_str()));
        const auto available = screen()->availableGeometry().size();
        const auto scale = std::min({options_.size_percent / 100., available.width() / 960., available.height() / 720.});
        resize(qRound(960 * scale), qRound(720 * scale));
        background_.play(!options_.reduce_motion);
        opened_ = animation_tick_ = Clock::now();
        if (!options_.reduce_motion) {
            background_.transition().start(MenuTransition::Phase::entrance);
            // Main_Menu 1003c550 uses 10 ms menu cycles, independent of
            // the trophy movie and manual scrolling of the results.
            transition_.setTimerType(Qt::PreciseTimer);
            connect(&transition_, &QTimer::timeout, this, [this] {
                auto& motion = background_.transition();
                const bool idle = motion.phase() == MenuTransition::Phase::idle;
                const auto now = Clock::now();
                if (motion.advance(std::chrono::duration<float>(now - std::exchange(animation_tick_, now)).count())) update();
                if (idle) transition_.stop();
            });
            transition_.start(10);
        }
        if (results_.scrolling() && !options_.reduce_motion) {
            connect(&scroll_, &QTimer::timeout, this, [this] { update(); });
            scroll_.start(40);
        }
    }
};
} // namespace

void show_club_ceremony(QWidget* parent, const Installation& game, const nlohmann::json& round,
                        bool exhibition, int next_club) {
    ClubCeremony(parent, game, menu_captions(game), round, exhibition, next_club).exec();
}
} // namespace boarder
