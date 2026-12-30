#include "replay_hud.hpp"
#include "judged_event.hpp"
#include "hud_tricks.hpp"
#include "legacy_text.hpp"
#include "live_ride.hpp"
#include "race_field.hpp"
#include "record_book.hpp"
#include "font_data.hpp"
#include "menu_results.hpp"
#include "replay_readout.hpp"
#include "replay_marks.hpp"
#include "world_config.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <ctime>
#include <format>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace boarder {
namespace {
constexpr glm::vec4 hud_ink(1, 1, 1, .8f);

HudLayout read_layout(const Installation& game, const Settings& font, HudPrompts* prompts = nullptr) {
    if (prompts) {
        const auto classes = read_settings(game.require("data/general/object_classes.txt"));
        *prompts = read_hud_prompts(block(classes, "player"), font);
    }
    const auto file = game.files().find("data/general/hud_config.txt");
    return {file == game.files().end() ? Settings{} : read_settings(file->second), font};
}

constexpr std::string_view splits[] = {"Split 1", "Split 2"};
constexpr std::string_view finished = "FINISH", missed = "MISSED CHECKPOINT", pause_text = "PAUSED";
constexpr std::string_view not_completed = "not completed";
constexpr std::string_view controls = "Enter: Replay   R: Restart   Esc: Menu";

bool printable(unsigned char code) {
    return (code >= 32 && code <= 126) || code >= 160;
}

char name_glyph(unsigned char code) {
    if (printable(code)) return static_cast<char>(code);
    std::cerr << "Replay HUD: unsupported name character replaced with '?'\n";
    return '?';
}

std::string hud_text(std::string_view text) {
    std::string result;
    while (!text.empty()) result += name_glyph(take_latin1_byte(text));
    return result;
}

std::string today() {
    // A read-only Time Attack has no published TimeRow to supply its date.
    const auto now = std::time(nullptr);
    std::tm local{};
    if (!localtime_r(&now, &local)) throw std::runtime_error("Cannot determine local score date");
    return std::format("{}/{}/{}", 1900 + local.tm_year, local.tm_mon + 1, local.tm_mday);
}

std::string display_name(const Trajectory& recording) {
    if (recording.markers.size() != 3) return "File time";
    if (recording.rider.empty()) return "Replay";
    // Replay names are already single-byte text, not UTF-8.
    auto name = recording.rider.substr(0, 24);
    for (char& c : name) c = name_glyph(c);
    return name;
}

} // namespace

struct ReplayHud::Canvas : HudViewport {
    render::IRenderer& renderer;

    Canvas(render::IRenderer& target, int width, int height, float scale, float min_height)
        : HudViewport(width, height, scale, min_height), renderer(target) {}

    void sprite(render::TextureHandle texture, glm::vec2 origin, glm::vec2 size, glm::vec4 tint = glm::vec4(1),
                glm::vec2 uv_min = {0, 0}, glm::vec2 uv_max = {1, 1}) const {
        const auto start = pixel(origin);
        const auto end = pixel(origin + size);
        if (end.x > start.x && end.y > start.y)
            renderer.sprite({.texture = texture, .pos = start, .size = end - start,
                             .uvMin = uv_min, .uvMax = uv_max, .color = tint});
    }

};

ReplayHud::ReplayHud(const CourseSource& source, std::string_view player_name, const RaceField* field,
                     const RecordBook* records, HudTimeMode clock_mode, const JudgedEvent* judged)
    : ReplayHud(source, player_name, field, records, clock_mode, judged,
                read_settings(source.game.require("data/fonts/frnk/frnk.dat"))) {}

