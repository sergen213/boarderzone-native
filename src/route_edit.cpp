#include "route_edit.hpp"
#include "overlay_file.hpp"
#include "path_summary.hpp"
#include "recovery_codec.hpp"

#include <bit>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
static_assert(sizeof(float) == 4 && std::endian::native == std::endian::little);

std::string route_directory(const CourseProject& course) {
    // The shared object document already resolves halfpipe and ramp to Easy.
    const auto& objects = course.documents().front().key;
    return objects.substr(0, objects.rfind('/') + 1) + "ai_paths/";
}

bool route_key(std::string_view key, std::string_view directory) {
    return key.starts_with(directory) && key.ends_with(".dat") && key.find('/', directory.size()) == key.npos;
}

void check_coordinates(float x, float z) {
    if (!(std::abs(x) <= RouteEdit::coordinate_limit && std::abs(z) <= RouteEdit::coordinate_limit))
        throw std::runtime_error("AI route position outside Studio's coordinate range");
}

void check_tag(std::size_t sample, unsigned tag) {
    if (tag < 1 || tag > 3) throw std::runtime_error("Unknown AI route tag");
    // The first word also distinguishes AI routes from other DAT formats.
    if (sample == 0 && tag != 1) throw std::runtime_error("The first AI route tag must be 1");
}
} // namespace

std::vector<std::string> course_routes(const CourseProject& course, const Installation& game) {
    const auto directory = route_directory(course);
    std::vector<std::string> keys;
    const auto& files = game.files();
    // The editor lists manager slots in order (US 100f7190 / EU 100f70f0).
    // As in rival_routes, the first failed open ends the numbered pool.
    auto unavailable = files.end();
    for (;;) {
        auto key = directory + "ai_path_" + std::to_string(keys.size()) + ".dat";
        const auto found = files.find(key);
        if (found == files.end()) break;
        const auto status = fs::symlink_status(found->second);
        if (status.type() != fs::file_type::not_found && !fs::is_regular_file(status))
            throw std::runtime_error("Not a regular AI route: " + found->second.string());
        if (status.type() == fs::file_type::not_found || !std::ifstream(found->second, std::ios::binary)) {
            unavailable = found;
            break;
        }
        keys.push_back(std::move(key));
    }

    // Keep custom files and routes beyond gaps editable after the active slots.
    const auto active = keys.size();
    for (auto it = files.lower_bound(directory); it != files.end() && it->first.starts_with(directory); ++it) {
        if (it == unavailable || !route_key(it->first, directory)) continue;
        const auto digits = ai_path_digits(std::string_view(it->first).substr(directory.size()));
        if (!digits.empty()) {
            std::size_t number;
            const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), number);
            if (parsed.ec == std::errc{} && number < active) continue;
        }
        keys.push_back(it->first);
    }
    return keys;
}

RouteEdit::RouteEdit(const CourseProject& course, const Installation& game, std::string_view key)
    : course_(course), key_(resource_key(key)) {
    if (!route_key(key_, route_directory(course))) throw std::runtime_error("Not an AI route for this course: " + key_);
    const auto& source = game.require(key_);
    path_ = read_trajectory_data(source);
    if (path_.tags.empty()) throw std::runtime_error("Cannot edit a replay as an AI route: " + key_);

    // Check all four words so a concurrent replacement cannot become the edit baseline.
    std::ifstream file(source, std::ios::binary);
    saved_.resize(path_.points.size() * sizeof(Record));
    if (!file.read(saved_.data(), static_cast<std::streamsize>(saved_.size())) || file.peek() != EOF)
        throw std::runtime_error("Cannot read AI route snapshot: " + key_);
    for (std::size_t i = 0; i < path_.points.size(); ++i) {
        const auto value = record(i);
        check_coordinates(value.x, value.z);
        if (differs(i, value)) throw std::runtime_error("AI route changed while loading: " + key_);
    }
}

RouteEdit::Record RouteEdit::record(std::size_t sample) const {
    const auto& point = path_.points.at(sample);
    return {path_.tags[sample], point.x, point.z, std::bit_cast<std::uint32_t>(path_.parameters[sample])};
}

bool RouteEdit::differs(std::size_t sample, const Record& value) const {
    return std::memcmp(saved_.data() + sample * sizeof(Record), &value, sizeof(Record)) != 0;
}

std::size_t RouteEdit::apply(std::size_t sample, const Record& before, const Record& after) {
    changed_ -= differs(sample, before);
    changed_ += differs(sample, after);
    if (before.tag != after.tag) {
        --path_.path_tags[before.tag - 1];
        ++path_.path_tags[after.tag - 1];
        path_.tags[sample] = static_cast<std::uint8_t>(after.tag);
    }
    path_.points[sample] = {after.x, 0, after.z};
    path_.parameters[sample] = std::bit_cast<float>(after.parameter_bits);
    return sample;
}

