#pragma once

#include "course_project.hpp"
#include "surface.hpp"

namespace boarder {
// The course must outlive the brush. Coordinates and radius are in level-zero
// material samples; a drag is a single undoable stroke.
class MaterialBrush {
public:
    explicit MaterialBrush(const CourseProject& course);
    MaterialBrush(CourseProject&&) = delete;
    const std::string& key() const { return inputs_.key; }
    const std::vector<std::string>& shared_courses() const { return inputs_.shared; }
    const std::vector<std::string>& materials() const { return inputs_.names; }
    int columns() const { return static_cast<int>(map_.columns()); }
    int rows() const { return static_cast<int>(map_.rows()); }
    MaterialBlend sample(int x, int z) const;

    static constexpr int max_radius = 64;
    void begin(int x, int z, unsigned material, int radius);
    void drag(int x, int z);
    void end();
    bool painting() const { return radius_ != 0; }
    bool dirty() const { return changed_ != 0; }
    bool can_undo() const { return !painting() && cursor_ != 0; }
    bool can_redo() const { return !painting() && cursor_ != history_.size(); }
    void undo();
    void redo();
    void save();
    std::string recovery_data() const;
    void restore_recovery(std::string_view data);

private:
    struct Inputs {
        std::string key;
        std::vector<std::string> files, names, shared;
        float columns, rows;
        bool operator==(const Inputs&) const = default;
    };
    static Inputs read_inputs(const CourseProject& course, const Installation& game);
    MaterialBrush(const CourseProject& course, const Installation& game);
    std::uint32_t index(int x, int z) const;
    enum class Packing { pending, untouched, uniform, shared, individual };
    struct Tile {
        Packing packing = Packing::pending;
        std::uint8_t first = 0, second = 0;
    };
    Tile choose_tile(unsigned start) const;
    Tile tile(unsigned number) const;
    MaterialBlend blend(std::uint32_t i) const;
    void set(std::uint32_t i, std::uint8_t value);
    void dab(int x, int z);
    std::string encode() const;
    const std::string& saved_bytes() const { return published_.empty() ? map_.bytes() : published_; }
    std::uint64_t recovery_base() const;

    const CourseProject& course_;
    Inputs inputs_;
    MaterialTiles map_;
    // Only overrides, not expanded blends. Reverting an edit recovers the
    // exact original four fields, even after a save or a history eviction.
    static constexpr std::uint8_t original = 0xff;
    std::vector<std::uint8_t> paint_, saved_;
    // A shared pair determines even the zero-weight ID shown by sample().
    mutable std::vector<Tile> tiles_;
    std::string published_;
    std::size_t changed_ = 0;
    int radius_ = 0, last_x_ = 0, last_z_ = 0;
    std::uint8_t material_ = 0;
    struct Edit { std::uint32_t index; std::uint8_t before, after; };
    using Stroke = std::vector<Edit>;
    Stroke stroke_;
    std::deque<Stroke> history_;
    std::size_t cursor_ = 0, history_samples_ = 0;
};
} // namespace boarder