ReplayHud::ReplayHud(const CourseSource& source, std::string_view player_name, const RaceField* field,
                     const RecordBook* records, HudTimeMode clock_mode, const JudgedEvent* judged,
                     const Settings& font)
    : left_name_(hud_text(player_name)), layout_(read_layout(source.game, font, &prompts_)),
      mode_(clock_mode), field_(field), records_(records),
      map_(std::in_place, source), meters_(std::in_place, source) {
    auto strings = menu_strings(source.game);
    // Main_Menu counts its std::ends byte. FRNK draws it with the fallback
    // texture, but it advances by the missing glyph's width, not the width of '!'.
    const auto localized_line = [&](const char* id) { return strings.at(std::string("TEXT_ID_") + id) + '\0'; };
    instructions_ = localized_line("REPLAY_INSTRUCTIONS");
    const auto mode = course_mode(source.config);
    tracks_tricks_ = mode == CourseMode::Practice || mode == CourseMode::Halfpipe || mode == CourseMode::BigAir;
    if (records_ || judged) {
        const auto page = menu_selection_page(source.game, strings, "ID_IN_GAME_RESULTS");
        const auto& table = page.controls.at(0);
        table_origin_ = table.position;
        visible_rows_ = table.max_visible;
        if (judged && mode_ == HudTimeMode::first_checkpoint) {
            // B/E 422623 -> 4275f4: the time qualifier uses the ordinary table.
            headings_ = {strings.at("TEXT_ID_POS"), strings.at("TEXT_ID_NAME"), strings.at("TEXT_ID_TIME")};
            columns_ = 3;
        } else if (judged) {
            tricks_ = true;
            // Exhibition's judged formatter only builds the table (US 459f40 / EU 459e10).
            // The personal-score caption belongs to the Arcade record formatter.
            for (const auto* id : {"TEXT_ID_NAME", "TEXT_ID_AMP", "TEXT_ID_NON_ROT",
                                   "TEXT_ID_ROT", "TEXT_ID_TECH_MERITS", "TEXT_ID_TOTAL"}) {
                // EU 45a2cd passes the counted caption to the table, not its C string.
                auto label = strings.extract(id);
                if (!label.empty() && !label.mapped().empty()) label.mapped() += '\0';
                judge_labels_.insert(std::move(label));
            }
        } else if (field_) {
            // Arcade lists just place, rider and time, without column headings.
            columns_ = 3;
            for (std::size_t i = 0; i < field_->size(); ++i) race_names_[i] = hud_text(field_->player(i).name);
        } else {
            tricks_ = mode == CourseMode::Halfpipe || mode == CourseMode::BigAir;
            caption_ = localized_line(tricks_ ? "YOUR_SCORE_WAS" : "YOUR_TIME_WAS");
            record_ = localized_line("WHICH_IS_A_RECORD");
            auto column = [&](const char* id) { headings_[columns_++] = localized_line(id); };
            column("POS");
            column("NAME");
            if (tricks_) {
                column("AMP");
                if (mode == CourseMode::Halfpipe) {
                    column("NON_ROT");
                    column("ROT");
                }
                column("TECH_MERITS");
                column("TOTAL");
            } else {
                column("TIME");
                column("DATE");
                column("DAYTIME");
                light_ = source.weather;
                if (!light_.empty() && light_[0] >= 'a' && light_[0] <= 'z') light_[0] -= 'a' - 'A';
            }
        }
    }
    clear_results();
    load(source, font, judged);
}

ReplayHud::ReplayHud(const CourseSource& source, const Trajectory& primary, const Trajectory* comparison)
    : ReplayHud(source, primary, comparison, read_settings(source.game.require("data/fonts/frnk/frnk.dat"))) {}

ReplayHud::ReplayHud(const CourseSource& source, const Trajectory& primary, const Trajectory* comparison,
                     const Settings& font)
    : primary_(&primary), comparison_(comparison), left_name_(display_name(primary)),
      right_name_(comparison ? display_name(*comparison) : ""), layout_(read_layout(source.game, font)) {
    load(source, font);
}

