#include "review_actor.hpp"
#include "replay_transform.hpp"
#include "rival_pilot.hpp"
#include <cassert>

namespace boarder {
namespace {
bool zero_position(TrackPoint point) { return point.x == 0 && point.y == 0 && point.z == 0; }
} // namespace

ReviewActor::ReviewActor(const Trajectory& path, ReviewTrack track, bool visible)
    : frame_{.path = path, .visible = visible}, track_(track) {
    assert(!path.points.empty());
    reset();
}

void ReviewActor::select(float cursor, ReplayPair pair) {
    auto& frame = frame_;
    const auto& path = frame.path;
    frame.cursor = cursor;
    frame.pair = pair;
    frame.origin = ghost_geometry_position(path.points, pair, cursor);
    frame.velocity = replay_velocity(path.points, pair.current);
    const auto& basis = path.orientations;
    frame.basis = interpolate_replay_basis(basis[pair.current], basis[pair.next], pair.fraction);
    // G 1009f140 keeps complementary weight in extended precision; no-contact
    // is the current record's discrete byte (1009f1b0), not an interpolation.
    const double weight = double(cursor) - double(pair.current);
    const auto& cant = path.cant_angles;
    frame.cant = float(cant[pair.current] * (1. - weight) + cant[pair.next] * weight);
    frame.airborne = path.no_contact[pair.current] != 0;
}

void ReviewActor::reset() {
    select(0.f, replay_pair(frame_.path.points.size(), 0.));
    frame_.helpers.reset();
    phase_ = 0;
    frame_.board_before = frame_.rig;
    frame_.helpers_before.reset();
    frame_.visible_before = frame_.visible;
}

ReviewStep ReviewActor::step(float rate, const RecoveryView& observer, bool first_person, bool primary) {
    auto& frame = frame_;
    const auto& points = frame.path.points;
    float cursor = frame.cursor + rate;
    const bool stopped = cursor < 0.f;
    if (stopped) cursor = 0.f;
    auto pair = replay_pair(points.size(), double(cursor));
    if (points.size() == 1) {
        // Never index a second record or keep rewinding a stationary singleton.
        cursor = 0.f;
    } else if (pair.current == points.size() - 1 || double(cursor) > double(points.size() - 1) ||
               (track_ == ReviewTrack::legacy && zero_position(points[pair.current]))) {
        // G 1009eb60: the target resets the group. A secondary only rolls
        // back the cursor and redirects its segment; the weight stays signed.
        if (primary) return ReviewStep::rewind;
        if (!stopped) cursor -= rate;
        const auto tail = points.size() - 2;
        pair = {tail, tail + 1, float(double(cursor) - double(tail))};
    }
    select(cursor, pair);

    // G 10080140: trails use previous cone/board/helper values, then the
    // observer sees current Geometry. The board advances even off camera.
    frame.board_before = frame.rig;
    frame.helpers_before = frame.helpers;
    frame.visible_before = frame.visible;
    frame.visible = observer.in_cone(frame.origin, 2.f);
    if (frame.visible) {
        // G 10080420 shows the model on a cone re-entry before 1008eb70
        // reads its hidden flag. The first-person camera hides it again later.
        const bool model_hidden = primary && first_person && frame.visible_before;
        if (phase_ == 0) frame.helpers = pair.next;
        if (++phase_ >= (model_hidden ? 10u : 4u)) phase_ = 0;
    }
    frame.rig = {frame.helpers, pair.next};
    return stopped ? ReviewStep::stop : ReviewStep::advanced;
}
} // namespace boarder
