#include "replay_marks.hpp"
#include "live_ride.hpp"
#include "remote_rider.hpp"
#include "replay_transform.hpp"
#include "review_actor.hpp"
#include "ride_objects.hpp"
#include "ride_surface.hpp"
#include "snow.hpp"
#include "trail_pose.hpp"
#include "world_config.hpp"
#include "ground_strip.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <stdexcept>

namespace boarder {
namespace {
struct TrackMesh {
    std::vector<render::Vertex> vertices;
    std::vector<std::uint32_t> indices;
    unsigned segments = 0;

    void reserve(std::size_t rows, unsigned lanes) {
        vertices.reserve(rows * lanes);
        indices.reserve(rows * (lanes - 1) * 6);
    }

    void quad(unsigned a, unsigned b, unsigned c, unsigned d) {
        indices.insert(indices.end(), {a, b, c, c, b, d});
    }

    void clear() {
        vertices.clear();
        indices.clear();
        segments = 0;
    }
};

render::Material ribbon_material() {
    render::Material material;
    material.blend = render::BlendMode::AlphaBlend;
    material.cull = render::CullMode::None;
    material.depthWrite = false;
    material.lit = false;
    return material;
}

struct MarkPoint {
    glm::vec2 xz, uv; // Finest rendered lattice coordinates, not spline control points.
    float lift, alpha, tick;
    glm::vec3 tone;
};

constexpr unsigned mark_lanes = 5;
using MarkRow = std::array<MarkPoint, mark_lanes>;

struct GroundFace {
    const GroundLattice& lattice;
    glm::ivec2 cell;
    bool upper;
    unsigned snow_materials;

    glm::vec2 coordinates(glm::vec2 xz) const {
        const auto local = xz - glm::vec2(cell);
        return upper ? 1.f - local : local;
    }

    bool contains(glm::vec2 xz) const {
        const auto uv = coordinates(xz);
        return uv.x >= 0 && uv.y >= 0 && uv.x + uv.y <= 1;
    }

    void project(TrackMesh& mesh, const MarkPoint& point, float step) const {
        const auto uv = coordinates(point.xz);
        const unsigned x = cell.x + upper, z = cell.y + upper;
        const auto& origin = lattice.at(x, z);
        const auto& east = lattice.at(cell.x + !upper, z);
        const auto& south = lattice.at(x, cell.y + !upper);
        auto& vertex = mesh.vertices.emplace_back();
        vertex.position = {point.xz.x * step,
                           origin.height + (east.height - origin.height) * uv.x +
                           (south.height - origin.height) * uv.y - point.lift, point.xz.y * step};
        vertex.normal = origin.normal + (east.normal - origin.normal) * uv.x + (south.normal - origin.normal) * uv.y;
        vertex.uv0 = point.uv;
        vertex.uv1.x = point.tick;
        // Take the same baked light as the ground, including its blue
        // shadows and local lamps, instead of putting newly lit snow over it.
        const auto rgb = [](std::uint32_t color) {
            return glm::vec3(color & 255, (color >> 8) & 255, (color >> 16) & 255);
        };
        const auto snow = [&](MaterialBlend paint) {
            // Unused slots need not contain valid palette indices.
            return float((paint.first_weight && (snow_materials & (1u << paint.first)) ? paint.first_weight : 0) +
                         (paint.second_weight && (snow_materials & (1u << paint.second)) ? paint.second_weight : 0));
        };
        const float remaining = 1.f - uv.x - uv.y;
        const auto baked = rgb(origin.color) * remaining + rgb(east.color) * uv.x + rgb(south.color) * uv.y;
        const float coverage = snow(origin.paint) * remaining + snow(east.paint) * uv.x + snow(south.paint) * uv.y;
        const auto alpha = std::uint32_t(std::lround(point.alpha * std::clamp(coverage, 0.f, 255.f)));
        vertex.color = (vertex_color(baked * point.tone * (1.f / 255.f)) & 0x00ffffff) | (alpha << 24);
    }
};

MarkPoint interpolate(const MarkPoint& a, const MarkPoint& b, float t) {
    return {glm::mix(a.xz, b.xz, t), glm::mix(a.uv, b.uv, t), std::lerp(a.lift, b.lift, t),
            std::lerp(a.alpha, b.alpha, t), std::lerp(a.tick, b.tick, t), glm::mix(a.tone, b.tone, t)};
}

float signed_area(glm::vec2 a, glm::vec2 b, glm::vec2 c) {
    const auto ab = b - a, ac = c - a;
    return ab.x * ac.y - ab.y * ac.x;
}

// Three half-planes clip one ribbon polygon to one rendered terrain face.
// A convex polygon gains at most one corner per plane.
void project_polygon(TrackMesh& mesh, const GroundFace& face, std::span<const MarkPoint> polygon, float step) {
    std::array<MarkPoint, 7> first, second;
    std::copy(polygon.begin(), polygon.end(), first.begin());
    std::size_t size = polygon.size();
    auto* in = &first;
    auto* out = &second;
    for (const auto plane : {0, 1, 2}) {
        const auto distance = [&](const MarkPoint& point) {
            const auto at = face.coordinates(point.xz);
            return plane == 0 ? at.x : plane == 1 ? at.y : 1.f - at.x - at.y;
        };
        unsigned count = 0;
        auto a = (*in)[size - 1];
        float start = distance(a);
        for (const auto& b : std::span(*in).first(size)) {
            const float end = distance(b);
            if ((start < 0 && end > 0) || (start > 0 && end < 0))
                (*out)[count++] = interpolate(a, b, start / (start - end));
            if (end >= 0) (*out)[count++] = b;
            a = b;
            start = end;
        }
        if (count < 3) return;
        size = count;
        std::swap(in, out);
    }

    const auto base = static_cast<unsigned>(mesh.vertices.size());
    const auto before = mesh.indices.size();
    const auto origin = (*in)[0].xz;
    for (unsigned i = 1; i + 1 < size; ++i) {
        if (std::abs(signed_area(origin, (*in)[i].xz, (*in)[i + 1].xz)) > 1e-8f)
            mesh.indices.insert(mesh.indices.end(), {base, base + i, base + i + 1});
    }
    if (mesh.indices.size() == before) return;
    for (const auto& point : std::span(*in).first(size)) face.project(mesh, point, step);
}

struct MarkContact {
    glm::vec2 at;
    float half_width, pressure, loaded_edge;
    glm::vec2 board_right, spine;
    float tick;
};

class PersistentTrail {
public:
    render::Material material = ribbon_material();
    TrackMesh mesh;