void ReplayHud::load(const CourseSource& source, const Settings& font, const JudgedEvent* judged) {
    if (layout_.backgrounds) {
        left_bar_ = source.textures.texture(layout_.left.texture);
        right_bar_ = source.textures.texture(layout_.right.texture);
    }
    const FrnkFont metrics(source.game, font);
    auto include = [&](std::string_view chars) {
        for (unsigned char code : chars) {
            if (code != 0 && !printable(code)) throw std::runtime_error("Unsupported HUD prompt character");
            auto& glyph = glyphs_[code];
            if (glyph.texture) continue;
            const auto key = metrics.texture(source.game, code);
            const auto& image = source.textures.image(key);
            if (image.width() > 128 || image.height() > 128) throw std::runtime_error("Oversized HUD glyph: " + key);
            glyph = {source.textures.texture(key), metrics.outer_bounds(code)};
        }
    };
    include("0123456789:km/h");
    include(left_name_);
    include(right_name_);
    if (!primary_) {
        include(prompts_.ready.text);
        include(prompts_.go.text);
        for (auto title : splits) include(title);
        include(finished);
        include(missed);
        include(pause_text);
        include(controls);
        for (const auto& name : race_names_) include(name);
        include("GhostsFinish+-stndrdthScore.Waiting for ridersSyncing results");
        include("Results DNF >,");
        if (tracks_tricks_) include("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz !");
        include(instructions_);
        include(caption_);
        include(record_);
        include(light_);
        for (const auto& header : headings_) include(header);
        if (judged) {
            if (mode_ == HudTimeMode::first_checkpoint) include(not_completed);
            for (const auto& label : judge_labels_) include(label.second);
            const auto grid = judged->qualifying ? Discipline::Downhill : judged->discipline;
            for (const auto id : race_grid(judged->session.career, grid))
                include(hud_text(judged->session.player(id).name));
        }
        if (records_ && !field_) {
            for (const auto& row : records_->times()) {
                include(hud_text(row.rider));
                include(hud_text(row.date));
                include(hud_text(row.light));
            }
            for (const auto& row : records_->scores()) include(hud_text(row.rider));
        }
    }
}

float ReplayHud::text_width(std::string_view text) const {
    float width = 0;
    for (unsigned char code : text) width += glyphs_[code].bounds.width();
    return width;
}

void ReplayHud::label(const Canvas& canvas, std::string_view text, float x, float y,
                      Align align, float available, float scale, glm::vec4 tint, HudSpacing spacing) const {
    if (text.empty()) return;
    const bool fixed = spacing != HudSpacing::proportional;
    const float pitch = fixed ? layout_.fixed_pitch(spacing, scale) : 0;
    float width = pitch * text.size();
    if (!fixed) {
        const float advance = text_width(text);
        if (advance > 0 && double(advance) * scale > available) scale = available / advance;
        width = advance * scale;
    }
    if (align == Align::right) x -= width;
    if (align == Align::center) x -= width / 2;
    for (unsigned char code : text) {
        const auto& glyph = glyphs_[code];
        const float offset = layout_.glyph_offset(glyph.bounds, spacing, scale);
        canvas.sprite(glyph.texture, {x + offset, y}, layout_.cell * scale, tint);
        x += fixed ? pitch : glyph.bounds.width() * scale;
    }
}

void ReplayHud::plate(const Canvas& canvas, float anchor_y, bool right, float width, glm::vec4 tint) const {
    if (!layout_.backgrounds) return;
    const auto& bar = right ? layout_.right : layout_.left;
    if (!width) width = layout_.bar_size.x;
    canvas.sprite(right ? right_bar_ : left_bar_, {right ? canvas.x - width : 0, layout_.bar_top(anchor_y)},
                  {width, layout_.bar_size.y}, tint, bar.uv1, bar.uv2);
}

void ReplayHud::readout(const Canvas& canvas, std::string_view name, std::string_view value, bool right) const {
    const auto align = right ? Align::right : Align::left;
    const auto title = right ? layout_.record_name : layout_.player_name;
    const auto time = right ? layout_.target : layout_.current;
    const float offset = right ? canvas.x - 1024 : 0;
    plate(canvas, time.y, right);
    label(canvas, name, offset + title.x, title.y - layout_.baseline, align, 166, 1, hud_ink);
    label(canvas, value, offset + time.x, time.y - layout_.baseline, align, 166, 1, hud_ink, HudSpacing::clock);
}

void ReplayHud::ghost_clock(const Canvas& canvas, std::string_view name, unsigned ticks, std::string_view sign) const {
    plate(canvas, 231, true);
    label(canvas, name, canvas.x - 36, 153, Align::right, 166, 1, hud_ink);
    char buffer[64];
    const auto end = std::format_to(buffer, "{}{:02}:{:02}:{:02}", sign, ticks / 6000, ticks / 100 % 60, ticks % 100);
    label(canvas, {buffer, end}, canvas.x - 26, 185, Align::right, 166, 1, hud_ink, HudSpacing::clock);
}

