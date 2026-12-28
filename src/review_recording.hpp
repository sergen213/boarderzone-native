#pragma once
#include "trajectory.hpp"
#include <algorithm>

namespace boarder {
// One actor's completed 100 Hz dispatches. Readers borrow the buffers only
// after the live attempt ends; retry begins a new recording in the same actor.
struct ReviewRecording {
    Trajectory path;
    std::vector<ReplayAnimation> poses;

    // A native memory limit (30 minutes at 100 Hz), unrelated to v5 or scoring.
    static constexpr std::size_t max_samples = 180'000;
    explicit ReviewRecording(unsigned checkpoints, std::size_t limit = max_samples) : limit_(limit) {
        restart(checkpoints);
    }

    bool overflowed() const noexcept { return overflowed_; }
    bool full() const noexcept { return path.points.size() == limit_; }

    void restart(unsigned checkpoints) {
        path.markers.assign(checkpoints + 1, 0);
        path.points.clear();
        path.orientations.clear();
        path.cant_angles.clear();
        path.no_contact.clear();
        poses.clear();
        started_ = overflowed_ = false;
    }

    void discard_overflow() {
        // Never expose a playable prefix of an overlong attempt.
        path = Trajectory{};
        poses = std::vector<ReplayAnimation>{};
        overflowed_ = true;
    }

    void mark_start() {
        if (overflowed_ || started_) return;
        path.markers.front() = cursor();
        started_ = true;
    }
    void mark(std::size_t index) {
        if (!overflowed_) path.markers[index] = cursor();
    }
    void mark_finish() {
        if (!overflowed_) path.markers.back() = cursor();
    }

    void append(glm::vec3 position, const glm::mat3& basis, const ReplayAnimation& pose, float cant, bool no_contact) {
        if (overflowed_) return;
        if (full()) {
            discard_overflow();
            return;
        }
        const auto count = path.points.size();
        if (count == path.points.capacity()) {
            const auto capacity = std::min(limit_, count ? count * 2 : std::size_t{6000});
            path.points.reserve(capacity);
            path.orientations.reserve(capacity);
            path.cant_angles.reserve(capacity);
            path.no_contact.reserve(capacity);
            poses.reserve(capacity);
        }
        path.points.push_back({position.x, position.y, position.z});
        path.orientations.push_back(basis);
        path.cant_angles.push_back(cant);
        path.no_contact.push_back(no_contact);
        poses.push_back(pose);
    }

private:
    std::uint32_t cursor() const { return std::uint32_t(path.points.size()); }
    std::size_t limit_;
    bool started_ = false, overflowed_ = false;
};
} // namespace boarder
