#include "new_downhill.hpp"

#include <algorithm>
#include <cmath>

namespace boarder {
namespace {
constexpr float floor_half_width = 6.f;
constexpr float wall_width = DownhillDesign::pipe_half_width - floor_half_width;
constexpr float lip_slope = 2.25f;
constexpr float crest_width = 3.f;
constexpr float terrace_edge = 18.f;
constexpr float wall_edge = 36.f;
constexpr float runout_edge = 56.f;

float ease(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

// Integral of the eased slope over the unit interval.
float eased_distance(float t) {
    return t * t * t * (1.f - .5f * t);
}

float wall_rise(float across) {
    const float wall = across - floor_half_width;
    if (wall <= 0.f || across >= wall_edge) return 0.f;

    constexpr float lip_height = wall_width * lip_slope / 4.f;
    const float t = wall / wall_width;
    if (t <= 1.f) {
        // A wide, flat travel lane rolls into a progressively steeper face.
        const float square = t * t;
        return lip_height * square * square;
    }

    // Carry the lip tangent into a level terrace instead of placing a sharp
    // ridge at the marker. The original spline must retain a steep face there.
    const float crest = std::min((wall - wall_width) / crest_width, 1.f);
    const float height = lip_height + lip_slope * crest_width * (crest - eased_distance(crest));
    return height * (1.f - ease((across - terrace_edge) / (wall_edge - terrace_edge)));
}
} // namespace

float halfpipe_rise(const DownhillDesign& design, float x, float z) {
    const float across = std::abs(x - DownhillDesign::center);
    if (across >= runout_edge) return 0.f;

    constexpr float wall_begin = DownhillDesign::start + DownhillDesign::pipe_lead_in;
    constexpr float entry_length = wall_begin - DownhillDesign::grid;
    const float finish = design.finish();
    const float wall_end = finish - DownhillDesign::pipe_runout;
    constexpr float wall_exit_length = 32.f;
    const float entry = ease((z - DownhillDesign::grid) / entry_length);

    // The center descends from the start into the pipe. Past the walls,
    // integrate the slope correction so that the runout becomes level.
    float grade_rise = 4.f * (1.f - entry);
    constexpr float runout_length = 32.f;
    const float runout = z - (finish - 8.f);
    if (runout > 0.f) {
        const float t = std::min(runout / runout_length, 1.f);
        const float distance = runout_length * eased_distance(t) + std::max(runout - runout_length, 0.f);
        grade_rise += distance * (static_cast<float>(design.grade) / 100.f);
    }
    if (grade_rise != 0.f && across > terrace_edge)
        grade_rise *= 1.f - ease((across - terrace_edge) / (runout_edge - terrace_edge));
    if (entry == 0.f || z >= wall_end + wall_exit_length) return grade_rise;

    const float exit = 1.f - ease((z - wall_end) / wall_exit_length);
    return grade_rise + wall_rise(across) * entry * exit;
}
} // namespace boarder