void ReplayHud::speed(const Canvas& canvas, double kmh) const {
    plate(canvas, layout_.speed.y, false);
    char buffer[64];
    const auto end = std::format_to(buffer, "{:03.0f}km/h", std::floor(kmh));
    label(canvas, {buffer, end}, layout_.speed.x, layout_.speed.y - layout_.baseline,
          Align::left, 166, 1, hud_ink, HudSpacing::speed);
}

void ReplayHud::draw(render::IRenderer& renderer, int width, int height, float scale, double sample) const {
    const Canvas canvas(renderer, width, height, scale, 300);
    renderer.setCanvas({width, height}, {0, 0, width, height});
    const auto draw_clock = [&](const Trajectory& recording, std::string_view rider, bool right) {
        const auto info = replay_readout(recording, sample);
        const auto time = info.displayed_centiseconds();
        char buffer[64];
        const auto end = std::format_to(buffer, "{:02}:{:02}:{:02}", time / 6000, time / 100 % 60, time % 100);
        readout(canvas, rider, {buffer, end}, right);
        if (!right && info.speed_kmh) speed(canvas, *info.speed_kmh);
    };
    draw_clock(*primary_, left_name_, false);
    if (comparison_ && sample < comparison_->points.size()) draw_clock(*comparison_, right_name_, true);
}

void ReplayHud::clear_results() {
    last_clock_.reset();
    results_.clear();
    results_scroll_ = {};
    replay_score_.clear();
    // B 425613–4256cc: the live comparison stays on the launch record
    // through runout. A restart reads the newly published book.
    if (records_ && (mode_ == HudTimeMode::tricks || mode_ == HudTimeMode::timed_tricks)) {
        const auto record = hud_score(records_->scores());
        right_name_ = hud_text(record.rider);
        score_clock_ = hud_score(record.value);
    } else if (records_ && !records_->times().empty()) {
        const auto& record = records_->times().front();
        target_ = record.times;
        right_name_ = hud_text(record.rider);
    } else {
        target_ = time_attack_target({});
        if (records_) right_name_ = "housemarque"; // B 460fa5
    }
}

void ReplayHud::widen_results(const Row& row) {
    for (std::size_t j = 0; j < columns_; ++j)
        column_widths_[j] = std::max(column_widths_[j], text_width(row[j]));
}

void ReplayHud::capture_judged(const JudgedEvent& event) {
    if (mode_ == HudTimeMode::first_checkpoint) {
        // US 459590 / EU 459460 keep the supplied order. The displayed
        // clock is the posted finish (+18), not the split used to sort.
        results_.clear();
        results_.reserve(event.rows.size());
        for (std::size_t j = 0; j < columns_; ++j) column_widths_[j] = text_width(headings_[j]) + 32;
        for (const auto& result : event.rows) {
            if (result.at("human").get<bool>()) human_row_ = results_.size();
            results_.push_back({std::to_string(result.at("place").get<unsigned>()),
                                hud_text(result.at("name").get_ref<const std::string&>()),
                                result.at("finished").get<bool>()
                                    ? standings_clock(result.at("finish_seconds").get<float>())
                                    : std::string(not_completed)});
            widen_results(results_.back());
        }
        return;
    }
    // Both hosts dispatch 422600 and 4395a0 to the name-first event formatter.
    EventStandings standings(judge_labels_, event.discipline, event.rows);
    auto& headings = standings.rows.front();
    columns_ = headings.size();
    std::ranges::move(headings, headings_.begin());
    for (std::size_t j = 0; j < columns_; ++j) column_widths_[j] = text_width(headings_[j]) + 32;

    human_row_ = standings.human_row - 1; // The formatter includes the headings in its index.
    replay_score_ = hud_score(event.rows.at(human_row_).at("score").get<float>());
    first_place_ = false;
    results_.clear();
    results_.reserve(standings.rows.size() - 1);
    for (auto& cells : std::span(standings.rows).subspan(1)) {
        auto& row = results_.emplace_back();
        std::ranges::move(cells, row.begin()); // EventStandings already supplies Latin-1.
        for (char& c : row[0]) c = name_glyph(c);
        widen_results(row);
    }
}

