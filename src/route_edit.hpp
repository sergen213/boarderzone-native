#pragma once

#include "course_project.hpp"
#include "trajectory.hpp"

namespace boarder {
std::vector<std::string> course_routes(const CourseProject& course, const Installation& game);
// Pin the original manager's next slot before riding. Publication rechecks it
// against the current project and never replaces an existing route.
std::string next_ai_route(const CourseProject& course, const Installation& game);
void append_ai_route(const CourseProject& course, std::string_view expected_key,
                     std::span<const AiRoutePoint> points);

class RouteEdit {
public:
    RouteEdit(const CourseProject& course, std::string_view key);
    const std::string& key() const { return key_; }
    const Trajectory& path() const { return path_; }
    bool dirty() const { return changed_ != 0; }
    bool can_undo() const { return cursor_ != 0; }
    bool can_redo() const { return cursor_ < history_.size(); }
    static constexpr float coordinate_limit = 100000; // Same world range as Studio placements.
    void move(std::size_t sample, float x, float z);
    void set_control(std::size_t sample, unsigned tag, float parameter);
    std::size_t undo();
    std::size_t redo();
    void save();
    std::string recovery_data() const;
    void restore_recovery(std::string_view data);

private:
    // Disk layout. Preserve even non-finite input payloads through moves and undo.
    struct Record {
        std::uint32_t tag;
        float x, z;
        std::uint32_t parameter_bits;
    };
    static_assert(sizeof(Record) == 16);
    struct Change {
        std::size_t sample;
        Record before, after;
    };
    // Normal edits stay inline. A recovered delta is one undoable step.
    struct Step {
        Change first;
        std::vector<Change> more;
    };
    struct RecoverySample {
        std::uint32_t sample, nonfinite;
        Record value;
    };
    static_assert(sizeof(RecoverySample) == 24);
    Record record(std::size_t sample) const;
    bool differs(std::size_t sample, const Record& value) const;
    void edit(const Change& change);
    std::size_t apply(std::size_t sample, const Record& before, const Record& after);
    const CourseProject& course_;
    std::string key_, saved_;
    Trajectory path_;
    std::deque<Step> history_;
    std::vector<std::uint32_t> repair_samples_;
    std::size_t cursor_ = 0, changed_ = 0;
};
} // namespace boarder