    PersistentTrail(const CourseSource& source, const GroundSurface& surface, std::size_t capacity, bool wobble_snow)
        : surface_(surface) {
        mesh.reserve(capacity, mark_lanes);
        material.snowRibbon = wobble_snow;
        const auto config = read_settings(source.game.require("data/snow_effect/board_trail_config.txt"));
        const auto materials = read_settings(source.game.require(text(config, "snow_trail_material_file")));
        material.baseTexture = source.textures.texture(text(block(materials, "material"), "texture"));
        const auto sun = glm::normalize(source.light.sun_direction);
        const auto light = source.light.sun_color;
        sun_across_ = glm::vec2(sun.x, sun.z) * std::clamp(std::max({light.r, light.g, light.b}), 0.f, 1.f);
        for (unsigned i = 0; i < source.cover.softness.size(); ++i)
            if (source.cover.softness[i] > 0 && source.cover.trail_width[i] > 0 && !surface_.palette[i].void_surface)
                snow_materials_ |= 1u << i;
        width_ = number(config, "snow_trail_width");
        lift_ = number(config, "snow_trail_yoff");
        opacity_ = number(config, "snow_trail_alpha");
        const auto length = number(config, "snow_trail_lenght");
        repeats_ = number(config, "snow_trail_tile") / length;
        if (!(width_ > 0 && width_ <= 10 && lift_ > 0 && lift_ < 1 && opacity_ >= 0 && opacity_ <= 1 &&
              length > 0 && repeats_ > 0 && repeats_ < 100)) throw std::runtime_error("Invalid board trail configuration");
    }

    void break_contact() {
        contact_.reset();
        row_.reset();
        projected_.reset();
    }

    void clear() {
        break_contact();
        mesh.clear();
        distance_ = 0;
        rows_ = 0;
        recording_start_ = 0;
    }

    void next_chunk() {
        // The prior cross-section and UV phase survive the upload, not its indices.
        mesh.clear();
        projected_.reset();
        rows_ = 1;
    }

    unsigned rows() const { return rows_; }

    std::optional<SnowStroke> append(const HeightField& grid, const SnowCover& cover, const TrackPoint& point,
                                     const TrackPoint& previous, const glm::mat3& rotation, bool airborne,
                                     float impact, double tick) {
        const auto snow = !airborne ? cover.trail_at(point.x, point.z) : SnowCover::Trail{};
        if (!snow.softness || !snow.width_scale || !near_snow(grid, point, rotation[2])) {
            break_contact();
            return std::nullopt;
        }
        return append_contact({point.x, point.z}, {point.x - previous.x, point.y - previous.y, point.z - previous.z},
                              rotation, snow, impact, tick, std::nullopt);
    }

