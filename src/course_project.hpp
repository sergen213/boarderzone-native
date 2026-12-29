#pragma once

#include "config.hpp"
#include "installation.hpp"

#include <deque>
#include <span>

namespace boarder {
struct AiRoutePoint;
struct DownhillDesign;

// Index zero is the shared object document. Other documents are the available
// weather variants; record and property indices preserve authored order.
struct CourseDocument {
    std::string key, weather;
    fs::path source;
    std::string saved, contents;
    std::vector<Setting> records;
    bool dirty() const { return saved != contents; }
};

enum class CourseProperty { read_only, scalar, triple, rotation, name, points };
CourseProperty course_property(const Setting& field);

class CourseProject {
public:
    CourseProject(const fs::path& root, std::string_view course, const fs::path& project);
    const std::vector<CourseDocument>& documents() const { return documents_; }
    const fs::path& root() const { return root_; }
    const fs::path& project() const { return project_; }
    const std::string& course() const { return course_; }
    bool has_overlay() const { return has_overlay_; }
    void refresh_overlay();
    // Rescan after a tool saves its first asset. Recovery files alone do
    // not make the project a playable overlay.
    Installation current_installation() const;
    bool dirty() const;
    bool can_undo() const { return cursor_ != 0; }
    bool can_redo() const { return cursor_ < history_.size(); }
    void undo();
    void redo();
    void edit(std::size_t document, std::size_t record, std::size_t field, std::string value);
    // The value to replace: loc for scenery, location_offset for regular fences.
    const Setting* clone_target(std::size_t object) const;
    bool can_clone(std::size_t object) const { return clone_target(object) != nullptr; }
    void clone(std::size_t object, std::string location);
    // Create and switch to an independent downhill variant in this overlay.
    void create_track(std::string id);
    void create_downhill(std::string id, const DownhillDesign& design);
    // Reuse the checked index when inspecting other resources for the same play or save.
    Installation validate() const;
    void save();
    void reload();
    // Autosave is opt-in. A previous session's recovery must be restored
    // or explicitly discarded, never silently replaced by a new session.
    bool has_recovery() const;
    void autosave();
    void restore_recovery();
    void discard_recovery();
private:
    struct Change {
        std::size_t document, offset;
        std::string before, after;
        std::size_t record, field;
        std::string clone_location;
    };
    void apply(const Change& change, bool forward);
    void commit(Change change);
    std::string clone_text(std::size_t object, const std::string& location) const;
    static void encode_change(std::string& bytes, const Change& change, bool forward);
    void replay_change(std::string_view& bytes, bool prefix);
    void validate(const Installation& current) const;
    friend void append_ai_route(const CourseProject& course, std::string_view expected_key,
                                std::span<const AiRoutePoint> points);
    void publish_track(std::string id, CourseMode mode, auto stage_course);
    struct Recovery {
        std::string name, bytes;
        bool operator==(const Recovery&) const = default;
    };
    std::string recovery_header() const;
    std::string recovery_slot() const;
    Recovery read_recovery(int parent) const;
    void clear_recovery(int parent);
    fs::path root_, project_;
    std::string course_;
    bool has_overlay_ = false;
    std::vector<CourseDocument> documents_;
    std::deque<Change> history_;
    std::size_t cursor_ = 0;
    fs::path config_source_;
    std::uint64_t config_checksum_ = 0;
    // Checked commands from the saved documents to the oldest undo state.
    std::string history_base_;
    std::size_t base_commands_ = 0;
    mutable Recovery recovery_;
    bool owns_recovery_ = false;
};
} // namespace boarder