void ReplayHud::capture_results(const LiveFrame& frame, unsigned place, bool published) {
    if (!results_.empty() || !judge_labels_.empty() || mode_ == HudTimeMode::first_checkpoint) return;
    if (field_) {
        column_widths_.fill(0);
        results_.reserve(field_->size());
        for (const auto& row : field_->results()) {
            if (row.lane == field_->human_lane()) human_row_ = results_.size();
            results_.push_back({std::to_string(results_.size() + 1), race_names_[row.lane],
                                row.eligible ? standings_clock(row.times[2]) : "DNF"});
            widen_results(results_.back());
        }
        return;
    }
    if (!records_ || (tricks_ ? !frame.score : !place)) return;
    const auto times = records_->times();
    const auto scores = records_->scores();
    float trick_total = 0;
    if (tricks_) {
        trick_total = published ? scores[place - 1].total() : TrickRow{{}, {}, {}, frame.score->components}.total();
        if (!published) place = unsigned(trick_score_place(scores, trick_total));
        // B 426674–4266b2, 426edf: the host refreshes the first score
        // when entering replay, not during the preceding finish runout.
        if (place == 1) replay_score_ = hud_score(trick_total);
    }

    // The caller has either already inserted the finish, or is inspecting
    // a read-only book. Insert a display row only in the latter case.
    const auto top = record_top((tricks_ ? scores.size() : times.size()) + !published, place);
    human_row_ = top.selected;
    first_place_ = place == 1;
    results_.reserve(top.count);
    // Main_Menu 10011647 takes the height of the first row's outer
    // bounds, not its bottom coordinate. FRNK starts below the cell top.
    float top_y = std::numeric_limits<float>::max(), bottom_y = 0;
    for (std::size_t j = 0; j < columns_; ++j) {
        column_widths_[j] = text_width(headings_[j]);
        for (unsigned char code : headings_[j]) {
            const auto& bounds = glyphs_[code].bounds;
            top_y = std::min(top_y, bounds.top);
            bottom_y = std::max(bottom_y, bounds.bottom);
        }
    }
    for (std::size_t i = 0; i < top.count; ++i) {
        auto& row = results_.emplace_back();
        row[0] = std::to_string(i + 1);
        const auto index = i - (!published && i + 1 > place);
        const bool insert = !published && i + 1 == place;
        if (tricks_) {
            row[1] = insert ? left_name_ : hud_text(scores[index].rider);
            const auto& parts = insert ? frame.score->components : scores[index].components;
            row[2] = standings_points(parts[0]);
            if (columns_ == 7) {
                row[3] = standings_points(parts[1]);
                row[4] = standings_points(parts[2]);
            }
            row[columns_ - 2] = standings_points(parts[3]);
            row[columns_ - 1] = standings_points(insert ? trick_total : scores[index].total());
        } else if (insert) {
            row[1] = left_name_;
            // B 45c819–45c890 formats the stored score, even when the
            // extra float store puts it just below a hundredth.
            row[2] = standings_clock(time_attack_seconds(frame.elapsed));
            row[3] = today();
            row[4] = light_;
        } else {
            const auto& time = times[index];
            row[1] = hud_text(time.rider);
            row[2] = standings_clock(time.times[2]);
            row[3] = hud_text(time.date);
            row[4] = hud_text(time.light);
        }
        widen_results(row);
    }
    results_scroll_ = ReplayResultsScroll(results_.size() + 1, visible_rows_, bottom_y - top_y);
}