    std::optional<SnowStroke> append_live_deck(const HeightField& grid, const std::optional<DeckSnowContact>& support,
                                               const TrackPoint& center, const TrackPoint& previous,
                                               const glm::mat3& axes, const TrackPoint* airborne_start,
                                               double tick, glm::vec2 half_extent, const glm::mat4* drawn_deck) {
        if (!support || !support->snow.width_scale) {
            break_contact();
            return std::nullopt;
        }
        const glm::vec3 motion(center.x - previous.x, center.y - previous.y, center.z - previous.z);
        float impact = 0.f;
        if (airborne_start) {
            const float step = glm::length(motion);
            const double before = ride_surface_height(grid, airborne_start->x, airborne_start->z) - airborne_start->y;
            if (before > 1.2 && step >= 1e-5f && step <= 2.f) {
                const auto& at = support->point;
                const double now = ride_surface_height(grid, at.x, at.z) - at.y;
                impact = float(std::clamp((before - now) / 1.5, 0., 1.));
            }
        }
        // The physics probes determine whether there is snow under the rider.
        // The actual foot attachment determines which part of it the deck sweeps.
        if (drawn_deck) {
            const auto& origin = (*drawn_deck)[3];
            return append_contact({origin.x, origin.z}, motion, glm::mat3(*drawn_deck), support->snow,
                                  impact, tick, half_extent);
        }
        return append_contact({support->point.x, support->point.z}, motion, axes, support->snow, impact, tick,
                              glm::vec2(half_extent.x, support->half_length));
    }

private:
    std::optional<SnowStroke> append_contact(glm::vec2 at, glm::vec3 motion, const glm::mat3& rotation,
                                             SnowCover::Trail snow, float impact, double tick,
                                             std::optional<glm::vec2> deck) {
        const float step = glm::length(motion);
        const bool warp = step > 2.f;
        if (warp) break_contact();
        const glm::vec2 travel = material.snowRibbon && contact_ ? at - contact_->at : glm::vec2(motion.x, motion.z);
        const float horizontal = glm::length(travel);
        const auto right = rotation[0], along = rotation[2];
        const glm::vec2 right_xz(right.x, right.z), along_xz(along.x, along.z);
        const float turn = material.snowRibbon && contact_ ? glm::length(right_xz - contact_->board_right) : 0.f;
        const bool pivot = contact_ && horizontal < 1e-5f;
        if (pivot && turn < .02f) return std::nullopt;
        const bool stamp = !contact_ || pivot;
        const glm::vec2 across = !stamp ? glm::vec2(travel.y, -travel.x) / horizontal : glm::vec2(0);
        // A Wobble stamp at a warp destination only presses the resting deck.
        const float distance = warp && material.snowRibbon ? 0.f : step;
        if (warp && material.snowRibbon) impact = 0.f;
        const float slip = distance > 0 ? std::min(1.f, std::abs(glm::dot(motion, right)) / distance) : 0.f;
        const float edge = std::clamp(right.y, -1.f, 1.f);
        // Only the distant ribbon needs a width projected across travel.
        // Near the rider we keep both ends of the deck, even in a sideslip.
        const float half_beam = deck ? deck->x : .14f;
        const float run = deck ? std::max(0.f, deck->y - half_beam) : .55f - .14f;
        float width = half_beam;
        if (!stamp) {
            if (deck) {
                const glm::vec2 across_deck(glm::dot(right_xz, across), glm::dot(along_xz, across));
                width *= glm::length(across_deck);
                width += run * std::abs(across_deck.y);
            } else width += run * slip;
        }
        const float scale = std::clamp(snow.width_scale, .65f, 1.25f);
        const float cut = width * scale;
        const MarkContact current{
            at, material.snowRibbon ? cut : width_ * snow.width_scale * (.25f + .25f * std::max(slip, impact)),
            snow.softness * std::clamp(.30f + .35f * slip + .25f * std::abs(edge) + .35f * distance +
                                      .5f * impact + .18f * turn, 0.f, 1.f),
            edge, right_xz, along_xz * run, material.snowRibbon ? float(tick) : 0.f
        };
        if (!pivot) ++rows_;
        if (!stamp) {
            // Keep the mouth perpendicular to travel: board-right alone
            // points along the trail in a sideslip and collapses its width.
            if (row_ && glm::dot(across, across_) <= 0.f) {
                // An abrupt reversal folds the old cross-section through the new one.
                row_.reset();
                projected_.reset();
            } else {
                if (!row_) row_ = section(*contact_, across, distance_);
                distance_ += distance;
                const auto next = section(current, across, distance_);
                const auto before = mesh.indices.size();
                project_section(*row_, next);
                if (mesh.indices.size() != before) ++mesh.segments;
                row_ = next;
            }
            across_ = across;
        }
        // A replant presses just the arriving footprint, never the gap across
        // a jump. A pivot, unlike a replant, sweeps the old tip and tail too.
        const auto previous = contact_.value_or(current);
        contact_ = current;
        if (!material.snowRibbon) return std::nullopt;
        const float length = glm::length(along_xz);
        const float load = length > 0.f ?
            edge * glm::dot(right_xz, glm::vec2(-along_xz.y, along_xz.x)) / length : 0.f;
        return SnowStroke{previous.at, current.at, half_beam * scale, std::clamp(current.pressure, 0.f, 1.f),
                          std::clamp(load, -1.f, 1.f), impact * snow.softness, tick, previous.spine, current.spine};
    }

public:
    std::optional<SnowStroke> append_recorded(const HeightField& grid, const SnowCover& cover,
                                             const Trajectory& path, std::size_t sample, RecordedDeck deck) {
        auto previous = sample ? sample - 1 : 0;
        if (material.snowRibbon && sample && recording_cut(path.points, previous)) {
            // Replant the deck without moving snow across the discontinuity.
            // Existing triangles and powder strokes still belong to the world.
            break_contact();
            recording_start_ = previous = sample;
        }
        const bool airborne = path.no_contact.at(sample);
        const bool landed = !airborne && sample - recording_start_ >= landing_lookback && path.no_contact[previous];
        const float impact = landed ? landing_impact(grid, path, sample) : 0.f;
        if (material.snowRibbon && deck.rig && !airborne) {
            const auto& body = path.points[sample];
            if (!near_snow(grid, body, path.orientations[sample][2])) {
                break_contact();
                return std::nullopt;
            }
            // DAT stores body placement, not the yaw of the board between
            // the boots. Solve the same leg attachment as RiderModel without
            // skinning the body. This is done once per grounded record.
            const auto count = path.points.size();
            const auto pair = deck.smooth ? named_pair(count, sample) : replay_pair(count, sample);
            const auto pose = deck.rig->sample_replay(pair, std::nullopt);
            auto attachment = glm::mat4(pose.board);
            if (pose.flip_z)
                attachment = reversed_attachment(attachment, float(deck.rig->board_offset().z));
            const auto model = replay_transform(path, pair, deck.smooth) * skeleton_to_recording(pose.flip_z) * attachment;
            const auto& p = model[3];
            const auto snow = cover.trail_at(p.x, p.z);
            if (!snow.softness || !snow.width_scale) {
                break_contact();
                return std::nullopt;
            }
            const auto& before = path.points[previous];
            return append_contact({p.x, p.z}, {body.x - before.x, body.y - before.y, body.z - before.z},
                                  glm::mat3(model), snow, impact, sample, deck.half_extent);
        }
        return append(grid, cover, path.points[sample], path.points[previous], path.orientations[sample],
                      airborne, impact, double(sample));
    }

private:
    const GroundSurface& surface_;
    glm::vec2 sun_across_;
    float width_, lift_, opacity_, repeats_, distance_ = 0;
    unsigned rows_ = 0, snow_materials_ = 0;
    std::size_t recording_start_ = 0; // First tick after the last Wobble recording cut.
    std::optional<MarkContact> contact_;
    std::optional<MarkRow> row_;
    glm::vec2 across_{};

    struct ProjectedRow {
        glm::ivec2 cell;
        bool upper;
        unsigned base;
    };
    std::optional<ProjectedRow> projected_;

