#pragma once
#include "world.hpp"
#include "trajectory.hpp"
#include "race_timing.hpp"
#include "score_table.hpp"
#include "ride_map.hpp"
#include "ride_meters.hpp"
#include "font_data.hpp"
#include "hud_layout.hpp"
#include "hud_prompts.hpp"
#include "hud_times.hpp"
#include "menu_data.hpp"
#include <optional>
#include <array>
#include <vector>

namespace boarder {
struct LiveFrame;
class LiveRide;
class RaceField;
class RecordBook;
struct JudgedEvent;
struct TrialClock {
    unsigned slot;
    std::optional<GhostTiming> timing;
};
class ReplayHud {
public:
    ReplayHud(const CourseSource& source, std::string_view player_name, const RaceField* field,
              const RecordBook* records, HudTimeMode mode, const JudgedEvent* judged = nullptr);
    void capture_results(const LiveFrame& frame, unsigned place, bool published);
    void capture_judged(const JudgedEvent& event);
    void clear_results();
    void poll_results(bool up, bool down) { results_scroll_.poll(up, down); }
    void advance_results(std::int64_t cycles) { results_scroll_.advance(cycles); }
    void draw_live(render::IRenderer& renderer, int width, int height, float scale,
                   const LiveRide& ride, bool paused, std::span<const TrialClock> ghosts,
                   std::span<const RideMap::Rider> markers, unsigned place, std::string_view status,
                   std::optional<ReplayClock> replay, bool replay_results, bool menu_open,
                   bool replay_captions, bool runout);
    ReplayHud(const CourseSource& source, const Trajectory& primary, const Trajectory* comparison);
    void draw(render::IRenderer& renderer, int width, int height, float scale, double sample) const;
private:
    struct Glyph {
        render::TextureHandle texture = 0;
        GlyphBounds bounds{};
    };
    std::array<Glyph, 256> glyphs_{};
    const Trajectory* primary_ = nullptr;
    const Trajectory* comparison_ = nullptr;
    std::string left_name_, right_name_;
    HudPrompts prompts_;
    HudLayout layout_;
    HudTimeMode mode_ = HudTimeMode::solo;
    const RaceField* field_ = nullptr;
    const RecordBook* records_ = nullptr;
    std::optional<RideMap> map_;
    std::optional<RideMeters> meters_;
    std::array<float, 3> target_{};
    std::optional<HudClock> last_clock_;
    // Pos, Name, then either Time/Date/Daytime or up to five judges' columns.
    using Row = std::array<std::string, 7>;
    Row headings_;
    MenuStrings judge_labels_;
    std::array<float, 7> column_widths_{};
    std::vector<Row> results_;
    ReplayResultsScroll results_scroll_;
    std::size_t columns_ = 0, human_row_ = 0;
    glm::vec2 table_origin_{};
    std::size_t visible_rows_ = 0;
    std::string caption_, record_, instructions_, light_, score_clock_, replay_score_;
    bool tracks_tricks_ = false, tricks_ = false, first_place_ = false;
    std::array<std::string, 6> race_names_;
    render::TextureHandle left_bar_ = 0, right_bar_ = 0;
    enum class Align { left, right, center };
    struct Canvas;
    ReplayHud(const CourseSource& source, std::string_view player_name, const RaceField* field,
              const RecordBook* records, HudTimeMode mode, const JudgedEvent* judged, const Settings& font);
    ReplayHud(const CourseSource& source, const Trajectory& primary, const Trajectory* comparison, const Settings& font);
    void load(const CourseSource& source, const Settings& font, const JudgedEvent* judged = nullptr);
    void widen_results(const Row& row);
    float text_width(std::string_view text) const;
    void label(const Canvas& canvas, std::string_view text, float x, float y,
               Align align, float available = 166, float scale = 1.25f, glm::vec4 tint = glm::vec4(1),
               HudSpacing spacing = HudSpacing::proportional) const;
    void draw_replay(const Canvas& canvas, ReplayClock replay, bool show_table, bool captions, bool menu_open) const;
    void plate(const Canvas& canvas, float anchor_y, bool right, float width = 0,
               glm::vec4 tint = glm::vec4(1)) const;
    void readout(const Canvas& canvas, std::string_view name, std::string_view value, bool right) const;
    void ghost_clock(const Canvas& canvas, std::string_view name, unsigned ticks, std::string_view sign = {}) const;
    void speed(const Canvas& canvas, double kmh) const;
};
} // namespace boarder
