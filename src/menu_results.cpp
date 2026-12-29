#include "menu_results.hpp"
#include "championship.hpp"
#include "record_book.hpp"
#include "score_table.hpp"
#include <QString>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <stdexcept>

namespace boarder {
namespace {
constexpr float row_height = 40;
std::string latin(const std::string& text) { return QString::fromStdString(text).toLatin1().toStdString(); }

std::vector<std::string> judge_headings(const MenuStrings& strings, bool pipe, bool ranked) {
    std::vector<std::string> row;
    row.reserve(4 + 2 * pipe + ranked);
    if (ranked) row.push_back(strings.at("TEXT_ID_POS"));
    row.push_back(strings.at("TEXT_ID_NAME"));
    row.push_back(strings.at("TEXT_ID_AMP"));
    if (pipe) {
        row.push_back(strings.at("TEXT_ID_NON_ROT"));
        row.push_back(strings.at("TEXT_ID_ROT"));
    }
    row.push_back(strings.at("TEXT_ID_TECH_MERITS"));
    row.push_back(strings.at("TEXT_ID_TOTAL"));
    return row;
}

std::vector<std::string> judge_row(const std::string& name, bool pipe, const std::array<float, 4>& score,
                                   float total, std::size_t place = 0) {
    std::vector<std::string> row;
    row.reserve(4 + 2 * pipe + (place != 0));
    if (place) row.push_back(std::to_string(place));
    row.push_back(latin(name));
    row.push_back(standings_points(score[0]));
    if (pipe) {
        row.push_back(standings_points(score[1]));
        row.push_back(standings_points(score[2]));
    }
    row.push_back(standings_points(score[3]));
    row.push_back(standings_points(total));
    return row;
}
} // namespace

MenuResults::MenuResults(const Installation& game, const MenuStrings& strings, MenuFont& font,
                         const MenuSelectionControl& control, const fs::path& records, std::string_view course)
    : credits_(course.empty()) {
    if (credits_) {
        const auto& path = game.require("data/main_menu/credits.txt");
        if (fs::file_size(path) > 256 * 1024) throw std::runtime_error("Oversized credits file");
        std::ifstream text(path);
        if (!text) throw std::runtime_error("Cannot open credits file");
        for (std::string line; std::getline(text, line);) {
            if (line.ends_with('\r')) line.pop_back();
            std::ranges::replace(line, '\t', ' ');
            rows_.push_back({std::move(line)});
        }
    } else {
        const RecordBook book(game, course, records);
        const auto column = [&](const char* key) { return strings.at(std::string("TEXT_ID_") + key); };
        // B 45c1f0 and 45ae20: even a venue without scores has a header.
        if (course.contains("/tracks/")) {
            rows_.push_back({column("POS"), column("NAME"), column("TIME"), column("DATE"), column("DAYTIME")});
            for (const auto& row : book.times())
                rows_.push_back({std::to_string(rows_.size()), latin(row.rider), standings_clock(row.times[2]),
                                 latin(row.date), latin(row.light)});
        } else {
            const bool pipe = course.contains("/halfpipe/");
            rows_.push_back(judge_headings(strings, pipe, true));
            const auto scores = book.scores();
            for (const auto& row : scores.first(std::min(scores.size(), record_display_limit)))
                rows_.push_back(judge_row(row.rider, pipe, row.components, row.total(), rows_.size()));
        }
    }
    measure(font, control);
}

EventStandings::EventStandings(const MenuStrings& strings, Discipline discipline, const nlohmann::json& results) {
    const bool pipe = discipline == Discipline::Halfpipe;
    rows.reserve(results.size() + 1);
    // US 45a21e / EU 45a0ee: the event table starts at Name. The
    // separate Hall of Fame formatter starts at Pos.
    rows.push_back(judge_headings(strings, pipe, false));
    for (const auto& rider : results) {
        if (rider.at("human").get<bool>()) human_row = rows.size();
        rows.push_back(judge_row(rider.at("name").get_ref<const std::string&>(), pipe,
                                 rider.at("components").get<std::array<float, 4>>(), rider.at("score").get<float>()));
    }
}

MenuResults::MenuResults(MenuFont& font, const MenuSelectionControl& control, std::vector<Row> rows, std::size_t human_row)
    : rows_(std::move(rows)), human_row_(human_row) {
    measure(font, control);
}
MenuResults::MenuResults(const MenuStrings& strings) {
    rows_.push_back({strings.at("TEXT_ID_POS"), strings.at("TEXT_ID_NAME"), strings.at("TEXT_ID_POINTS")});
}

void MenuResults::add_club_rider(const std::string& name, int points, std::string_view player,
                                std::size_t rider_count, ClubColumns columns) {
    // Both hosts (420c3e and 439007) check the player's name first, then the
    // top before the bottom band, even when the bands overlap in a small club.
    using Tone = MenuFont::Tone;
    const bool numbered = columns == ClubColumns::numbered;
    const auto place = rows_.size() + !numbered;
    club_tones_.push_back(name == player ? Tone::club_player : place <= 3 ? Tone::club_top :
                          rider_count - place < 3 ? Tone::club_bottom : Tone::regular);
    if (numbered) rows_.push_back({std::to_string(place), latin(name), std::to_string(points)});
    else rows_.push_back({latin(name), std::to_string(points)});
}

MenuResults::MenuResults(MenuFont& font, const MenuSelectionControl& control,
                         const nlohmann::json& completed_round) {
    // The ceremony's separate Ranking banner heads a list of names and points.
    // Standings order, not an extra number column, shows the rider's place.
    const auto& ranking = completed_round.at("ranking");
    const auto place = completed_round.at("standing").get<std::size_t>();
    const auto& player = ranking.at(place - 1).at("name").get_ref<const std::string&>();
    rows_.reserve(ranking.size());
    club_tones_.reserve(ranking.size());
    for (const auto& rider : ranking)
        add_club_rider(rider.at("name").get_ref<const std::string&>(), rider.at("points").get<int>(),
                       player, ranking.size(), ClubColumns::name_and_points);
    measure(font, control);
}

MenuResults::MenuResults(const MenuStrings& strings, MenuFont& font, const MenuSelectionControl& control,
                         const Championship& profile, Discipline discipline) : MenuResults(strings) {
    const auto ranking = club_ranking(profile.career, discipline, profile.standings);
    rows_.reserve(ranking.size() + 1);
    club_tones_.reserve(ranking.size() + 1);
    club_tones_.push_back(MenuFont::Tone::regular);
    for (auto id : ranking) {
        const auto& rider = profile.player(id);
        if (&rider == &profile.career.human) human_row_ = rows_.size();
        add_club_rider(rider.name, profile.standings.points(profile.career, std::size_t(discipline), id),
                       profile.career.human.name, ranking.size(), ClubColumns::numbered);
    }
    measure(font, control);
}

void MenuResults::measure(MenuFont& font, const MenuSelectionControl& control) {
    // A page may request more rows than fit above its buttons. Manual
    // scrolling must reach the last line even with motion disabled.
    height_ = std::min(control.max_visible * row_height, 676.f - control.position.y);
    if (height_ < row_height) throw std::runtime_error("No room for a menu results row");
    if (rows_.empty()) throw std::runtime_error("Empty credits file");
    spacing_ = row_height;
    visible_ = std::size_t(height_ / spacing_);
    // Keep a full club visible above Next Race, including the last-place rider
    // in reduced motion. Don't compress below the 32-unit font plane.
    if (human_row_ && scrolling()) {
        visible_ = std::min({rows_.size(), std::size_t(control.max_visible), std::size_t(height_ / 32)});
        spacing_ = height_ / float(visible_);
    }
    widths_.resize(rows_.front().size());
    for (const auto& row : rows_) for (std::size_t i = 0; i < row.size(); ++i) {
        font.include(row[i]);
        widths_[i] = std::max(widths_[i], font.width(row[i]));
    }
}

bool MenuResults::scroll(int direction) {
    if (!scrolling()) return false;
    manual_ = true;
    offset_ = std::clamp(int(offset_) + direction, 0, int(rows_.size() - visible_));
    return true;
}

void MenuResults::draw(QPainter& painter, const MenuFont& font, const MenuSprites& sprites,
                       const MenuSelectionControl& control, double seconds, bool reduce_motion) const {
    const QPointF origin(control.position.x, control.position.y);
    const auto advance = [&](double y) { return QPointF(control.line_gap.x * y, y); };
    if (!control.mesh.empty()) sprites.at(control.mesh).draw(painter, origin);
    double first = -double(offset_) * spacing_;
    if (scrolling() && !manual_ && !reduce_motion) {
        const double travel = rows_.size() * spacing_;
        if (credits_) first = height_ - std::fmod(seconds * 30, travel + height_);
        else first = -std::clamp(std::fmod(seconds * 30, travel - height_ + 180) - 90, 0., travel - height_);
    }
    // Main_Menu 10012217: thirty units between proportional columns.
    // Fit the last column too, even for the seven-field halfpipe table.
    float extent = 0;
    for (float width : widths_) extent += width + 30;
    const float available = 1004.f - control.position.x - height_ * control.line_gap.x;
    const float scale = credits_ ? 1.f : std::min(1.f, available / std::max(1.f, extent - 30));
    painter.save();
    painter.setClipRect(QRectF(0, origin.y(), 1024, height_), Qt::IntersectClip);
    for (std::size_t i = std::size_t(std::max(0., std::floor(-first / spacing_))); i < rows_.size(); ++i) {
        const auto y = first + i * spacing_;
        if (y >= height_) break;
        auto pos = origin + advance(y);
        using Tone = MenuFont::Tone;
        const auto tone = !club_tones_.empty() ? club_tones_[i] :
                          i != 0 && i == human_row_ ? Tone::selected : Tone::regular;
        for (std::size_t j = 0; j < widths_.size(); ++j) {
            font.draw(painter, pos, rows_[i][j], scale, available, tone);
            pos.rx() += (widths_[j] + 30) * scale;
        }
    }
    painter.restore();
}
} // namespace boarder