    MarkRow section(const MarkContact& contact, glm::vec2 across, float distance) const {
        // Displaced snow piles up beside a relatively compact bed. Keep
        // the bed above the undeformed ground so it still passes depth.
        const float compression = contact.pressure;
        const float rim = std::min(.10f, contact.half_width * .16f) * compression;
        const float load = contact.loaded_edge * glm::dot(contact.board_right, across) * .45f;
        // A gentler coverage curve leaves a modest print on packed snow.
        // The groove loses warmer light first; the inner rim facing the
        // sun reflects more off displaced snow than the far wall.
        const float coverage = std::sqrt(compression);
        const auto packed = 1.f - glm::vec3(.45f, .33f, .19f) * (.55f + .45f * coverage);
        const float rim_light = 1.08f + .06f * coverage;
        const float sun_side = .26f * glm::dot(sun_across_, across);
        const auto lane = [&](float offset, float u, float height, float alpha, glm::vec3 tone) {
            return MarkPoint{(contact.at + across * (offset * contact.half_width)) / surface_.step,
                             {u, distance * repeats_}, height, opacity_ * alpha, contact.tick, tone};
        };
        return {{
            lane(-1.38f, 0.f, lift_ * .55f, 0.f, glm::vec3(1.f)),
            lane(-1.f, .22f, lift_ + rim * (1.f - load), coverage * (.72f - .20f * load), glm::vec3(rim_light + sun_side)),
            lane(0.f, .5f, lift_ * (1.f - .48f * compression), coverage * .88f, packed),
            lane(1.f, .78f, lift_ + rim * (1.f + load), coverage * (.72f + .20f * load), glm::vec3(rim_light - sun_side)),
            lane(1.38f, 1.f, lift_ * .55f, 0.f, glm::vec3(1.f))
        }};
    }

    bool drawable(glm::ivec2 cell) const {
        const auto& grid = surface_.levels[0];
        const auto x = cell.x, z = cell.y;
        const auto pair = GroundPair::choose(grid.at(x, z + 1).paint, grid.at(x + 1, z + 1).paint,
                                             grid.at(x, z).paint, grid.at(x + 1, z).paint);
        return pair.base != pair.overlay || !surface_.palette[pair.base].void_surface;
    }