void RouteEdit::edit(const Change& change) {
    history_.resize(cursor_);
    history_.push_back({change, {}});
    if (history_.size() > 256) history_.pop_front();
    cursor_ = history_.size();
    apply(change.sample, change.before, change.after);
}

void RouteEdit::move(std::size_t sample, float x, float z) {
    check_coordinates(x, z);
    const auto before = record(sample);
    if (x == before.x && z == before.z) return;
    // In particular, keep the sign bit of an untouched zero.
    auto after = before;
    if (x != before.x) after.x = x;
    if (z != before.z) after.z = z;
    edit({sample, before, after});
}

void RouteEdit::set_control(std::size_t sample, unsigned tag, float parameter) {
    check_tag(sample, tag);
    if (!std::isfinite(parameter)) throw std::runtime_error("AI control parameter must be finite");
    const auto before = record(sample);
    auto after = before;
    after.tag = tag;
    if (parameter != path_.parameters[sample]) after.parameter_bits = std::bit_cast<std::uint32_t>(parameter);
    if (before.tag != after.tag || before.parameter_bits != after.parameter_bits) edit({sample, before, after});
}

std::size_t RouteEdit::undo() {
    if (!can_undo()) throw std::logic_error("No route edit to undo");
    const auto& step = history_[--cursor_];
    for (const auto& change : step.more) apply(change.sample, change.after, change.before);
    return apply(step.first.sample, step.first.after, step.first.before);
}

std::size_t RouteEdit::redo() {
    if (!can_redo()) throw std::logic_error("No route edit to redo");
    const auto& step = history_[cursor_++];
    for (const auto& change : step.more) apply(change.sample, change.before, change.after);
    return apply(step.first.sample, step.first.before, step.first.after);
}

std::string RouteEdit::recovery_data() const {
    std::string data;
    recovery::put_text(data, key_);
    recovery::put_number(data, recovery::checksum(saved_));
    recovery::put_number(data, changed_);
    // The trajectory reader caps the base at 16 MiB, so even a full delta fits in 24 MiB plus the header.
    data.reserve(data.size() + changed_ * sizeof(RecoverySample));
    for (std::size_t i = 0; i < path_.points.size(); ++i) {
        const auto value = record(i);
        if (!differs(i, value)) continue;
        const RecoverySample entry{static_cast<std::uint32_t>(i), !std::isfinite(path_.parameters[i]), value};
        data.append(reinterpret_cast<const char*>(&entry), sizeof(entry));
    }
    return data;
}

void RouteEdit::restore_recovery(std::string_view data) {
    using recovery::check_recovery;
    check_recovery(!dirty() && history_.empty());
    check_recovery(recovery::take_text(data) == key_);
    check_recovery(recovery::take_number(data) == recovery::checksum(saved_));
    const auto count = recovery::take_number(data);
    check_recovery(count && count <= path_.points.size() && count * sizeof(RecoverySample) == data.size());

    Step step{};
    step.more.reserve(count - 1);
    std::vector<std::uint32_t> repair;
    std::uint32_t previous = 0;
    for (std::size_t i = 0; i < count; ++i) {
        RecoverySample entry;
        std::memcpy(&entry, data.data(), sizeof(entry));
        data.remove_prefix(sizeof(entry));
        const auto& [sample, nonfinite, value] = entry;
        check_recovery(sample < path_.points.size() && (!i || sample > previous));
        previous = sample;
        check_tag(sample, value.tag);
        check_coordinates(value.x, value.z);
        check_recovery(differs(sample, value));
        const auto before = record(sample);
        check_recovery(nonfinite == !std::isfinite(std::bit_cast<float>(value.parameter_bits)));
        if (nonfinite) {
            // A move may carry the saved payload untouched. Undo across a save
            // can also bring back an old payload no longer verifiable on disk.
            if (std::isfinite(path_.parameters[sample])) repair.push_back(sample);
            else check_recovery(value.tag == before.tag && value.parameter_bits == before.parameter_bits);
        }
        if (i == 0) step.first = {sample, before, value};
        else step.more.push_back({sample, before, value});
    }
    history_.push_back(std::move(step));
    repair_samples_ = std::move(repair);
    redo();
}

void RouteEdit::save() {
    if (!dirty()) return;
    // Keep checking after edits and undo: an untrusted value can reappear.
    for (const auto sample : repair_samples_) {
        if (!std::isfinite(path_.parameters[sample]))
            throw std::runtime_error("Enter a finite AI control parameter for recovered sample " + std::to_string(sample));
    }
    std::string replacement;
    replacement.reserve(saved_.size());
    for (std::size_t i = 0; i < path_.points.size(); ++i) {
        const auto value = record(i);
        replacement.append(reinterpret_cast<const char*>(&value), sizeof(value));
    }
    save_overlay_file(course_, key_, saved_, replacement);
    saved_ = std::move(replacement);
    changed_ = 0;
}
} // namespace boarder
