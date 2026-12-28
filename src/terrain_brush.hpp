#pragma once

#include "course_project.hpp"

namespace boarder {
enum class TerrainTool { raise, lower, smooth };

// Coordinates are control indices, not interpolated surface positions. The
// course must outlive the brush. One drag is one history entry.
class TerrainBrush {
public:
    explicit TerrainBrush(const CourseProject& course);
    TerrainBrush(CourseProject&&) = delete;
    const std::string& key() const { return key_; }
    const std::vector<std::string>& shared_courses() const { return shared_; }
    int columns() const { return static_cast<int>(field_.columns); }
    int rows() const { return static_cast<int>(field_.rows); }
    float spacing() const { return field_.spacing; }
    double height(int x, int z) const;

    static constexpr int max_radius = 64;
    static constexpr double max_strength = 64;
    void begin(int x, int z, TerrainTool tool, int radius, double strength);
    void drag(int x, int z);
    void end();
    bool painting() const { return radius_ != 0; }
    bool dirty() const { return edited_ != saved(); }
    bool can_undo() const { return !painting() && cursor_ != 0; }
    bool can_redo() const { return !painting() && cursor_ != history_.size(); }
    void undo();
    void redo();
    void save();
    std::string recovery_data() const;
    void restore_recovery(std::string_view data);

private:
    struct Edit { std::uint32_t index; float before, after; int distance2; };
    using Stroke = std::vector<Edit>;
    const std::string& saved() const { return published_.empty() ? original_ : published_; }
    std::uint32_t index(int x, int z) const;
    double control(std::uint32_t i, float delta) const;
    bool valid_delta(std::uint32_t i, float delta) const;
    float before(std::uint32_t i) const;
    double smoothing(int x, int z, double y) const;
    void dab(int x, int z);

    const CourseProject& course_;
    std::string key_, original_, edited_, published_;
    std::vector<std::string> shared_;
    HeightField field_{};
    std::uint64_t base_checksum_ = 0;
    TerrainTool tool_{};
    int radius_ = 0, last_x_ = 0, last_z_ = 0;
    double strength_ = 0;
    static constexpr int filter_radius = 5;
    float weights_[2 * filter_radius + 1][2 * filter_radius + 1];
    float weight_sum_ = 0;
    Stroke stroke_;
    std::vector<std::uint32_t> touched_;
    std::deque<Stroke> history_;
    std::size_t cursor_ = 0, history_samples_ = 0;
};
} // namespace boarder