    // The one-face path shares adjacent rows. Only sections straddling a
    // mesh edge need clipped polygons, and all still share the same draw.
    void project_section(const MarkRow& previous, const MarkRow& next) {
        const auto& grid = surface_.levels[0];
        const glm::vec2 size(grid.columns, grid.rows);
        const auto first = previous.front().xz;
        if (first.x >= 0 && first.y >= 0 && first.x < size.x && first.y < size.y) {
            const auto cell = glm::ivec2(first);
            const auto local = first - glm::vec2(cell);
            const GroundFace face{grid, cell, local.x + local.y > 1.f, snow_materials_};
            const auto contained = [&](const MarkPoint& point) { return face.contains(point.xz); };
            if (std::ranges::all_of(previous, contained) && std::ranges::all_of(next, contained)) {
                if (!drawable(cell)) {
                    projected_.reset();
                    return;
                }
                unsigned base = mesh.vertices.size();
                if (projected_ && projected_->cell == cell && projected_->upper == face.upper)
                    base = projected_->base;
                else
                    for (const auto& point : previous) face.project(mesh, point, surface_.step);
                const unsigned start = mesh.vertices.size();
                for (const auto& point : next) face.project(mesh, point, surface_.step);
                for (unsigned lane = 1; lane < mark_lanes; ++lane)
                    mesh.quad(base + lane - 1, base + lane, start + lane - 1, start + lane);
                projected_ = ProjectedRow{cell, face.upper, start};
                return;
            }
        }
        projected_.reset();

        for (unsigned lane = 1; lane < mark_lanes; ++lane) {
            const auto& a = previous[lane - 1];
            const auto& b = previous[lane];
            const auto& c = next[lane - 1];
            const auto& d = next[lane];
            const auto low = glm::min(glm::min(a.xz, b.xz), glm::min(c.xz, d.xz));
            const auto high = glm::max(glm::max(a.xz, b.xz), glm::max(c.xz, d.xz));
            if (high.x <= 0 || high.y <= 0 || low.x >= size.x || low.y >= size.y) continue;
            const auto begin = glm::ivec2(glm::max(low, glm::vec2(0)));
            const auto end = glm::ivec2(glm::min(high, size - 1.f));
            const std::array<MarkPoint, 4> band{a, b, d, c};
            const bool convex = signed_area(a.xz, b.xz, d.xz) >= 0.f && signed_area(b.xz, d.xz, c.xz) >= 0.f &&
                                signed_area(d.xz, c.xz, a.xz) >= 0.f && signed_area(c.xz, a.xz, b.xz) >= 0.f;
            for (int z = begin.y; z <= end.y; ++z) {
                for (int x = begin.x; x <= end.x; ++x) {
                    if (!drawable({x, z})) continue;
                    for (const bool upper : {false, true}) {
                        const GroundFace face{grid, {x, z}, upper, snow_materials_};
                        if (convex) project_polygon(mesh, face, band, surface_.step);
                        else {
                            // A tight bend can fold one side of a band.
                            const std::array<MarkPoint, 3> a_side{a, b, c}, b_side{c, b, d};
                            project_polygon(mesh, face, a_side, surface_.step);
                            project_polygon(mesh, face, b_side, surface_.step);
                        }
                    }
                }
            }
        }
    }
};

// Board and body strokes are kept in tick order and expire alike.
auto strokes_since(const auto& strokes, double oldest) {
    const auto first = std::ranges::lower_bound(strokes, oldest, {}, [](const auto& stroke) { return stroke.tick; });
    return std::ranges::subrange(first, strokes.end());
}

void press_recorded(PowderField& field, const auto& strokes, double tick, double through) {
    for (const auto& stroke : strokes_since(strokes, tick - PowderField::max_age_ticks)) {
        if (stroke.tick > through) break;
        field.press(stroke);
    }
}

// Every rider's body parts press as their own streams.
std::uint32_t next_body_stream() {
    static std::uint32_t riders = 0;
    return riders++ * body_parts;
}

void add_body_strokes(auto& strokes, std::span<const BodyImprint> imprints, double tick, std::uint32_t rider) {
    const auto flat = [](glm::vec3 p) { return glm::vec2(p.x, p.z); };
    for (const auto& imprint : imprints)
        strokes.push_back({.from_a = flat(imprint.from_a), .from_b = flat(imprint.from_b),
                           .to_a = flat(imprint.to_a), .to_b = flat(imprint.to_b),
                           .half_width = imprint.half_width, .depth = imprint.depth, .impact = imprint.impact,
                           .tick = tick, .stream = rider + unsigned(imprint.part)});
}
} // namespace

void ReplayMarks::load(const CourseSource& source, const Trajectory& recording, const GroundSurface* surface,
                       unsigned palette, bool wobble_snow, RecordedDeck deck) {
    const auto count = recording.points.size();
    if (count != recording.orientations.size())
        throw std::runtime_error("Comparison requires an original v5 replay");
    ground_ = surface != nullptr;
    strip_ = {};
    strokes_.clear();
    body_strokes_.clear();
    ends_.clear();
    ends_.reserve(count);
    const auto remember = [&](const TrackMesh& mesh) { ends_.push_back({unsigned(mesh.indices.size()), mesh.segments}); };
    const auto upload = [&](const TrackMesh& mesh, render::Material material, const char* name) {
        strip_.material = material;
        if (mesh.indices.empty()) return;
        strip_.mesh = source.renderer.createMesh({.vertices = mesh.vertices, .indices = mesh.indices, .debugName = name});
        if (!strip_.mesh) throw std::runtime_error("Cannot upload recorded trail");
    };

    if (surface) {
        PersistentTrail trail(source, *surface, count, wobble_snow);
        if (wobble_snow) strokes_.reserve(count);
        const auto rider = next_body_stream();
        for (std::size_t sample = 0; sample < count; ++sample) {
            if (const auto stroke = trail.append_recorded(source.grid, source.cover, recording, sample, deck))
                strokes_.push_back(*stroke);
            if (wobble_snow && deck.body)
                add_body_strokes(body_strokes_,
                                 body_imprints(deck.body->tick(sample), source.grid, source.cover).all(),
                                 double(sample), rider);
            remember(trail.mesh);
        }
        upload(trail.mesh, trail.material, "Recorded board marks");
        return;
    }

    TrackMesh trace;
    trace.reserve(count, 2);
    float distance = 0;
    for (std::size_t sample = 0; sample < count; ++sample) {
        const auto& p = recording.points[sample];
        const auto& previous = recording.points[sample ? sample - 1 : 0];
        const float step = glm::length(glm::vec3(p.x - previous.x, p.y - previous.y, p.z - previous.z));
        if (step >= 1e-5f || !sample) {
            const auto first = static_cast<unsigned>(trace.vertices.size());
            if (first && step <= 2.f) {
                trace.quad(first - 2, first - 1, first, first + 1);
                distance += step;
                ++trace.segments;
            }
            const auto& rotation = recording.orientations[sample];
            for (int side = 0; side < 2; ++side) {
                auto& vertex = trace.vertices.emplace_back();
                vertex.position = glm::vec3(p.x, p.y, p.z) + rotation[0] * (side ? .04f : -.04f);
                vertex.normal = -rotation[1];
                vertex.uv0 = {float(side), distance};
                vertex.color = 0xffffffffu;
            }
        }
        remember(trace);
    }
    auto material = ribbon_material();
    material.color = ghost_colors.at(palette);
    upload(trace, material, "Comparison trace");
}

void ReplayMarks::press(PowderField& field, double sample) const {
    press_recorded(field, strokes_, sample, sample);
    press_recorded(field, body_strokes_, sample, sample);
}

unsigned ReplayMarks::draw(render::IRenderer& renderer, double sample) const {
    if (!strip_.mesh || sample < 0) return 0;
    const auto current = static_cast<std::size_t>(sample);
    const auto end = ends_[std::min(current, ends_.size() - 1)];
    auto strip = strip_;
    if (strip.material.snowRibbon) strip.material.snowClock = float(sample);
    // Comparison ribbons show only the preceding three seconds. Ground marks
    // persist up to the seek point, independent of rendering frame rate.
    const auto begin = !ground_ && current > 300 ? ends_[std::min(current - 300, ends_.size() - 1)] : End{};
    strip.firstIndex = begin.indices;
    strip.indexCount = end.indices - begin.indices;
    if (strip.indexCount) renderer.draw(strip);
    return end.segments - begin.segments;
}

struct LiveSnow::Data {
    // At most one new section per 100 Hz tick. Recycle the oldest mesh
    // after 32,768 moving samples; standing still doesn't evict old tracks.
    static constexpr unsigned segments_per_chunk = 256, max_chunks = 128;
    const HeightField& grid;
    render::IRenderer& renderer;
    SnowCover cover;
    glm::vec2 half_extent;
    const bool wobble_snow; // the body meets the snow under this switch only
    std::optional<DeckSnowContact> support;
    std::optional<PersistentTrail> trail;
    std::optional<BoardEffects> effects;
    struct RiderMarks {
        RiderTrails trails;
        TrailPoseSampler poses;
        unsigned recovery_generation = 0;

        RiderMarks(const CourseSource& source, const CourseScene& scene, const PoseSampler& rig) : poses(rig) {
            trails.load(source, scene);
        }
    };
    std::optional<RiderMarks> rider_marks;
    std::vector<PersistentTrackChunk> chunks;
    unsigned active = 0, next = 0;
    bool dirty = false, emitting = true;
    unsigned remote_resets = 0, live_recoveries = 0;
    std::array<TrackPoint, landing_lookback> history{};
    std::size_t samples = 0, air_ticks = 0;
    // One sample at each end of the inclusive field lifetime. Only allocate
    // this ring for Wobble persistent tracks.
    static constexpr auto max_strokes = std::size_t(PowderField::max_age_ticks) + 1;
    std::vector<SnowStroke> strokes;
    std::size_t next_stroke = 0, processed_ticks = 0;

