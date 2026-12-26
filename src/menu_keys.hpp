#pragma once
#include <QRectF>
#include <Qt>

namespace boarder {
// Main_Menu 10019f70: an unconsumed press of 27h, 30h or 31h triggers
// the focused control. The editable Menu row isn't consulted here.
constexpr bool menu_accept_key(int key) {
    return key == Qt::Key_Control || key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_Space;
}

// US 453770, EU 453760: dispatch the first available back action only
// outside text editing. A page with only OK has no such action.
constexpr bool menu_back_key(int key) {
    return key == Qt::Key_Escape || key == Qt::Key_Backspace;
}

// UIT 1001b290 -> 1000eb30 in both editions. Project the controls onto
// the arrow axis; a wide button's near edge can beat a closer centre.
// Return an empty rectangle for controls that can't receive focus.
inline int menu_neighbor(int from, int dx, int dy, int count, const auto& bounds) {
    const auto source = bounds(from);
    const auto center = source.center();
    const float half_depth = float(dx ? source.width() : source.height()) * .5f;
    const float half_span = float(dx ? source.height() : source.width()) * .5f;
    // 1000eeb0: the 35-degree cone starts behind the source rectangle.
    constexpr float sine = .57357644f, cosine = .81915204f;
    const float apex = -half_depth - half_span / sine;
    const float cutoff = half_depth - 8;
    const int depth_steps = dx ? 10 : 4, span_steps = dx ? 4 : 10;
    int best = from;
    float best_cost = 0;
    for (int i = 0; i < count; ++i) {
        if (i == from) continue;
        const auto target = bounds(i);
        if (target.isEmpty()) continue;
        const auto offset = target.center() - center;
        const float along = float(dx * offset.x() + dy * offset.y());
        const float across = float(dx ? offset.y() : offset.x());
        const float depth = float(dx ? target.width() : target.height()) * .8f;
        const float span = float(dx ? target.height() : target.width()) * .8f;
        const float near_edge = along - depth * .5f, far_edge = along + depth * .5f;
        if (far_edge < cutoff) continue;
        const float low = across - span * .5f, high = across + span * .5f;

        // 1000f220/1000f740: walk three edges of the inset box, including
        // each start but not the end. The leftward bottom edge reverses
        // the usual near-to-far weight gradient (1000f408..1000f42f).
        const auto edge = [&](float x, float y, float end_x, float end_y, int steps, float weight, float end_weight) {
            const float step_x = (end_x - x) / steps, step_y = (end_y - y) / steps;
            const float step_weight = (end_weight - weight) / steps;
            for (int j = 0; j < steps; ++j, x += step_x, y += step_y, weight += step_weight) {
                if (x < cutoff) continue;
                const float reach = (x - apex) * sine;
                const float lateral = y * cosine;
                if (lateral * lateral > reach * reach) continue;
                const float cost = (x * x + y * y) * weight * weight;
                if (best == from || cost < best_cost) {
                    best_cost = cost;
                    best = i;
                }
            }
        };
        constexpr float penalty = 2.11f;
        edge(far_edge, low, near_edge, low, depth_steps, penalty, 1);
        edge(near_edge, low, near_edge, high, span_steps, 1, 1);
        edge(near_edge, high, far_edge, high, depth_steps, dx < 0 ? penalty : 1, dx < 0 ? 1 : penalty);
    }
    return best;
}
} // namespace boarder