void ReplayHud::draw_replay(const Canvas& canvas, ReplayClock replay, bool show_table, bool captions,
                            bool menu_open) const {
    if (replay.blink())
        label(canvas, "R", layout_.status.x, layout_.status.y - layout_.baseline * 1.75f,
              Align::left, 80, 1.75f, {1, 1, 0, 1});
    char buffer[64];
    std::string_view value = replay_score_.empty() ? score_clock_ : replay_score_;
    if (mode_ != HudTimeMode::tricks && mode_ != HudTimeMode::timed_tricks) {
        const auto time = replay.displayed_centiseconds();
        const auto end = std::format_to(buffer, "{:02}:{:02}:{:02}", time / 6000, time / 100 % 60, time % 100);
        value = {buffer, end};
    }
    readout(canvas, left_name_, value, true);

    const float left = (canvas.x - 1024) / 2;
    if (captions) {
        // G 10045c76: the command menu covers the table, not the HUD captions.
        const float scale = std::min(1.f, canvas.y / layout_.cell.y);
        // G 10045c9c centers at replay_instr_ctr. The default outer top
        // plus bottom is the baseline, not twice the raster cell height.
        const float hint_y = std::max(0.f, canvas.y - (768.f - layout_.instructions.y) - .5f * layout_.baseline * scale);
        label(canvas, instructions_, left + layout_.instructions.x, hint_y, Align::center, 768, scale, {1, 1, 1, .5f});
        if (!caption_.empty() && human_row_ < results_.size()) {
            const auto& value = results_[human_row_][tricks_ ? columns_ - 1 : 2];
            const float x = left + layout_.result.x, y = layout_.result.y - layout_.baseline;
            // The host appends the result to the counted localized bytes with
            // no separator, then draws the result as one scale-1 line.
            constexpr float unbounded = std::numeric_limits<float>::infinity();
            label(canvas, caption_, x, y, Align::left, unbounded, 1);
            label(canvas, value, x + text_width(caption_), y, Align::left, unbounded, 1);
            if (first_place_) label(canvas, record_, left + layout_.record.x, layout_.record.y - layout_.baseline,
                                    Align::left, 560, 1);
        }
    }
    if (!show_table || menu_open || results_.empty()) return;
    // Main_Menu 10012217 / 10012424: one proportional advance per column.
    const auto line = [&](const Row& row, float y, float size, glm::vec4 tint) {
        float x = left + table_origin_.x;
        for (std::size_t j = 0; j < columns_; ++j) {
            label(canvas, row[j], x, y, Align::left, column_widths_[j], size, tint);
            x += (column_widths_[j] + 30) * size;
        }
    };
    const glm::vec4 highlight(.937f, .6235f, .003f, 1); // B 45c85a / 45b3e5
    if (results_scroll_.end()) {
        // The record book scrolls as one table, including its heading at row zero.
        for (auto i = results_scroll_.first(); i < results_scroll_.end(); ++i) {
            auto tint = i == human_row_ + 1 ? highlight : glm::vec4(1);
            tint.a = results_scroll_.alpha(i);
            line(i ? results_[i - 1] : headings_, table_origin_.y + results_scroll_.y(i), 1, tint);
        }
        return;
    }
    float extent = 0;
    for (std::size_t j = 0; j < columns_; ++j) extent += column_widths_[j] + 30;
    const float size = std::min(1.f, (1024 - table_origin_.x) / (extent - 30));
    float y = table_origin_.y;
    if (!field_) {
        line(headings_, y, size, {1, 1, 1, .85f});
        y += 38;
    }
    for (std::size_t i = 0; i < results_.size(); ++i) {
        // US 4598ef / EU 4597bf compare the rider name, including namesakes.
        const bool local = mode_ == HudTimeMode::first_checkpoint ? results_[i][1] == left_name_ : i == human_row_;
        line(results_[i], y, size, local ? highlight : glm::vec4(1));
        y += 38;
    }
}