    // The rider's body in the snow, posed on every tick.
    BodySweep sweep;
    std::optional<RiderBodyTick> body;
    BodyImprints imprints;
    std::deque<BodyStroke> body_strokes; // the field's lifetime, oldest first
    std::uint32_t stream = next_body_stream();
    unsigned body_recoveries = 0;
    std::optional<RecordedBody> recorded_body; // while reviewing

    // Extend the immutable recording's mesh prefix only when first visiting
    // new samples. A seek changes only the last drawable chunk's range.
    struct ReviewMarks {
        struct End { unsigned chunks = 0, indices = 0, segments = 0; };
        const Trajectory* path = nullptr;
        RecordedDeck deck;
        std::vector<End> ends;
        std::vector<SnowStroke> strokes;
        double cursor = 0;
        End full_tail;
        std::vector<BodyStroke> body_strokes;
    };
    std::optional<ReviewMarks> review;

    Data(const CourseSource& source, const CourseScene& scene, BoardTracks tracks, bool spray, float wind,
         glm::vec2 board_half_extent, const PoseSampler* rider_trail_rig, PowderPlume::Detail detail)
        : grid(source.grid), renderer(source.renderer), cover(source.cover), half_extent(board_half_extent),
          wobble_snow(scene.wobble_snow) {
        if (tracks == BoardTracks::persistent) {
            trail.emplace(source, scene.ground_surface, segments_per_chunk + 1, scene.wobble_snow);
            if (scene.wobble_snow) strokes.reserve(max_strokes);
        }
        if (spray || tracks == BoardTracks::original)
            effects.emplace().load(source, scene, tracks == BoardTracks::original, spray, wind, half_extent,
                                   nullptr, detail);
        if (rider_trail_rig) rider_marks.emplace(source, scene, *rider_trail_rig);
    }

    bool wobble() const { return trail && trail->material.snowRibbon; }

    void set_body(const std::optional<BodyPose>& pose) {
        body = sweep.next(pose);
        imprints = body ? body_imprints(*body, grid, cover) : BodyImprints{};
    }

    // Queue this tick's imprints for the track field, at its newest tick.
    void press_body() {
        if (!wobble() || !processed_ticks) return;
        const auto tick = last_tick();
        while (!body_strokes.empty() && body_strokes.front().tick < tick - PowderField::max_age_ticks)
            body_strokes.pop_front();
        add_body_strokes(body_strokes, imprints.all(), tick, stream);
    }

    void reset_persistent() {
        active = next = 0;
        samples = air_ticks = 0;
        strokes.clear();
        body_strokes.clear();
        next_stroke = processed_ticks = 0;
        dirty = false;
        if (trail) trail->clear();
    }

    void seek_review(const ReviewFrame& frame, PoseSampler* rig = nullptr) {
        const auto& path = frame.path;
        if (!review || review->path != &path) {
            reset_persistent();
            review.emplace().path = &path;
            if (rig) review->deck = {rig, half_extent};
        }
        review->cursor = std::min(double(frame.cursor), double(path.points.size() - 1));
        const auto through = std::size_t(review->cursor);
        for (auto sample = review->ends.size(); sample <= through; ++sample) {
            const auto before = trail->mesh.segments;
            if (const auto stroke = trail->append_recorded(grid, cover, path, sample, review->deck))
                review->strokes.push_back(*stroke);
            if (recorded_body && wobble())
                add_body_strokes(review->body_strokes,
                                 body_imprints(recorded_body->tick(sample), grid, cover).all(),
                                 double(sample), stream);
            const auto& mesh = trail->mesh;
            dirty |= mesh.segments != before;
            ReviewMarks::End end = sample ? review->ends.back() : ReviewMarks::End{};
            if (mesh.segments) end = {next + 1, unsigned(mesh.indices.size()), mesh.segments};
            review->ends.push_back(end);
            if (trail->rows() == segments_per_chunk + 1) advance_chunk();
        }
    }

    void restore_review_tail() {
        if (!review || !review->full_tail.chunks) return;
        auto& full = review->full_tail;
        auto& tail = chunks[full.chunks - 1];
        tail.draw.indexCount = full.indices;
        tail.segments = full.segments;
        full = {};
    }

    void upload() {
        if (!dirty) return;
        restore_review_tail();
        if (next == chunks.size()) chunks.emplace_back();
        auto& part = chunks[next];
        const auto& [vertices, indices, segments] = trail->mesh;
        auto& draw = part.draw;
        if (!draw.mesh) {
            draw.material = trail->material;
            draw.mesh = renderer.createMesh({.vertices = vertices, .indices = indices, .dynamic = true,
                                             .debugName = "Live board track", .retainUpdates = true});
            if (!draw.mesh) throw std::runtime_error("Cannot upload live board track");
        } else renderer.updateMesh(draw.mesh, vertices, indices);
        draw.indexCount = indices.size();
        part.segments = segments;
        auto low = vertices.front().position, high = low;
        for (const auto& vertex : vertices) {
            low = glm::min(low, vertex.position);
            high = glm::max(high, vertex.position);
        }
        part.center = (low + high) * .5f;
        part.radius = glm::length(high - low) * .5f;
        active = std::max(active, next + 1);
        dirty = false;
    }

