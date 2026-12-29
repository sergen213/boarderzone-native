#include "course_project.hpp"
#include "asset_recovery.hpp"
#include "new_downhill.hpp"
#include "recovery_codec.hpp"
#include "overlay_file.hpp"
#include "route_edit.hpp"
#include <array>
#include "world_config.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <fcntl.h>
#include <stdexcept>
#include <sys/file.h>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>
#include <utility>

namespace boarder {
namespace {
constexpr std::size_t max_document = 2 * 1024 * 1024;
constexpr std::size_t max_change = 32 * 1024;
constexpr std::size_t max_history = 256;
constexpr std::size_t max_recovery = 32 * 1024 * 1024;
constexpr std::size_t max_commands = 4096;
constexpr char recovery_name[] = ".boarder-studio-recovery";
constexpr std::string_view recovery_magic = "Boarder Zone Studio recovery 1\n";

} // namespace

namespace recovery {
// Length-delimited commands, not document snapshots. The checksum detects
// corruption; every operation must still pass the editor's own checks.
std::uint64_t checksum(std::string_view bytes) {
    std::uint64_t result = 14695981039346656037ULL;
    for (unsigned char byte : bytes) result = (result ^ byte) * 1099511628211ULL;
    return result;
}
void put_number(std::string& out, std::uint64_t value) {
    for (unsigned i = 0; i < 8; ++i, value >>= 8) out.push_back(static_cast<char>(value & 255));
}
void put_text(std::string& out, std::string_view text) {
    put_number(out, text.size());
    out.append(text);
}
void check_recovery(bool ok) {
    if (!ok) throw std::runtime_error("Invalid or damaged Studio recovery file");
}
std::uint64_t take_number(std::string_view& bytes) {
    check_recovery(bytes.size() >= 8);
    std::uint64_t value = 0;
    for (unsigned i = 0; i < 8; ++i)
        value |= std::uint64_t(static_cast<unsigned char>(bytes[i])) << (8 * i);
    bytes.remove_prefix(8);
    return value;
}
std::string_view take_text(std::string_view& bytes) {
    const auto length = take_number(bytes);
    check_recovery(length <= bytes.size());
    const auto result = bytes.substr(0, length);
    bytes.remove_prefix(length);
    return result;
}
} // namespace recovery

using namespace recovery;
namespace {
std::string_view recovery_payload(std::string_view bytes, std::string_view header) {
    if (!bytes.starts_with(header))
        throw std::runtime_error("This file is not a recovery for this project, game and course");
    check_recovery(bytes.size() >= header.size() + 8);
    auto trailer = bytes.substr(bytes.size() - 8);
    bytes.remove_suffix(8);
    check_recovery(take_number(trailer) == checksum(bytes));
    return bytes.substr(header.size());
}

struct Descriptor {
    int fd;
    explicit Descriptor(int value) : fd(value) {}
    Descriptor(Descriptor&& other) noexcept : fd(std::exchange(other.fd, -1)) {}
    ~Descriptor() { if (fd >= 0) close(fd); }
};

[[noreturn]] void io_error(const fs::path& path) {
    const auto error = errno;
    throw std::system_error(error, std::generic_category(), path.string());
}

fs::path workspace_path(const fs::path& input) {
    if (input.empty() || input.native().contains('\0') || std::ranges::find(input, fs::path("..")) != input.end())
        throw std::runtime_error("Choose a folder without parent traversal");
    auto path = fs::absolute(input).lexically_normal();
    if (!path.has_filename()) path = path.parent_path();
    return path;
}

enum class Access { existing, optional, create };
// Never resolve an output component through a link, including when a directory
// has been replaced between opening the editor and pressing Save.
Descriptor directory(const fs::path& path, Access access = Access::existing) {
    Descriptor parent(open("/", O_DIRECTORY | O_CLOEXEC));
    if (parent.fd < 0) io_error("/");
    for (const auto& part : path.relative_path()) {
        constexpr int flags = O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
        int next = openat(parent.fd, part.c_str(), flags);
        if (next < 0 && errno == ENOENT) {
            if (access == Access::optional) return Descriptor(-1);
            if (access == Access::create) {
                if (mkdirat(parent.fd, part.c_str(), 0700) && errno != EEXIST) io_error(path);
                next = openat(parent.fd, part.c_str(), flags);
            }
        }
        if (next < 0) io_error(path);
        close(std::exchange(parent.fd, next));
    }
    return parent;
}

std::string read_source(int parent, const fs::path& name, bool recovery = false) {
    Descriptor file(openat(parent, name.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
    struct stat info{};
    if (file.fd < 0 && recovery && errno == ENOENT) return {};
    if (file.fd < 0 || fstat(file.fd, &info)) io_error(name);
    if (recovery) {
        check_recovery(S_ISREG(info.st_mode) && info.st_nlink == 1 && info.st_size > 0 &&
                       info.st_size <= static_cast<off_t>(max_recovery));
    } else if (!S_ISREG(info.st_mode) || info.st_size <= 0 || info.st_size > static_cast<off_t>(max_document))
        throw std::runtime_error("Expected a non-empty course document up to 2 MiB: " + name.string());
    std::string bytes(info.st_size, '\0');
    for (std::size_t done = 0; done < bytes.size();) {
        auto count = read(file.fd, bytes.data() + done, bytes.size() - done);
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) io_error(name);
        if (!count) throw std::runtime_error("Course file changed while reading: " + name.string());
        done += count;
    }
    return bytes;
}

std::string read_source(const fs::path& path) {
    return read_source(directory(path.parent_path()).fd, path.filename());
}

bool populated(const fs::path& project) {
    return directory(project, Access::optional).fd >= 0 && !Installation(project).files().empty();
}

bool inside(const fs::path& file, const fs::path& folder) {
    return std::mismatch(file.begin(), file.end(), folder.begin(), folder.end()).second == folder.end();
}

bool matches_source(int parent, const fs::path& name, std::string_view expected) {
    Descriptor file(openat(parent, name.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
    struct stat info{};
    if (file.fd < 0 || fstat(file.fd, &info)) io_error(name);
    if (!S_ISREG(info.st_mode) || info.st_size != static_cast<off_t>(expected.size())) return false;
    std::array<char, 16384> buffer;
    while (!expected.empty()) {
        const auto count = read(file.fd, buffer.data(), std::min(buffer.size(), expected.size()));
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) io_error(name);
        if (!count || !expected.starts_with(std::string_view(buffer.data(), count))) return false;
        expected.remove_prefix(count);
    }
    return true;
}

// Stage a whole document next to its destination. For replacements, exchange
// rather than overwrite so a racing edit can be detected and put back.
struct Publication {
    std::string_view original;
    fs::path target, name, temporary;
    Descriptor parent;
    bool existing, published = false;

    Publication(const fs::path& project, const fs::path& source, const std::string& key,
                std::string_view before, std::string_view remaining)
        : original(before), target(inside(source, project) ? source : project / key),
          name(target.filename()), temporary(".studio-" + std::to_string(getpid()) + "-" + name.string()),
          parent(directory(target.parent_path(), Access::create)), existing(target == source) {
        Descriptor file(openat(parent.fd, temporary.c_str(), O_WRONLY | O_CLOEXEC | O_CREAT | O_EXCL, 0600));
        if (file.fd < 0) io_error(target);
        while (!remaining.empty()) {
            const auto count = write(file.fd, remaining.data(), remaining.size());
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) fail();
            remaining.remove_prefix(count);
        }
        if (fsync(file.fd)) fail();
    }
    [[noreturn]] void fail() const {
        std::system_error error(errno, std::generic_category(), target.string());
        unlinkat(parent.fd, temporary.c_str(), 0);
        throw error;
    }
    void publish() {
        if (renameat2(parent.fd, temporary.c_str(), parent.fd, name.c_str(),
                      existing ? RENAME_EXCHANGE : RENAME_NOREPLACE)) io_error(target);
        published = true;
        if (existing && !matches_source(parent.fd, temporary, original))
            throw std::runtime_error("Concurrent edit: reload " + target.string());
    }
    void finish() {
        if (existing && unlinkat(parent.fd, temporary.c_str(), 0)) io_error(temporary);
        published = false;
        temporary.clear();
    }
    ~Publication() {
        if (temporary.empty()) return;
        if (published && renameat2(parent.fd, name.c_str(), parent.fd, temporary.c_str(),
                                   existing ? RENAME_EXCHANGE : RENAME_NOREPLACE)) return;
        unlinkat(parent.fd, temporary.c_str(), 0);
    }
};

std::string lower(std::string name) {
    for (char& c : name) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return name;
}

using enum CourseProperty;
CourseProperty property(std::string_view key) {
    if (key == "quat") return CourseProperty::rotation;
    if (key == "name") return name;
    if (key == "control_points") return points;
    constexpr std::string_view vectors[]{"loc", "offset", "location_offset", "ambient_color", "sun_color",
        "sun_direction", "sun_shadow_color", "background_color", "fog_color", "shadow_color", "box_size",
        "view_angle", "view_distance", "view_roll", "camera_target", "camera_shake", "camera_speed"};
    constexpr std::string_view numbers[]{"uniform_scale", "melt_height", "height", "width", "depth",
         "height_random_multiplier", "width_random_multiplier", "depth_random_multiplier",
        "transparent", "safety_spline", "ambient_intensity", "sun_intensity", "attenuation_limit",
        "fog_start", "fog_end", "shadow_intensity", "shadow_height", "flake_scale", "speed",
        "num_of_snowflakes", "camera_type", "camera_range_start", "camera_range_end", "timeout", "time", "zoom_percent"};
    if (std::ranges::contains(vectors, key)) return triple;
    if (std::ranges::contains(numbers, key)) return scalar;
    return read_only;
}

void check_field(const Settings& fields, const Setting& field) {
    const auto key = lower(field.name);
    const auto kind = property(key);
    if (kind == read_only || field.value.empty()) return;
    if (find_setting(fields, key) != &field) throw std::runtime_error("Ambiguous field: " + field.name);
    auto require = [&](bool ok) {
        if (!ok) throw std::runtime_error("Invalid or out-of-range value for " + field.name);
    };
    require(field.value.size() <= max_change);
    switch (kind) {
    case CourseProperty::rotation:
        (void)boarder::rotation(fields);
        break;
    case name: {
        const auto label = text(fields, key);
        require(label.size() <= 128 && std::ranges::none_of(label, [](unsigned char c) {
            return c < 32 || c == '"' || c == 127;
        }));
        break;
    }
    case scalar: {
        const auto value = number(fields, key);
        // The camera selector is stored and adjusted as a float, not an enum.
        if (key == "camera_type") break;
        // Fence variation and snowflake corner offsets are signed, not dimensions.
        if (key.ends_with("_random_multiplier") || key == "flake_scale") {
            require(std::abs(value) <= 100);
            break;
        }
        require(value >= 0 && value <= 100000);
        if (key == "uniform_scale" || key == "width" || key == "height" || key == "depth")
            require(value >= 0.01f && value <= 100);
        if (key == "transparent" || key == "safety_spline") require(value == 0 || value == 1);
        if (key == "num_of_snowflakes") require(value <= 16384 && std::floor(value) == value);
        if (key == "attenuation_limit") require(value > 0);
        break;
    }
    case triple: {
        const auto v = vector3(fields, key);
        for (float component : {v.x, v.y, v.z}) {
            require(std::abs(component) <= 100000);
            if (key.ends_with("_color")) require(component >= 0 && component <= 16);
            if (key == "box_size") require(component > 0);
        }
        if (key == "sun_direction") require(glm::length(v) >= 0.0001f);
        break;
    }
    case points: {
        const auto path = vector3_array(fields, key);
        require(!path.empty() && path.size() <= 512);
        for (const auto& p : path)
            require(std::abs(p.x) <= 100000 && std::abs(p.y) <= 100000 && std::abs(p.z) <= 100000);
        break;
    }
    case read_only: break;
    }
}

Settings parse_document(const CourseDocument& document) {
    const auto& source = document.contents;
    if (source.size() > max_document) throw std::runtime_error("Studio document exceeds 2 MiB");
    auto records = parse_settings(document.key, source);
    if (records.empty() || records.size() > 8192) throw std::runtime_error("Expected 1–8192 course records");
    for (const auto& record : records) {
        if (record.children.size() > 256 || record.name.size() > 256)
            throw std::runtime_error("Oversized course record in " + document.key);
    }
    return records;
}

void validate_records(const CourseDocument& document) {
    for (const auto& record : document.records) {
        const auto& fields = record.children;
        for (const auto& field : fields) check_field(fields, field);
        if (find_setting(fields, "fog_start") || find_setting(fields, "fog_end")) {
            try { course_fog(fields); }
            catch (const std::runtime_error& error) { throw std::runtime_error(document.key + ": " + error.what()); }
        }
    }
}

void validate_replacement(const std::string& key, const std::string& value) {
    if (value.empty() || value.size() > max_change || value.contains('\0') || property(lower(key)) == read_only)
        throw std::runtime_error("Not an editable value: " + key);
    const Settings candidate{{key, value, {}}};
    check_field(candidate, candidate.front());
}

enum class OverlayEdit { fixed_binary, material_map, material_audio };

void publish_level_edit(const CourseProject& course, std::string_view key, std::string_view original,
                        std::string_view replacement, OverlayEdit kind) {
    const auto resource = resource_key(key);
    const bool route = kind == OverlayEdit::fixed_binary && resource.contains("/ai_paths/") && resource.ends_with(".dat");
    const bool audio = kind == OverlayEdit::material_audio;
    if (!resource.starts_with("data/levels/") || original.empty() || replacement.empty() ||
        (audio ? !resource.starts_with("data/levels/material_configs/") || !resource.ends_with(".txt") ||
                 replacement.size() > max_document || replacement.contains('\0')
               : !route && !resource.ends_with(".bin")) ||
        (kind == OverlayEdit::fixed_binary && replacement.size() != original.size()))
        throw std::runtime_error("Invalid level edit: " + resource);
    if (original == replacement) return;
    const auto& project = course.project();
    auto lock = directory(project, Access::create);
    if (flock(lock.fd, LOCK_EX | LOCK_NB)) io_error(project);
    directory(course.root());
    const auto current = course.current_installation();
    if (audio) {
        if (!std::ranges::binary_search(material_audio_files(course, current), resource))
            throw std::runtime_error("Material is no longer in this course. Reopen the editor.");
    } else if (kind == OverlayEdit::material_map) {
        const auto& config = current.require(course.course());
        const auto settings = parse_settings(config, read_source(config));
        constexpr auto field = "material_binary_map";
        if (std::ranges::count_if(settings, [](const Setting& entry) {
                return lower(entry.name) == "material_binary_map";
            }) != 1 || resource_key(text(settings, field)) != resource)
            throw std::runtime_error("Course material map changed. Reopen the editor.");
    }
    const auto& source = current.require(resource);
    if (!matches_source(directory(source.parent_path()).fd, source.filename(), original))
        throw std::runtime_error("Changed on disk. Reopen the editor before saving: " + resource);
    Publication file(project, source, resource, original, replacement);
    file.publish();
    file.finish();
}
} // namespace

void save_overlay_file(const CourseProject& course, std::string_view key,
                       std::string_view original, std::string_view replacement) {
    publish_level_edit(course, key, original, replacement, OverlayEdit::fixed_binary);
}

std::string next_ai_route(const CourseProject& course, const Installation& game) {
    if (course_mode(course.course()) != CourseMode::Downhill)
        throw std::runtime_error("Select a downhill course to record an AI route");

    const auto& files = game.files();
    auto key = course_content_directory(course.course()) + "ai_paths";
    if (files.contains(key)) throw std::runtime_error("Not an AI route directory: " + key);
    key += "/ai_path_";
    const auto stem = key.size();
    // US 10126375 / EU 101262d5: an open, not a DAT decode, creates a slot.
    // Stop at the original gap, but only a vacant name can receive a new file.
    for (std::size_t slot = 0;; ++slot) {
        key.resize(stem);
        key += std::to_string(slot);
        key += ".dat";
        const auto found = files.find(key);
        if (found == files.end()) {
            key += '/';
            const auto next = files.lower_bound(key);
            if (next != files.end() && next->first.starts_with(key))
                throw std::runtime_error("AI route destination is a directory: " + key);
            key.pop_back();
            return key;
        }
        const auto& path = found->second;
        const auto parent = directory(path.parent_path());
        const Descriptor file(openat(parent.fd, path.filename().c_str(),
                                     O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
        struct stat info{};
        if (file.fd < 0 || fstat(file.fd, &info)) io_error(path);
        if (!S_ISREG(info.st_mode)) throw std::runtime_error("Not a regular AI route: " + path.string());
    }
}

void append_ai_route(const CourseProject& course, std::string_view expected_key,
                     std::span<const AiRoutePoint> points) {
    if (course.dirty()) throw std::runtime_error("Save pending course edits before recording an AI route");
    const auto& project = course.project();
    auto lock = directory(project, Access::create);
    if (flock(lock.fd, LOCK_EX | LOCK_NB)) io_error(project);
    directory(course.root());
    const auto game = course.current_installation();
    course.validate(game);
    const auto key = next_ai_route(course, game);
    if (key != expected_key)
        throw std::runtime_error("AI route slots changed during the ride. No route was saved.");
    if (points.size() < 3 || points.size() > max_ai_route_points)
        throw std::runtime_error("Invalid AI recording length");
    for (const auto& point : points) {
        constexpr auto limit = RouteEdit::coordinate_limit;
        if (point.tag < 1 || point.tag > 3 || !std::isfinite(point.parameter) ||
            !(std::abs(point.x) <= limit && std::abs(point.z) <= limit))
            throw std::runtime_error("AI recording contains an invalid control or position");
    }
    Publication file(project, fs::path{}, key, {}, encode_ai_route(points));
    file.publish();
    file.finish();
}

void save_material_overlay(const CourseProject& course, std::string_view key,
                           std::string_view original, std::string_view replacement) {
    publish_level_edit(course, key, original, replacement, OverlayEdit::material_map);
}

std::vector<std::string> material_audio_files(const CourseProject& course, const Installation& game) {
    const auto config = read_settings(game.require(course.course()));
    const auto palette = read_settings(game.require(text(config, "materials_file")));
    std::vector<std::string> files;
    for (const auto& entry : palette) {
        if (lower(entry.name) != "material_entry") continue;
        auto key = resource_key(ground_material_file(block(entry.children, "Config_Entry")));
        if (!key.starts_with("data/levels/material_configs/") || !key.ends_with(".txt"))
            throw std::runtime_error("Unsupported surface sound configuration: " + key);
        files.push_back(std::move(key));
    }
    std::ranges::sort(files);
    files.erase(std::unique(files.begin(), files.end()), files.end());
    return files;
}

void save_material_audio(const CourseProject& course, std::string_view key,
                         std::string_view original, std::string_view replacement) {
    publish_level_edit(course, key, original, replacement, OverlayEdit::material_audio);
}

CourseProperty course_property(const Setting& field) {
    return field.value.empty() ? CourseProperty::read_only : property(lower(field.name));
}

CourseProject::CourseProject(const fs::path& root, std::string_view course, const fs::path& project)
    : root_(workspace_path(root)), project_(workspace_path(project)), course_(resource_key(course)) {
    if (inside(root_, project_) || inside(project_, root_))
        throw std::runtime_error("Studio needs a separate project outside the game folder");
    if (!course_.starts_with("data/levels/") || !course_.ends_with("/resource_config.txt"))
        throw std::runtime_error("Select a course config from --list-tracks");
    directory(root_);
    refresh_overlay();
    const Installation game(root_, has_overlay_ ? std::vector{project_} : std::vector<fs::path>{});
    config_source_ = game.require(course_);
    config_checksum_ = checksum(read_source(config_source_));
    const auto base = course_content_directory(course_);
    auto load = [&](std::string key, std::string weather) {
        auto& doc = documents_.emplace_back();
        doc.key = std::move(key);
        doc.weather = std::move(weather);
        doc.source = game.require(doc.key);
        doc.saved = read_source(doc.source);
        doc.contents = doc.saved;
        doc.records = parse_document(doc);
        validate_records(doc);
    };
    load(base + "object_data.txt", {});
    for (const auto* weather : {"day", "cloudy", "sunset", "night"}) {
        auto key = base + weather + "/level_data.txt";
        if (game.files().contains(key)) load(std::move(key), weather);
    }
    if (documents_.size() == 1) throw std::runtime_error("No course weather documents found");
}

bool CourseProject::dirty() const {
    return std::ranges::any_of(documents_, &CourseDocument::dirty);
}

void CourseProject::apply(const Change& change, bool forward) {
    auto& doc = documents_.at(change.document);
    const auto& from = forward ? change.before : change.after;
    const auto& to = forward ? change.after : change.before;
    doc.contents.replace(change.offset, from.size(), to);
    try {
        doc.records = parse_document(doc);
    } catch (...) {
        doc.contents.replace(change.offset, to.size(), from);
        throw;
    }
}

void CourseProject::commit(Change change) {
    apply(change, true);
    history_.resize(cursor_);
    history_.push_back(std::move(change));
    if (history_.size() > max_history) {
        if (++base_commands_ <= max_commands && history_base_.size() <= max_recovery)
            encode_change(history_base_, history_.front(), true);
        history_.pop_front();
    }
    cursor_ = history_.size();
}
void CourseProject::undo() {
    if (!can_undo()) return;
    apply(history_[cursor_ - 1], false);
    --cursor_;
}
void CourseProject::redo() {
    if (!can_redo()) return;
    apply(history_[cursor_], true);
    ++cursor_;
}

void CourseProject::edit(std::size_t document, std::size_t record, std::size_t index, std::string value) {
    const auto& field = documents_.at(document).records.at(record).children.at(index);
    if (course_property(field) == CourseProperty::read_only) throw std::runtime_error("Read-only property");
    if (value == field.value) return;
    validate_replacement(field.name, value);
    commit({document, field.begin, field.value, std::move(value), record, index, {}});
}

const Setting* CourseProject::clone_target(std::size_t object) const {
    const auto& records = documents_.front().records;
    if (object >= records.size()) return nullptr;
    const auto& entry = records[object];
    if (entry.end - entry.begin > max_change) return nullptr;
    const auto& fields = entry.children;
    // Recovery paths are identified by this flag, not by the object's class.
    const auto* safety = find_setting(fields, "safety_spline");
    if (safety && (safety->value.empty() || number(fields, "safety_spline") != 0)) return nullptr;

    const auto key = lower(entry.name);
    if (key == "fence") {
        const auto* points = find_setting(fields, "control_points");
        // The validated array has one outer brace and one per knot. A
        // one-knot fence produces no panels in either rendering or collision.
        if (!safety || !points || std::ranges::count(points->value, '{') < 3) return nullptr;
    } else {
        if (key == "player_start_location" || key == "start_point" || key == "finish_point" ||
            key == "fixplane_point" || key.starts_with("check_point_") || key == "camera") return nullptr;
         // Basic object creation supplies loc alone; an omitted quat means identity.
         const auto* orientation = find_setting(fields, "quat");
         if (orientation && orientation->value.empty()) return nullptr;
    }
    const auto* target = find_setting(fields, key == "fence" ? "location_offset" : "loc");
    return target && !target->value.empty() ? target : nullptr;
}

std::string CourseProject::clone_text(std::size_t object, const std::string& location) const {
    const auto* target = clone_target(object);
    if (!target) throw std::runtime_error("Select a placeable object or regular fence");
    validate_replacement(target->name, location);
    const auto& doc = documents_.front();
    const auto& record = doc.records[object];
    // Reverse recovery regenerates this record while it is still appended.
    // Include line breaks introduced by the value in both directions.
    const std::string_view newline = doc.contents.contains("\r\n") || location.contains("\r\n") ? "\r\n" : "\n";
    std::string copy;
    copy.reserve(record.end - record.begin - target->value.size() + location.size() + 2 * newline.size());
    copy.append(newline).append(doc.contents, record.begin, target->begin - record.begin);
    copy.append(location).append(doc.contents, target->end, record.end - target->end);
    copy.append(newline);
    return copy;
}

void CourseProject::clone(std::size_t object, std::string location) {
    commit({0, documents_.front().contents.size(), {}, clone_text(object, location),
            object, 0, std::move(location)});
}

void CourseProject::publish_track(std::string id, CourseMode mode, auto stage_course) {
    if (dirty()) throw std::runtime_error("Save pending edits before creating a track");
    id = lower(std::move(id));
    if (id.empty() || id.size() > 32 || id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") != id.npos ||
        id == "practice" || id == "special")
        throw std::runtime_error("Use a new level ID of 1–32 letters, digits, underscores or hyphens");

    auto lock = directory(project_, Access::create);
    if (flock(lock.fd, LOCK_EX | LOCK_NB)) io_error(project_);
    if (!read_recovery(lock.fd).bytes.empty())
        throw std::runtime_error("Recover or discard pending edits before creating a track");
    directory(root_);
    const auto game = current_installation();
    const auto level = "data/levels/" + id;
    const auto prefix = level + "/";
    const auto first = game.files().lower_bound(prefix);
    if (game.files().contains(level) || (first != game.files().end() && first->first.starts_with(prefix)))
        throw std::runtime_error("Level already exists: " + id);
    const auto destination = prefix + (mode == CourseMode::BigAir ? "ramp/" :
                                       mode == CourseMode::Halfpipe ? "halfpipe/" : "tracks/easy/");
    const auto config = destination + "resource_config.txt";

    std::deque<Publication> pending;
    auto stage = [&](const std::string& key, std::string_view contents) {
        if (pending.size() >= 256) throw std::runtime_error("Too many files for a Studio track");
        pending.emplace_back(project_, fs::path{}, key, std::string_view{}, contents);
    };
    const auto settings = stage_course(game, destination, config, stage);
    // Publish the discoverable config last, and withdraw it first on rollback.
    Publication manifest(project_, fs::path{}, config, {}, settings);
    for (auto& file : pending) file.publish();
    manifest.publish();
    CourseProject created(root_, config, project_);
    for (auto& file : pending) file.finish();
    manifest.finish();
    *this = std::move(created);
}

void CourseProject::create_track(std::string id) {
    if (course_mode(course_) != CourseMode::Downhill) throw std::runtime_error("Select a downhill template");
    publish_track(std::move(id), CourseMode::Downhill, [&](const Installation& game, const std::string& destination,
                                                           const std::string& config, auto stage) {
        validate(game);
        const auto source = course_content_directory(course_);
        auto copy = [&](const std::string& key, const std::string& leaf) {
            stage(destination + leaf, read_source(game.require(key)));
        };
        auto settings = read_source(config_source_);
        const auto fields = parse_settings(course_, settings);
        // Only the maps the brushes can change need their own private resources.
        for (auto it = fields.rbegin(); it != fields.rend(); ++it) {
            const auto key = lower(it->name);
            if (key != "material_binary_map" && key != "height_map_delta_file") continue;
            if (find_setting(fields, key) != &*it) throw std::runtime_error("Duplicate map setting: " + key);
            const auto file = text(fields, key);
            if (file.empty()) continue;
            const auto resource = resource_key(file);
            if (!resource.starts_with("data/levels/") || !resource.ends_with(".bin"))
                throw std::runtime_error("Expected a binary map under Data/Levels: " + file);
            const std::string leaf = key == "material_binary_map" ? "material_map.bin" : "height_delta.bin";
            copy(file, leaf);
            settings.replace(it->begin, it->value.size(), "\"" + destination + leaf + "\"");
        }
        for (const auto& doc : documents_) {
            const auto key = destination + doc.key.substr(source.size());
            if (doc.weather.empty()) {
                stage(key, doc.contents);
                continue;
            }
            auto weather = doc.contents;
            for (auto entry = doc.records.rbegin(); entry != doc.records.rend(); ++entry) {
                const auto* ground = find_setting(entry->children, "ground_resource_file");
                if (!ground) continue;
                const auto resource = text(entry->children, "ground_resource_file");
                if (!resource.empty() && resource_key(resource) == course_)
                    weather.replace(ground->begin, ground->value.size(), "\"" + config + "\"");
            }
            stage(key, weather);
        }
        const auto map = source + "map.tga";
        copy(map, "map.tga");
        // RideMap first probes the bare image, then uses the normal texture
        // lookup. Keep each quality choice that resolves to a different image.
        constexpr std::array resolutions{TextureResolution::very_low, TextureResolution::low,
                                          TextureResolution::medium, TextureResolution::high};
        constexpr std::array depths{TextureDepth::indexed, TextureDepth::high_color,
                                    TextureDepth::true_color, TextureDepth::compressed};
        std::array<std::string_view, resolutions.size() * depths.size()> copied{};
        auto end = copied.begin();
        for (const auto resolution : resolutions) for (const auto depth : depths) {
            const auto& [key, file] = texture_file(game, map, {resolution, depth});
            if (key == map || std::find(copied.begin(), end, key) != end) continue;
            stage(destination + key.substr(source.size()), read_source(file));
            *end++ = key;
        }
        if (game.files().contains(source + "ai_ratings.txt")) copy(source + "ai_ratings.txt", "ai_ratings.txt");
        const auto paths = source + "ai_paths/";
        for (auto it = game.files().lower_bound(paths); it != game.files().end() && it->first.starts_with(paths); ++it) {
            const auto leaf = it->first.substr(paths.size());
            if (leaf.contains('/') || (leaf != "summary.lst" && !leaf.ends_with(".dat"))) continue;
            copy(it->first, "ai_paths/" + leaf);
        }
        return settings;
    });
}

void CourseProject::create_downhill(std::string id, const DownhillDesign& design) {
    publish_track(std::move(id), design.mode, [&](const Installation&, const std::string& destination,
                                                 const std::string&, auto stage) {
        auto files = make_downhill(design, destination);
        const auto manifest = files.end() - 1;
        for (auto it = files.begin(); it != manifest; ++it)
            stage(destination + it->leaf, it->contents);
        return std::move(manifest->contents);
    });
}

Installation CourseProject::validate() const {
    directory(root_);
    auto current = current_installation();
    validate(current);
    return current;
}

void CourseProject::validate(const Installation& current) const {
    if (current.require(course_) != config_source_ || checksum(read_source(config_source_)) != config_checksum_)
        throw std::runtime_error("Course configuration changed on disk. Reload before saving.");
    const auto base = course_content_directory(course_);
    std::size_t count = 1;
    for (const auto* weather : {"day", "cloudy", "sunset", "night"})
        if (current.files().contains(base + weather + "/level_data.txt")) ++count;
    if (count != documents_.size()) throw std::runtime_error("Course weather changed. Reload before saving.");
    for (const auto& doc : documents_) {
        validate_records(doc);
        if (current.require(doc.key) != doc.source || read_source(doc.source) != doc.saved)
            throw std::runtime_error("Course changed on disk. Reload before saving: " + doc.key);
    }
}

Installation CourseProject::current_installation() const {
    return populated(project_) ? Installation(root_, {project_}) : Installation(root_);
}

void CourseProject::refresh_overlay() {
    has_overlay_ = populated(project_);
}

void CourseProject::save() {
    if (!dirty()) {
        validate();
        if (owns_recovery_) discard_recovery();
        return;
    }
    auto lock = directory(project_, Access::create);
    if (flock(lock.fd, LOCK_EX | LOCK_NB)) io_error(project_);
    validate();
    const auto previous = read_recovery(lock.fd);
    if (owns_recovery_ ? previous != recovery_ : !previous.bytes.empty())
        throw std::runtime_error("Studio recovery changed or belongs to another session. Reopen the course.");
    std::deque<Publication> pending;
    for (const auto& doc : documents_) if (doc.dirty())
        pending.emplace_back(project_, doc.source, doc.key, doc.saved, doc.contents);
    for (auto& file : pending) file.publish();
    for (auto& doc : documents_) if (doc.dirty()) {
        auto& file = pending.front();
        file.finish();
        doc.source = std::move(file.target);
        doc.saved = doc.contents;
        pending.pop_front();
    }
    has_overlay_ = true;
    history_base_.clear();
    base_commands_ = cursor_;
    for (auto i = cursor_; i != 0; --i) encode_change(history_base_, history_[i - 1], false);
    if (owns_recovery_) clear_recovery(lock.fd);
}

// Reverse saved changes to reach the oldest undo state, then replay the
// retained undo/redo list. A clone carries only its source and new location;
// the copied record, including unknown fields, always comes from the course.
void CourseProject::encode_change(std::string& bytes, const Change& change, bool forward) {
    put_number(bytes, change.document);
    put_number(bytes, change.record);
    if (!change.clone_location.empty()) {
        put_number(bytes, forward ? 1 : 2);
        put_text(bytes, change.clone_location);
        return;
    }
    put_number(bytes, 0);
    put_number(bytes, change.field);
    put_number(bytes, change.offset);
    put_number(bytes, forward ? change.before.size() : change.after.size());
    put_text(bytes, forward ? change.after : change.before);
}

void CourseProject::replay_change(std::string_view& bytes, bool prefix) {
    const auto document = take_number(bytes);
    const auto record = take_number(bytes);
    const auto kind = take_number(bytes);
    check_recovery(document < documents_.size());
    auto& doc = documents_[document];
    check_recovery(record < doc.records.size());
    if (kind != 0) {
        check_recovery(document == 0 && (kind == 1 || (kind == 2 && prefix)));
        const auto location = take_text(bytes);
        check_recovery(location.size() <= max_change);
        if (kind == 1) {
            clone(record, std::string(location));
        } else {
            const auto copy = clone_text(record, std::string(location));
            check_recovery(record + 1 < doc.records.size() && doc.contents.ends_with(copy));
            doc.contents.resize(doc.contents.size() - copy.size());
            doc.records = parse_document(doc);
        }
        return;
    }

    const auto index = take_number(bytes);
    const auto start = take_number(bytes);
    const auto length = take_number(bytes);
    const auto replacement = take_text(bytes);
    const auto& fields = doc.records[record].children;
    check_recovery(index < fields.size() && start <= doc.contents.size() &&
                   length <= max_change && length <= doc.contents.size() - start &&
                   replacement.size() <= max_change);
    const auto& field = fields[index];
    // The parser trims surrounding whitespace from entered values. Only
    // undoing a saved edit can also consume that whitespace.
    const auto source = std::string_view(doc.contents);
    check_recovery(course_property(field) != CourseProperty::read_only && start <= field.begin &&
                   start + length >= field.end &&
                   source.substr(start, field.begin - start).find_first_not_of(" \t\r\n") == source.npos &&
                   source.substr(field.end, start + length - field.end).find_first_not_of(" \t\r\n") == source.npos);
    std::string value(replacement);
    validate_replacement(field.name, value);
    commit({document, start, doc.contents.substr(start, length), std::move(value), record, index, {}});
}

std::string CourseProject::recovery_header() const {
    std::string bytes(recovery_magic);
    put_text(bytes, course_);
    put_number(bytes, checksum(root_.native()));
    put_number(bytes, checksum(project_.native()));
    return bytes;
}

std::string CourseProject::recovery_slot() const {
    return std::string(recovery_name) + ".scene." + std::to_string(checksum(course_));
}

CourseProject::Recovery CourseProject::read_recovery(int parent) const {
    if (parent < 0) return {};
    auto name = recovery_slot();
    auto bytes = read_source(parent, name, true);
    if (!bytes.empty()) return {std::move(name), std::move(bytes)};

    // Keep reading and updating an old draft in place, but only for the
    // exact course, installation and project in its header.
    bytes = read_source(parent, recovery_name, true);
    if (bytes.starts_with(recovery_header())) return {recovery_name, std::move(bytes)};
    return {};
}

bool CourseProject::has_recovery() const {
    auto parent = directory(project_, Access::optional);
    auto previous = read_recovery(parent.fd);
    if (owns_recovery_ && previous != recovery_)
        throw std::runtime_error("Studio recovery changed in another session");
    recovery_ = std::move(previous);
    return !recovery_.bytes.empty();
}

void CourseProject::autosave() {
    if (!dirty()) {
        if (owns_recovery_) discard_recovery();
        return;
    }
    if (base_commands_ > max_commands || history_base_.size() > max_recovery)
        throw std::runtime_error("Recovery history too large. Save the project before continuing.");
    auto lock = directory(project_, Access::create);
    if (flock(lock.fd, LOCK_EX | LOCK_NB)) io_error(project_);
    validate();
    auto previous = read_recovery(lock.fd);
    if (owns_recovery_ ? previous != recovery_ : !previous.bytes.empty())
        throw std::runtime_error("Existing Studio recovery: restore or discard it before autosaving");

    auto bytes = recovery_header();
    put_number(bytes, checksum(config_source_.native()));
    put_number(bytes, config_checksum_);
    put_number(bytes, documents_.size());
    for (const auto& doc : documents_) {
        put_text(bytes, doc.key);
        put_number(bytes, checksum(doc.source.native()));
        put_number(bytes, checksum(doc.saved));
    }
    put_number(bytes, base_commands_);
    put_text(bytes, history_base_);
    put_number(bytes, cursor_);
    put_number(bytes, history_.size());
    for (const auto& change : history_) encode_change(bytes, change, true);
    put_number(bytes, checksum(bytes));
    if (bytes.size() > max_recovery)
        throw std::runtime_error("Recovery history too large. Save the project before continuing.");
    if (bytes == previous.bytes) return;
    auto name = owns_recovery_ ? std::move(previous.name) : recovery_slot();
    Publication file(project_, owns_recovery_ ? project_ / name : fs::path{},
                     name, previous.bytes, bytes);
    file.publish();
    file.finish();
    recovery_ = {std::move(name), std::move(bytes)};
    owns_recovery_ = true;
    if (fsync(lock.fd)) io_error(project_);
}

void CourseProject::restore_recovery() {
    if (dirty()) throw std::runtime_error("Discard current edits before recovering another session");
    auto lock = directory(project_);
    if (flock(lock.fd, LOCK_EX | LOCK_NB)) io_error(project_);
    auto previous = read_recovery(lock.fd);
    if (previous.bytes.empty() || (!recovery_.bytes.empty() && previous != recovery_))
        throw std::runtime_error("Studio recovery is missing or changed in another session");
    auto payload = recovery_payload(previous.bytes, recovery_header());
    validate();
    CourseProject restored(root_, course_, project_);
    if (take_number(payload) != checksum(restored.config_source_.native()) ||
        take_number(payload) != restored.config_checksum_ || take_number(payload) != restored.documents_.size())
        throw std::runtime_error("Recovery does not match the current course configuration or weather");
    for (const auto& doc : restored.documents_) {
        if (take_text(payload) != doc.key || take_number(payload) != checksum(doc.source.native()) ||
            take_number(payload) != checksum(doc.saved))
            throw std::runtime_error("Recovery base changed: " + doc.key);
    }
    const auto count = take_number(payload);
    auto prefix = take_text(payload);
    const auto cursor = take_number(payload);
    const auto history_size = take_number(payload);
    check_recovery(count <= max_commands && cursor <= history_size && history_size <= max_history);
    restored.history_base_ = prefix;
    restored.base_commands_ = count;
    for (std::size_t i = 0; i < count; ++i) {
        restored.replay_change(prefix, true);
        restored.history_.clear();
        restored.cursor_ = 0;
    }
    check_recovery(prefix.empty());
    for (std::size_t i = 0; i < history_size; ++i) restored.replay_change(payload, false);
    check_recovery(payload.empty());
    while (restored.cursor_ > cursor) restored.undo();
    check_recovery(restored.dirty());
    restored.validate();
    restored.recovery_ = std::move(previous);
    restored.owns_recovery_ = true;
    *this = std::move(restored);
}

// Move the file out of the live slot without replacing any other file. If
// another writer swapped it, restore its name rather than deleting their work.
static void remove_recovery(int parent, const fs::path& project, const char* name, std::string_view expected) {
    if (read_source(parent, name, true) != expected)
        throw std::runtime_error("Studio recovery changed in another session");
    const auto temporary = ".studio-" + std::to_string(getpid()) + "-" + name;
    if (renameat2(parent, name, parent, temporary.c_str(), RENAME_NOREPLACE))
        io_error(project / name);
    try {
        if (read_source(parent, temporary, true) != expected)
            throw std::runtime_error("Studio recovery changed in another session");
        if (unlinkat(parent, temporary.c_str(), 0)) io_error(project / temporary);
    } catch (...) {
        if (renameat2(parent, temporary.c_str(), parent, name, RENAME_NOREPLACE))
            io_error(project / temporary);
        throw;
    }
}

void CourseProject::clear_recovery(int parent) {
    remove_recovery(parent, project_, recovery_.name.c_str(), recovery_.bytes);
    owns_recovery_ = false;
    recovery_ = {};
    if (fsync(parent)) io_error(project_);
}

AssetRecovery::AssetRecovery(const CourseProject& course, StudioAsset asset)
    : course_(course), header_("Boarder Zone Studio asset recovery 1\n") {
    constexpr std::array tools{"terrain", "materials", "route", "sound"};
    const std::string_view tool = tools.at(static_cast<std::size_t>(asset));
    name_ = std::string(recovery_name) + "." + std::string(tool) + "." + std::to_string(checksum(course.course()));
    put_text(header_, tool);
    put_text(header_, course.course());
    put_number(header_, checksum(course.root().native()));
    put_number(header_, checksum(course.project().native()));
    auto parent = directory(course.project(), Access::optional);
    if (parent.fd < 0) return;
    bytes_ = read_source(parent.fd, name_, true);
    if (pending()) {
        auto body = recovery_payload(bytes_, header_);
        const auto resource = take_text(body);
        check_recovery(!resource.empty() && resource_key(resource) == resource && !body.empty());
    }
}

std::string_view AssetRecovery::key() const {
    auto body = std::string_view(bytes_).substr(header_.size());
    return take_text(body);
}

std::string_view AssetRecovery::data() const {
    auto body = std::string_view(bytes_).substr(header_.size());
    take_text(body);
    body.remove_suffix(8);
    return body;
}

void AssetRecovery::accept() {
    auto parent = directory(course_.project());
    if (!pending() || read_source(parent.fd, name_, true) != bytes_)
        throw std::runtime_error("Studio recovery is missing or changed in another session");
    owned_ = true;
}

void AssetRecovery::store(std::string_view resource, std::string_view payload) {
    if (pending() && !owned_)
        throw std::runtime_error("Restore or discard the previous Studio edit before autosaving");
    check_recovery(!resource.empty() && resource_key(resource) == resource && !payload.empty());
    if (payload.size() + resource.size() + header_.size() + 16 > max_recovery)
        throw std::runtime_error("Studio recovery is too large. Save your changes to the project.");
    const auto& project = course_.project();
    auto lock = directory(project, Access::create);
    if (flock(lock.fd, LOCK_EX | LOCK_NB)) io_error(project);
    if (read_source(lock.fd, name_, true) != bytes_)
        throw std::runtime_error("Studio recovery changed in another session");
    if (pending() && resource == key() && payload == data()) return;
    std::string next;
    next.reserve(header_.size() + 16 + resource.size() + payload.size());
    next += header_;
    put_text(next, resource);
    next += payload;
    put_number(next, checksum(next));
    Publication file(project, pending() ? project / name_ : fs::path{}, name_, bytes_, next);
    file.publish();
    file.finish();
    bytes_ = std::move(next);
    owned_ = true;
    if (fsync(lock.fd)) io_error(project);
}

void AssetRecovery::discard() {
    if (!pending()) return;
    const auto& project = course_.project();
    auto lock = directory(project);
    if (flock(lock.fd, LOCK_EX | LOCK_NB)) io_error(project);
    remove_recovery(lock.fd, project, name_.c_str(), bytes_);
    bytes_.clear();
    owned_ = false;
    if (fsync(lock.fd)) io_error(project);
}

void CourseProject::discard_recovery() {
    if (!owns_recovery_ && (dirty() || recovery_.bytes.empty())) return;
    auto lock = directory(project_);
    if (flock(lock.fd, LOCK_EX | LOCK_NB)) io_error(project_);
    (void)recovery_payload(recovery_.bytes, recovery_header());
    clear_recovery(lock.fd);
}

void CourseProject::reload() {
    CourseProject fresh(root_, course_, project_);
    if (owns_recovery_) discard_recovery();
    *this = std::move(fresh);
}
} // namespace boarder