void ReplayHud::draw_live(render::IRenderer& renderer, int width, int height, float scale,
                          const LiveRide& ride, bool paused, std::span<const TrialClock> ghosts,
                          std::span<const RideMap::Rider> markers, unsigned place, std::string_view status,
                          std::optional<ReplayClock> replay, bool replay_results, bool menu_open,
                          bool replay_captions, bool runout) {
    if (replay) {
        const Canvas canvas(renderer, width, height, std::min({scale, 1.f, width * .75f / height}), 768);
        map_->draw(renderer, width, height, canvas.pixels_per_unit, 144, markers);
        renderer.setCanvas({width, height}, {0, 0, width, height});
        draw_replay(canvas, *replay, replay_results, replay_captions, menu_open);
        return;
    }
    const auto& frame = ride.frame();
    const bool terminal = frame.terminal() && !runout;
    const bool failed = frame.phase == RacePhase::missed_checkpoint;
    if (menu_open && terminal) return;
    const bool standings = !tricks_ && !results_.empty() && terminal;
    // The terminal panel has no scroll controls. Keep the submitted time in view.
    const auto rows = standings && results_scroll_.end() ? std::min(visible_rows_, results_.size()) : results_.size();
    const float spacing = rows > 9 ? 34.f : 44.f;
    const float panel_height = 140 + spacing * rows;
    const auto trick = hud_tricks(ride.trick_caption());
    const auto prompt = paused ? pause_text : terminal ? (failed ? missed : finished) : std::string_view{};
    const bool show_status = terminal || !status.empty();
    const auto notice = layout_.notice(!trick.caption.empty(), ghosts.size() > 1, !prompt.empty(), show_status);
    const float race_height = ghosts.size() > 1 ? 560.f : 384.f;
    const Canvas canvas(renderer, width, height, scale,
                        standings ? panel_height : std::max(race_height, notice.min_height()));
    if (!standings && !terminal) {
        meters_->draw(renderer, width, height, canvas.pixels_per_unit, tracks_tricks_ ? 330.f : 270.f,
                      frame.jump_load, frame.spin_load, frame.flip_load);
        const float clock_bottom = ghosts.size() > 1 ? 186 + ghosts.size() * 39 :
                                   ghosts.size() == 1 ? 228 : records_ && !tricks_ ? 144 : 224;
        map_->draw(renderer, width, height, canvas.pixels_per_unit, clock_bottom, markers);
    }
    renderer.setCanvas({width, height}, {0, 0, width, height});
    if (standings) {
        const auto middle = canvas.x / 2;
        float y = (canvas.y - panel_height) * .5f + 8;
        label(canvas, failed ? missed : "Results", middle, y, Align::center, 464, 1.65f);
        y += 66;
        const float size = rows > 9 ? 1.f : 1.25f;
        const auto first = human_row_ < results_.size() && human_row_ >= rows ? human_row_ + 1 - rows : 0;
        for (auto i = first; i < first + rows; ++i) {
            const auto& row = results_[i];
            char buffer[32];
            const std::string_view rank(buffer, std::format_to(buffer, "{}{}.", i == human_row_ ? ">" : "", row[0]));
            label(canvas, rank, middle - 225, y, Align::left, 60, size);
            label(canvas, row[1], middle - 154, y, Align::left, 202, size);
            label(canvas, row[2], middle + 225, y, Align::right, 162, size);
            y += spacing;
        }
        label(canvas, status.empty() ? controls : status, middle, y + 12, Align::center, canvas.x - 64);
        return;
    }
    if (!failed || runout) {
        auto* timing_results = &frame.results;
        std::array<float, 3> raw_results{};
        if (failed && mode_ != HudTimeMode::solo) {
            // G 10045e12 and 1004610d read the live timer again during
            // runout. A late split changes the comparison, not the result.
            std::ranges::copy(ride.timer_results(), raw_results.begin());
            timing_results = &raw_results;
        }
        const auto times = hud_times(mode_, frame.elapsed, *timing_results, frame.checkpoints, frame.crossed_finish(),
                                     target_, place, last_clock_ ? &*last_clock_ : nullptr);
        last_clock_ = times.current;
        char digits[32];
        readout(canvas, left_name_, times.current ? times.current->text(digits) : std::string_view{}, false);
        if (mode_ != HudTimeMode::solo) {
            std::string_view value;
            if (times.target) value = times.target->text(digits);
            else if (times.show_score) value = score_clock_;
            readout(canvas, times.show_record_name ? std::string_view(right_name_) : std::string_view{}, value, true);
            plate(canvas, layout_.gap.y, false);
            if (times.gap)
                label(canvas, times.gap->text(digits), layout_.gap.x, layout_.gap.y - layout_.baseline,
                      Align::left, 166, 1, hud_ink, HudSpacing::clock);
        }
        if (times.place) {
            // G 10046545–100465a7: suffix chosen solely from the last digit.
            constexpr std::string_view suffixes[] = {"th", "st", "nd", "rd"};
            const unsigned digit = times.place % 10;
            const auto end = std::format_to(digits, "{}{}", times.place, suffixes[digit < 4 ? digit : 0]);
            const std::string_view rank(digits, end);
            // Centering uses advances, but the last bitmap extends past
            // its advance. Reserve that overhang on both sides at high HUD scale.
            const float overhang = std::max(0.f, layout_.cell.x - glyphs_[rank.back()].bounds.right);
            const float available = canvas.x - 400;
            const float size = std::min(layout_.place_scale, available / (text_width(rank) + 2 * overhang));
            label(canvas, rank, canvas.x / 2 + layout_.place.x - 512, layout_.place.y - size * layout_.baseline / 2,
                  Align::center, available, size);
        } else if (times.countdown) {
            // G 100445d9: fixed left edge, not centered on the digit count.
            const auto end = std::format_to(digits, "{}", *times.countdown);
            label(canvas, {digits, end}, canvas.x / 2 - 42, 100 - layout_.baseline,
                  Align::left, canvas.x / 2 - 158, 2, times.overdue ? glm::vec4(1, 0, 0, 1) : glm::vec4(1));
        }
        if (!ghosts.empty()) {
            int split = int(frame.checkpoints);
            while (split >= 0 && frame.results[split] <= 0) --split;
            const auto title = split < 0 ? std::string_view("Ghosts") :
                               unsigned(split) == frame.checkpoints ? std::string_view("Finish") : splits[split];
            if (ghosts.size() == 1) {
                if (const auto& ghost = ghosts.front().timing) {
                    if (split < 0) ghost_clock(canvas, "Ghost", centiseconds(ghost->results[frame.checkpoints]));
                    else {
                        const auto delta = ghost->delta_centiseconds(split, frame.results[split]);
                        ghost_clock(canvas, title, std::abs(delta), delta < 0 ? "-" : "+");
                    }
                }
            } else {
                label(canvas, title, canvas.x - 22, 146, Align::right);
                float y = 183;
                for (const auto& [slot, ghost] : ghosts) {
                    if (!ghost) continue;
                    const int delta = split < 0 ? centiseconds(ghost->results[frame.checkpoints]) :
                                      ghost->delta_centiseconds(split, frame.results[split]);
                    const auto time = std::abs(delta);
                    const auto sign = split < 0 ? "" : delta < 0 ? "-" : "+";
                    char buffer[64];
                    const auto end = std::format_to(buffer, "{}  {}{:02}:{:02}:{:02}", slot, sign,
                                                    time / 6000, time / 100 % 60, time % 100);
                    plate(canvas, y + layout_.baseline, true, 225, ghost_colors.at(slot));
                    label(canvas, {buffer, end}, canvas.x - 22, y, Align::right, 191, 1);
                    y += 39;
                }
            }
        } else if (mode_ == HudTimeMode::solo) {
            for (unsigned i = 0; i < frame.checkpoints; ++i) {
                if (frame.results[i] <= 0) continue;
                const float y = 55 + 90 * i;
                plate(canvas, y + 32 + layout_.baseline, true);
                label(canvas, splits[i], canvas.x - 36, y, Align::right, 166, 1, hud_ink);
                label(canvas, HudClock::time(frame.results[i]).text(digits), canvas.x - 26, y + 32,
                      Align::right, 166, 1, hud_ink, HudSpacing::clock);
            }
        }
    }
    // G 10045526..10045530: the motion interface returns the last published
    // velocity, not launch momentum or a rider impact since the physics step.
    speed(canvas, live_speed_kmh(ride.published_velocity()));
    if (!trick.caption.empty())
        label(canvas, trick.caption, trick.x, trick.y - layout_.baseline, Align::left, canvas.x - 72, 1,
              {1, 1, 1, trick.alpha});
    if (menu_open) return;

    if (!paused && !terminal && (frame.ready || frame.go))
        prompts_.draw(ride.prompt_seconds(), frame.ready, frame.go, canvas.x, canvas.y,
                      [&](unsigned char code) { return glyphs_[code].bounds.width(); },
                      [&](unsigned char code, float x, float y, float w, float h) {
                          canvas.sprite(glyphs_[code].texture, {x, y}, {w, h}, hud_ink);
                      });
    const float y = notice.top(canvas.y);
    label(canvas, prompt, canvas.x / 2, y, Align::center, canvas.x - 64, HudNotice::title_scale);
    if (show_status)
        label(canvas, status.empty() ? controls : status, canvas.x / 2, y + HudNotice::status_offset,
              Align::center, canvas.x - 64);
}
} // namespace boarder