    void step_persistent(glm::vec3 position, const glm::mat3& basis, bool airborne, bool live_deck = false,
                         const glm::mat4* drawn_deck = nullptr) {
        if (!trail) return;
        const TrackPoint point{position.x, position.y, position.z};
        const auto& previous = samples ? history[(samples - 1) % landing_lookback] : point;
        auto& oldest = history[samples % landing_lookback];
        const bool landed = !airborne && air_ticks >= landing_lookback;
        const auto before = trail->mesh.segments;
        const auto tick = double(processed_ticks++);
        const auto stroke = live_deck
            ? trail->append_live_deck(grid, support, point, previous, basis, landed ? &oldest : nullptr, tick,
                                      half_extent, drawn_deck)
            : trail->append(grid, cover, point, previous, basis, airborne,
                            landed ? landing_impact(grid, point, previous, basis, &oldest) : 0, tick);
        if (stroke) {
            if (strokes.size() < max_strokes) strokes.push_back(*stroke);
            else strokes[next_stroke] = *stroke;
            next_stroke = (next_stroke + 1) % max_strokes;
        }
        dirty |= trail->mesh.segments != before;
        if (trail->rows() == segments_per_chunk + 1) advance_chunk();
        oldest = point;
        air_ticks = airborne ? air_ticks + 1 : 0;
        ++samples;
    }

    double last_tick() const { return processed_ticks ? double(processed_ticks - 1) : 0.; }

    void advance_chunk() {
        // Isolated contacts separated by jumps need not form any triangles.
        if (trail->mesh.segments) {
            upload();
            next = review ? next + 1 : (next + 1) % max_chunks;
        }
        trail->next_chunk();
    }

    void break_persistent_contact() {
        if (trail) trail->break_contact();
        samples = air_ticks = 0;
    }
};

LiveSnow::LiveSnow(const CourseSource& source, const CourseScene& scene, BoardTracks tracks, bool powder, float wind,
                   glm::vec2 board_half_extent, const PoseSampler* rider_trail_rig, PowderPlume::Detail detail)
    : data_(std::make_unique<Data>(source, scene, tracks, powder, wind, board_half_extent, rider_trail_rig, detail)) {}
LiveSnow::~LiveSnow() = default;

void LiveSnow::reset(const ReviewFrame* review, PoseSampler* review_rig) {
    auto& data = *data_;
    data.support.reset();
    data.review.reset();
    data.set_body(std::nullopt);
    data.recorded_body.reset();
    if (review && review_rig && data.wobble_snow) data.recorded_body.emplace(*review_rig, review->path, false, data.grid, data.half_extent);
    if (review && data.wobble()) data.seek_review(*review, review_rig);
    else data.reset_persistent();
    data.emitting = true;
    data.remote_resets = data.live_recoveries = data.body_recoveries = 0;
    if (data.effects) data.effects->reset();
    if (auto& marks = data.rider_marks) {
        marks->trails.reset();
        marks->poses.reset(false);
        marks->recovery_generation = 0;
    }
}

void LiveSnow::reposition() {
    auto& data = *data_;
    data.support.reset();
    data.set_body(std::nullopt);
    data.emitting = true;
    if (data.effects) data.effects->reposition();
    if (auto& marks = data.rider_marks) {
        marks->trails.reposition();
        marks->poses.reset(true);
    }
    if (data.review) data.review->cursor = 0;
    else data.break_persistent_contact();
}

void LiveSnow::step(LiveRide& ride) {
    const auto& frame = ride.frame();
    if (!data_->wobble() || frame.airborne || frame.falling) return step(ride, true);
    // Same previous translation and current orientation as the drawn player.
    // The solver skips skinning; clearance and settling only move the deck in Y.
    ride.draw_pose(std::nullopt);
    glm::mat4 world(frame.rotation);
    world[3] = glm::vec4(ride.draw_origin(), 1.f);
    const auto deck = world * ride.sampler().composed_deck();
    step(ride, true, &deck);
}

void LiveSnow::step(LiveRide& ride, bool visible, const glm::mat4* drawn_deck) {
    auto& data = *data_;
    if (data.body_recoveries != ride.recovery_count()) {
        data.body_recoveries = ride.recovery_count();
        data.set_body(std::nullopt); // a respawn sweeps nothing
    }
    std::optional<BodyPose> pose;
    if (data.wobble_snow && visible) {
        // A drawn deck was placed from the pose the caller has just drawn.
        if (!drawn_deck) ride.draw_pose(std::nullopt);
        glm::mat4 world(ride.frame().rotation);
        world[3] = glm::vec4(ride.draw_origin(), 1.f);
        pose = pose_body(ride.sampler(), world, data.half_extent, data.grid,
                         !ride.frame().airborne && !ride.frame().falling);
    }
    data.set_body(pose);
    if (auto& marks = data.rider_marks) {
        const auto generation = ride.recovery_count();
        if (marks->recovery_generation != generation) {
            marks->recovery_generation = generation;
            marks->trails.reposition();
        }
        if (marks->trails.sample_due())
            marks->trails.sample(data.grid, data.cover, marks->poses.live(ride));
    }
    // Persistent enhanced marks record the whole route, even off camera.
    if (data.trail && data.live_recoveries != ride.recovery_count()) {
        data.live_recoveries = ride.recovery_count();
        data.break_persistent_contact();
    }
    const auto& frame = ride.frame();
    if (data.wobble() || (data.effects && data.effects->powder_plume())) {
        const auto& board = ride.physics_board();
        const auto& m = board.rotation;
        const glm::mat3 axes{{m[0], m[3], m[6]}, {m[1], m[4], m[7]}, {m[2], m[5], m[8]}};
        const bool separated = frame.airborne || frame.falling;
        // Use one support solve for the trench, the powder launch and the visible board.
        data.support = separated ? std::nullopt :
            deck_snow_contact(data.grid, data.cover, board.position, axes, data.half_extent);
        data.step_persistent(board.position, axes, separated, true, drawn_deck);
    } else {
        data.step_persistent(frame.display_position(), frame.rotation, frame.airborne);
    }
    data.press_body();
    if (data.effects)
        data.effects->step(ride, data.cover, visible, data.support ? &*data.support : nullptr,
                           data.body ? &*data.body : nullptr, data.imprints.all());
}

const std::optional<RiderBodyTick>& LiveSnow::body() const { return data_->body; }
std::span<const BodyImprint> LiveSnow::imprints() const { return data_->imprints.all(); }
RecordedBody* LiveSnow::review_body() {
    return data_->recorded_body ? &*data_->recorded_body : nullptr;
}

std::optional<glm::vec2> LiveSnow::deck_support() const {
    if (!data_->support) return std::nullopt;
    const auto point = data_->support->point;
    return glm::vec2(point.x, point.z);
}

void LiveSnow::step_review(const PoseSampler& rig, const ReviewFrame& frame, bool reversing, float dispatch_time) {
    auto& data = *data_;
    // The recorded body is physically there even when the view cone hides it.
    data.imprints = {};
    data.body.reset();
    if (data.recorded_body) {
        const auto tick = std::min(std::size_t(replay_display_tick(frame.cursor)), frame.path.points.size() - 1);
        data.body = data.recorded_body->tick(tick);
        data.imprints = body_imprints(*data.body, data.grid, data.cover);
    }
    if (data.effects)
        data.effects->step_review(data.grid, data.cover, rig, frame, data.emitting, reversing, dispatch_time,
                                  data.recorded_body ? &*data.recorded_body : nullptr);
    if (auto& marks = data.rider_marks) {
        if (marks->trails.sample_due()) {
            if (reversing) marks->trails.reset();
            marks->trails.sample(data.grid, data.cover, marks->poses.review(frame));
        }
        if (frame.visible_before != frame.visible) marks->trails.set_visible(frame.visible);
    }
    // A reset reopens emitters but leaves the cone latch unchanged. Only
    // an actual subsequent cone transition can close them again.
    if (frame.visible_before != frame.visible) data.emitting = frame.visible;
    if (data.wobble()) data.seek_review(frame);
    else data.step_persistent(frame.origin, frame.basis, frame.airborne);
}

void LiveSnow::step_remote(const RemoteRider& remote, bool visible_before, PoseSampler& rig) {
    auto& data = *data_;
    if (data.remote_resets != remote.resets()) {
        data.remote_resets = remote.resets();
        reposition();
    }
    if (!remote.ready()) {
        data.set_body(std::nullopt);
        if (data.trail) ++data.processed_ticks;
        return;
    }
    const bool visible = remote.visible_for_presentation();
    std::optional<BodyPose> pose;
    if (data.wobble_snow && visible && remote.has_sample()) {
        // The same frame RiderModel draws (G 10082f76).
        rig.set_live_pose(remote.accepted_animation());
        glm::mat4 world(remote.geometry_basis());
        world[3] = glm::vec4(remote.body().position, 1.f);
        pose = pose_body(rig, world, data.half_extent, data.grid, !remote.airborne());
    }
    data.set_body(pose);
    if (data.effects)
        data.effects->step_remote(data.grid, data.cover, remote, visible_before && !visible,
                                  data.body ? &*data.body : nullptr, data.imprints.all());
    if (auto& marks = data.rider_marks) {
        if (marks->trails.sample_due()) {
            const auto pose = marks->poses.placed(remote.helpers_before(), remote.body().position,
                                                 remote.geometry_basis());
            marks->trails.sample(data.grid, data.cover, pose);
        }
        if (visible_before != visible) marks->trails.set_visible(visible);
    }
    if (data.trail) data.step_persistent(remote.body().position, remote.geometry_basis(), remote.airborne());
    data.press_body();
}

void LiveSnow::press(PowderField& field, double tick) const {
    const auto& data = *data_;
    if (data.review) {
        const auto through = std::min(tick, data.review->cursor);
        press_recorded(field, data.review->strokes, tick, through);
        press_recorded(field, data.review->body_strokes, tick, through);
        return;
    }
    const auto last = data.last_tick();
    const double oldest = last - PowderField::max_age_ticks, offset = tick - last;
    const auto press = [&](const auto& chronological) {
        for (auto stroke : strokes_since(chronological, oldest)) {
            stroke.tick += offset;
            field.press(stroke);
        }
    };
    // Board first, then body, as a recording and a review press them.
    const std::span<const SnowStroke> strokes(data.strokes);
    const auto first = strokes.size() == Data::max_strokes ? data.next_stroke : 0;
    press(strokes.subspan(first));
    press(strokes.first(first));
    press(data.body_strokes);
}

void LiveSnow::present() {
    if (data_->effects) data_->effects->present();
}

std::span<const PersistentTrackChunk> LiveSnow::prepare_tracks() {
    auto& data = *data_;
    data.restore_review_tail();
    data.upload();
    const auto end = data.review ? data.review->ends[std::size_t(data.review->cursor)] : Data::ReviewMarks::End{data.active};
    const auto chunks = std::span(data.chunks).first(end.chunks);
    if (data.review && !chunks.empty()) {
        auto& tail = chunks.back();
        if (tail.draw.indexCount != end.indices) {
            data.review->full_tail = {end.chunks, tail.draw.indexCount, tail.segments};
            tail.draw.indexCount = end.indices;
            tail.segments = end.segments;
        }
    }
    if (data.wobble()) {
        const auto clock = float(data.review ? data.review->cursor : data.last_tick());
        for (auto& chunk : chunks) chunk.draw.material.snowClock = clock;
    }
    return chunks;
}

PowderPlume* LiveSnow::powder_plume() {
    return data_->effects ? data_->effects->powder_plume() : nullptr;
}

unsigned LiveSnow::draw_board_trail() {
    return data_->effects ? data_->effects->draw_board_trail(data_->renderer) : 0;
}

RiderTrailStats LiveSnow::draw_rider_trails() {
    return data_->rider_marks ? data_->rider_marks->trails.draw(data_->renderer) : RiderTrailStats{};
}

BoardEffectStats LiveSnow::draw_effects(unsigned trail_segments) {
    return data_->effects ? data_->effects->draw(data_->renderer, trail_segments) : BoardEffectStats{};
}

void LiveSnow::count_drawn(BoardEffectStats& stats) const {
    if (data_->effects) data_->effects->count_drawn(stats);
}
} // namespace boarder
