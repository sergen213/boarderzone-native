#include "pose.hpp"
#include "board_config.hpp"
#include "bone_keys.hpp"
#include "bone_math.hpp"
#include "leg_correction.hpp"
#include "ride_legs.hpp"
#include "rider_config.hpp"
#include "ride_objects.hpp"
#include "media_reader.hpp"
#include "model_axes.hpp"
#include "recorded_rig.hpp"
#include "replay_clock.hpp"
#include "replay_transform.hpp"
#include "trajectory.hpp"
#include <array>
#include "surrender/hx.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <stdexcept>
#include <utility>
#include <vector>

namespace boarder {
namespace {
using nlohmann::json;
using glm::dquat;
using glm::dvec3;
using media::Sequence;
using media::Track;

json xyz(const dvec3& p) { return {p.x, p.y, p.z}; }

struct Transform {
    dquat rotation;
    dvec3 position;

    dvec3 apply(const dvec3& point) const { return position + rotation * point; }
    Transform compose(const Transform& child) const {
        return {glm::normalize(rotation * child.rotation), apply(child.position)};
    }
    static Transform blend(const Transform& a, const Transform& b, double fraction) {
        const auto weight = glm::dot(a.rotation, b.rotation) < 0 ? -fraction : fraction;
        return {glm::normalize(a.rotation * (1 - fraction) + b.rotation * weight),
                a.position * (1 - fraction) + b.position * fraction};
    }
    json describe(double scale) const {
        return {{"position", xyz(position * scale)},
                {"rotation_wxyz", {rotation.w, rotation.x, rotation.y, rotation.z}}};
    }
};

Transform decode(const media::Key& key) {
    const auto& [x, y, z, tx, ty, tz] = key.transform;
    const auto q = glm::angleAxis(double(z), dvec3(0, 0, 1)) * glm::angleAxis(double(y), dvec3(0, 1, 0)) *
                   glm::angleAxis(double(x), dvec3(1, 0, 0));
    return {q, {tx, ty, tz}};
}

struct Sample {
    double time;
    std::uint32_t first;
    double fraction;
    double start, end;

    static Transform interpolate(const Transform& a, const Transform& b, double fraction) {
        if (fraction == 0) return a;
        if (fraction == 1) return b;
        return Transform::blend(a, b, fraction);
    }
};

Sample locate(const Sequence& animation, const Sample& current, double requested) {
    if (!std::isfinite(requested)) throw std::runtime_error("Pose time must be finite");
    const double time = std::clamp(requested, 0.0, double(animation.duration));
    if (time == current.time) return current;
    if (current.time >= 0 && time >= current.start && time < current.end)
        return {time, current.first, (time - current.start) / (current.end - current.start), current.start, current.end};

    // read_skl has checked that every track uses the same increasing times.
    const auto& reference = animation.tracks.front();
    std::uint32_t first = 0, last = animation.keys_per_bone - 1;
    if (current.time >= 0 && time >= current.end && current.first + 1 < last) {
        first = current.first + 1;
        const double end = reference.key(first + 1).time;
        if (time < end) return {time, first, (time - current.end) / (end - current.end), current.end, end};
    }
    while (last - first > 1) {
        const auto mid = first + (last - first) / 2;
        if (reference.key(mid).time <= time) first = mid;
        else last = mid;
    }
    const double start = reference.key(first).time;
    const double end = reference.key(last).time;
    return {time, first, (time - start) / (end - start), start, end};
}

struct Bone {
    Track track;
    std::string name, parent;
    int parent_index;
    Transform start, end, local, global;

    // The output skeleton of a replay has no SKL keys of its own. Reuse
    // their storage for the two adjacent records, also when seeking backward.
    Transform& replay_key(std::size_t index) { return index % 2 == 0 ? start : end; }
};

using BoneIndices = std::map<std::string_view, std::uint32_t, media::BoneNameLess>;

// Share of a part's skin inside its capsule radius: the capsule surface runs
// through the outer skin without growing to hair, straps and loose cloth.
constexpr double body_fit_quantile = .75;

void each_track(const Sequence& hierarchy, const Sequence& animation, const BoneIndices& indices, auto bind) {
    if (&hierarchy == &animation) {
        for (std::size_t i = 0; i < hierarchy.tracks.size(); ++i)
            bind(i, hierarchy.tracks[i], hierarchy.tracks[i]);
        return;
    }
    if (hierarchy.tracks.size() != animation.tracks.size())
        throw std::runtime_error("SKL bone count differs from player hierarchy");
    // BNI 10001517 resolves clip names in the hierarchy, not the reverse.
    std::vector<const Track*> tracks(hierarchy.tracks.size());
    for (const auto& track : animation.tracks) {
        const auto match = indices.find(track.name);
        if (match == indices.end())
            throw std::runtime_error("Missing hierarchy bone: " + std::string(track.name));
        tracks[match->second] = &track;
    }
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        const auto& bone = hierarchy.tracks[i];
        if (!tracks[i]) throw std::runtime_error("Missing animation track: " + std::string(bone.name));
        bind(i, bone, *tracks[i]);
    }
}

void bind_tracks(const Sequence& hierarchy, const Sequence& animation, const BoneIndices& indices,
                 std::vector<Bone>& bones) {
    bones.reserve(hierarchy.tracks.size());
    each_track(hierarchy, animation, indices, [&](std::size_t, const Track& bone, const Track& track) {
        const int parent = bone.root ? -1 : static_cast<int>(indices.at(bone.parent));
        // BNI 10004cf0 exposes the hierarchy spelling, not the clip's.
        bones.push_back({track, std::string(bone.name), std::string(bone.parent), parent, {}, {}, {}, {}});
    });
}

// G 1008dc40 seeds the raw information skin, not the published board.
constexpr ReplayClip neutral_helper_clip{0, .5f}; // canting_down0
constexpr ReplayAnimation neutral_helper_pose = [] {
    ReplayAnimation pose{};
    pose.pose.first.first = neutral_helper_clip;
    return pose;
}();

// Both live and recorded poses blend local transforms, not vertices. Hold the source strings
// in stable storage: the bound SKL tracks are views into those buffers.
class BlendedPoses {
    struct Clip {
        std::string source;
        float duration, current = -1;
        std::vector<RiderChannel> channels;
        std::vector<bone::Transform> values;

        Clip(const fs::path& file, const Sequence& hierarchy, const BoneIndices& indices,
             std::span<const std::size_t> animated)
            : source(media::media_bytes(file)), values(animated.size()) {
            const auto sequence = media::read_skl(source);
            if (sequence.keys_per_bone < 2) throw std::runtime_error("Expected multiple replay clip keys");
            duration = sequence.duration;
            channels.reserve(values.size());
            each_track(hierarchy, sequence, indices, [&](std::size_t i, const Track& node, const Track& track) {
                if (channels.size() < animated.size() && i == animated[channels.size()])
                    channels.emplace_back(track, sequence.keys_per_bone, node.root);
            });
        }
    };
    struct ClipSource {
        const Installation& game;
        const Sequence& hierarchy;
        const BoneIndices& indices;
        RiderSequences sequences;
        std::size_t bytes = 0;
    };
    std::optional<ClipSource> source_;
    std::map<std::uint32_t, Clip> clips_;

    Clip& bind(ReplayClip leaf) {
        if (const auto it = clips_.find(leaf.index); it != clips_.end()) return it->second;
        const auto handle = leaf.handle();
        if (!source_) throw std::runtime_error("Missing animation handle: " + std::string(handle));
        auto& source = *source_;
        const auto entry = source.sequences.find(handle);
        if (entry == source.sequences.end()) throw std::runtime_error("Missing animation handle: " + std::string(handle));
        const auto& file = source.game.require(entry->second.filename);
        const auto size = fs::file_size(file);
        if (size > 64 * 1024 * 1024 - source.bytes) throw std::runtime_error("Oversized replay clip set");
        auto& clip = clips_.try_emplace(leaf.index, file, source.hierarchy, source.indices, animated_).first->second;
        source.bytes += size;
        return clip;
    }

    std::span<const bone::Transform> evaluate(ReplayClip leaf) {
        auto& clip = bind(leaf);
        // BNI 10002e24 rounds phase * header duration before clamping.
        const float time = std::clamp(leaf.seconds(clip.duration), 0.f, clip.duration);
        if (time != clip.current) {
            for (std::size_t i = 0; i < clip.channels.size(); ++i)
                clip.values[i] = clip.channels[i].sample(time);
            clip.current = time;
        }
        return clip.values;
    }

    std::vector<std::size_t> animated_;
    std::vector<bone::Transform> work_, pair_, output_;
    void evaluate_pair(const ReplayBlend<ReplayClip>& mix, std::span<bone::Transform> out) {
        if (mix.second_weight == 0 || mix.second_weight == 1) {
            const auto keys = evaluate(mix.second_weight == 0 ? mix.first : mix.second);
            for (std::size_t i = 0; i < keys.size(); ++i) out[animated_[i]] = keys[i];
            return;
        }
        auto a = evaluate(mix.first);
        if (mix.first.index == mix.second.index && mix.first.phase != mix.second.phase) {
            std::ranges::copy(a, work_.begin());
            a = work_;
        }
        const auto b = evaluate(mix.second);
        for (std::size_t i = 0; i < a.size(); ++i)
            out[animated_[i]] = bone::blend(a[i], b[i], mix.second_weight);
    }

    static Transform display_key(const bone::Transform& key, bool root) {
        // The display skin and IK use authored axes. Undo the game root
        // rotation here; the rider draw applies it once to the whole model.
        constexpr dquat to_skeleton(.5, -.5, .5, -.5);
        auto orientation = glm::normalize(dquat(key.rotation));
        if (root) orientation = to_skeleton * orientation;
        return {orientation, dvec3(key.position)};
    }

    void display_keys(const ReplayAnimation& animation, std::vector<Bone>& bones, auto destination) {
        const auto values = local_keys(animation);
        for (const auto i : animated_)
            destination(bones[i]) = display_key(values[i], bones[i].parent_index < 0);
    }

    std::array<std::size_t, 2> cached_;
    void prepare(std::size_t index, std::vector<Bone>& bones) {
        auto& cached = cached_[index % 2];
        if (cached == index) return;
        display_keys(records[index], bones, [&](Bone& node) -> Transform& { return node.replay_key(index); });
        cached = index;
    }

    std::vector<ReplayAnimation> owned_records_;

public:
    std::span<const ReplayAnimation> records;
    BlendedPoses(const Installation& game, std::vector<ReplayAnimation> animations,
                 const Sequence& hierarchy, const BoneIndices& indices, const Settings& rig,
                 std::vector<std::size_t> animated, std::vector<Bone>& bones, bool replay_effects)
        : source_(ClipSource{game, hierarchy, indices, rider_sequences(rig)}),
          animated_(std::move(animated)), pair_(bones.size()), output_(bones.size()),
          owned_records_(std::move(animations)), records(owned_records_) {
        // BNI leaves masked destinations untouched. Its stock leaves are
        // unused; give those slots a defined local transform for inspection.
        for (std::size_t i = 0; i < bones.size(); ++i) {
            if (animated_[i] == i) continue;
            const auto& track = hierarchy.tracks[i];
            auto& key = output_[i];
            key = bone::decode(track.key(0));
            if (track.root) bone::rotate_root(key);
            bones[i].local = display_key(key, track.root);
        }
        std::erase(animated_, bones.size());
        work_.resize(animated_.size());
        cached_.fill(records.size());
        for (const auto& record : records) {
            const auto load = [&](const auto& blend) {
                if (blend.second_weight != 1) bind(blend.first);
                if (blend.second_weight != 0) bind(blend.second);
            };
            if (record.pose.second_weight != 1) load(record.pose.first);
            if (record.pose.second_weight != 0) load(record.pose.second);
        }
        // Reset can require a clip that appears in none of the DAT records.
        // Named pose previews need only the clips actually used by the DAT.
        if (replay_effects && source_->sequences.contains(neutral_helper_clip.handle())) bind(neutral_helper_clip);
        if (!records.empty()) source_.reset();
    }

    void set_review_records(std::span<const ReplayAnimation> borrowed) {
        records = borrowed.empty() ? std::span<const ReplayAnimation>(owned_records_) : borrowed;
        cached_.fill(std::size_t(-1));
    }

    std::span<const bone::Transform> local_keys(const ReplayAnimation& animation) {
        const auto& mix = animation.pose;
        evaluate_pair(mix.second_weight == 1 ? mix.second : mix.first, output_);
        if (mix.second_weight != 0 && mix.second_weight != 1) {
            evaluate_pair(mix.second, pair_);
            for (const auto i : animated_)
                output_[i] = bone::blend(output_[i], pair_[i], mix.second_weight);
        }
        return output_;
    }

    void sample_live(const ReplayAnimation& animation, std::vector<Bone>& bones) {
        display_keys(animation, bones, [](Bone& node) -> Transform& { return node.local; });
    }

    Sample frame_at(double seconds, bool smooth) const {
        if (!std::isfinite(seconds)) throw std::runtime_error("Pose time must be finite");
        const double last = double(records.size() - 1);
        double ticks = std::min(last, std::clamp(seconds, 0.0, last / 100.0) * 100);
        ticks = smooth ? replay_display_tick(ticks) : std::floor(ticks + 1e-9);
        const auto first = static_cast<std::uint32_t>(ticks);
        return {ticks / 100.0, first, ticks - first, 0, 0};
    }

    void sample(ReplayPair frame, std::vector<Bone>& bones) {
        // G 1008dcfe..1008dddc: zero weight or a stance switch selects the
        // next tree. A nonzero matching-stance blend includes weight one.
        prepare(frame.next, bones);
        if (frame.fraction == 0 || records[frame.current].flip_output_z != records[frame.next].flip_output_z) {
            for (const auto i : animated_) bones[i].local = bones[i].replay_key(frame.next);
            return;
        }
        prepare(frame.current, bones);
        for (const auto i : animated_) {
            auto& bone = bones[i];
            bone.local = Transform::blend(bone.replay_key(frame.current), bone.replay_key(frame.next), frame.fraction);
        }
    }
};

// Decode only the selected SKN parts. Substitute hierarchy indices once,
// rather than parsing binary records and looking up bone names per frame.
const media::SkinPart& skin_part(const media::Skin& skin, std::string_view name) {
    const auto part = std::ranges::find(skin.parts, name, &media::SkinPart::name);
    if (part == skin.parts.end()) throw std::runtime_error("Missing SKN part: " + std::string(name));
    return *part;
}

std::vector<media::Influence> bind_influences(const media::Skin& skin, const media::SkinPart& part,
                                             const BoneIndices& indices, bool helper) {
    std::vector<media::Influence> influences;
    if (!helper || part.vertices == 1) influences.reserve(part.influences);
    for (std::uint32_t i = 0; i < part.influences; ++i) {
        auto record = part.influence(i);
        // G 1007c93f takes only records for vertex zero. A visible skin
        // instead uses all vertices; the SKN reader orders them by index.
        if (helper && record.vertex != 0) break;
        const auto bone = skin.bones[record.bone];
        const auto match = indices.find(bone);
        // Stock tables include unused Dummy03/04/05 entries; only
        // the bones referenced by an influence need to exist.
        if (match == indices.end()) throw std::runtime_error("Missing skin bone: " + std::string(bone));
        record.bone = match->second;
        influences.push_back(record);
    }
    return influences;
}

struct BoundPart {
    std::vector<media::Influence> influences;
    std::vector<dvec3> positions;

    void bind(const media::Skin& skin, std::string_view name, const BoneIndices& indices, bool helper = false) {
        const auto& part = skin_part(skin, name);
        positions.resize(helper ? 1 : part.vertices);
        influences = bind_influences(skin, part, indices, helper);
    }

    void evaluate(const std::vector<Bone>& bones, double scale) {
        dvec3 position(0);
        std::uint32_t index = 0;
        for (const auto& [bone, offset, weight, vertex] : influences) {
            if (vertex != index) {
                positions[index] = position * scale;
                index = vertex;
                position = dvec3(0);
            }
            position += bones[bone].global.apply({offset[0], offset[1], offset[2]}) * double(weight);
        }
        positions[index] = position * scale;
    }
};

struct InfoPoint {
    std::string name;
    BoundPart part;
};

// Keep the validated SKN views and their backing bytes together until the
// rider is gone. Only requested camera/shadow points need decoded influences.
struct InfoSkin {
    std::string bytes;
    media::Skin skin;
};

// G 10012818..10012919 caches the four info-skin handles, not SKL joints.
constexpr std::array<std::string_view, 4> head_handles{
    "point_head", "point_lshoulder", "point_rshoulder", "point_spine3"
};
using HeadBindings = std::array<unsigned, head_handles.size()>;

template<class JointAt>
glm::vec3 info_skin_point(std::span<const media::Influence> influences, float scale, const JointAt& joint_at) {
    glm::vec3 result(0);
    for (const auto& [index, offset, weight, vertex] : influences) {
        const auto& joint = joint_at(index);
        const auto displacement = glm::vec3(offset[0], offset[1], offset[2]) * scale;
        const auto position = glm::vec3(glm::dmat3(joint.basis) * dvec3(displacement) +
                                         dvec3(joint.position * scale));
        result = glm::vec3(dvec3(position) * double(weight) + dvec3(result));
    }
    return result;
}

struct RawPose {
    std::span<const bone::Frame> joints;
    float scale;
    bool flip_z;

    glm::vec3 reflected(glm::vec3 point) const {
        if (flip_z) point.z = -point.z;
        return point;
    }

    glm::vec3 foot(unsigned index) const { return reflected(joints[index].position * scale); }

    glm::vec3 helper(std::span<const media::Influence> influences) const {
        return reflected(info_skin_point(influences, scale, [&](unsigned index) -> const bone::Frame& {
            return joints[index];
        }));
    }
};

json describe_skin(const RiderSkin& skin, const BoundPart& part) {
    auto positions = json::array();
    dvec3 lower = part.positions.front(), upper = lower;
    for (const auto& p : part.positions) {
        lower = glm::min(lower, p);
        upper = glm::max(upper, p);
        positions.push_back(xyz(p));
    }
    return {{"level", skin.slot}, {"skin_file", skin.skin_file}, {"name", skin.skin_name}, {"vertices", skin.vertices},
            {"influences", part.influences.size()}, {"bounds", {{"min", xyz(lower)}, {"max", xyz(upper)}}},
            {"positions", std::move(positions)}};
}

// HTL dispatches each assignment to a registered field in file order.
std::string skin_setting(const Settings& settings, std::string_view name) {
    std::string value = "not_defined";
    for (const auto& field : settings)
        if (field.name == name) value = text(field);
    return value;
}

std::vector<RiderSkin> skin_levels(const Settings& settings, bool all) {
    const auto& skin = block(settings, "skin");
    constexpr std::string_view missing = "not_defined";
    // SKN-only diagnostic rigs have no HX fields and may specify just a
    // single unsuffixed part. Renderable rigs register only paired names.
    const auto has = [&](std::string_view name) {
        return std::ranges::contains(skin, name, &Setting::name);
    };
    bool has_mesh = has("mesh_file") || has("skin_mesh_name");
    bool numbered = false;
    for (unsigned slot = 0; slot < 5; ++slot) {
        const auto suffix = "_lod" + std::to_string(slot);
        has_mesh = has_mesh || has("mesh_file" + suffix) || has("skin_mesh_name" + suffix);
        numbered = numbered || has("skin_name" + suffix);
    }
    const bool single = !numbered;
    std::vector<RiderSkin> result;
    result.reserve(all && !single ? 5 : 1);
    for (unsigned slot = 0; slot < (single ? 1u : 5u); ++slot) {
        const auto suffix = single ? std::string{} : "_lod" + std::to_string(slot);
        auto name = skin_setting(skin, "skin_name" + suffix);
        if (name == missing) continue;
        auto mesh_name = skin_setting(skin, "skin_mesh_name" + suffix);
        if (has_mesh && mesh_name == missing) continue;

        // G 1008cdec..1008cecb: a partial file override replaces neither file.
        auto file = skin_setting(skin, "skin_file" + suffix);
        auto mesh_file = skin_setting(skin, "mesh_file" + suffix);
        if (!single && (file == missing || (has_mesh && mesh_file == missing))) {
            file = skin_setting(skin, "skin_file");
            if (has_mesh) mesh_file = skin_setting(skin, "mesh_file");
        }
        result.push_back({slot, has_mesh ? resource_key(mesh_file) : std::string{},
                          has_mesh ? std::move(mesh_name) : std::string{},
                          rider_number(skin, "visible_pixel_radius" + suffix, .5f), 0,
                          resource_key(file), std::move(name)});
        if (!all) break;
    }
    if (result.empty()) throw std::runtime_error("No rider skin levels configured");
    return result;
}

std::vector<BoundPart> bind_skins(const Installation& game, std::span<RiderSkin> skins, const BoneIndices& indices) {
    std::vector<BoundPart> parts(skins.size());
    for (unsigned i = 0; i < skins.size(); ++i) {
        if (skins[i].vertices) continue; // already bound from a shared file
        const auto bytes = media::media_bytes(game.require(skins[i].skin_file));
        const auto data = media::read_skn(bytes);
        for (unsigned j = i; j < skins.size(); ++j) {
            if (skins[j].skin_file != skins[i].skin_file) continue;
            parts[j].bind(data, skins[j].skin_name, indices);
            skins[j].vertices = parts[j].positions.size();
        }
    }
    return parts;
}

dvec3 unit(const dvec3& value) {
    const auto length = glm::length(value);
    if (!(length > 0)) throw std::runtime_error("Degenerate board attachment triangle");
    return value / length;
}

} // namespace

struct PoseSampler::Data {
    std::string character, clip, skeleton, info_skin;
    Settings mesh;
    // G 1008ff20: a fresh character starts with its own placement.
    double scale = .01f;
    dvec3 offset{0}, board_scale{1};
    std::string shadow_file = "testdata/bone_shadow_points";

    // Track views refer to this string throughout the sampler's lifetime.
    std::string source;
    Sequence animation;
    BoneIndices indices;
    std::unique_ptr<BlendedPoses> blends;
    std::optional<LegCorrection> leg_correction;
    std::vector<Bone> bones;
    std::vector<RiderSkin> skins;
    std::vector<BoundPart> levels;
    std::vector<InfoPoint> helpers;
    BoundPart *left, *right, *triangle;
    // A snow capsule between two bone-local points, fitted on first use.
    struct BodyBone {
        unsigned from_bone = 0, to_bone = 0;
        dvec3 from{0}, to{0}; // unscaled skeleton units
        float radius = 0;     // metres
    };
    std::optional<std::array<BodyBone, body_parts>> body;
    std::optional<InfoSkin> pending;
    std::optional<HeadBindings> head_bindings;
    std::vector<bone::Frame> raw;
    struct RecordedContacts {
        std::optional<std::size_t> helper_record;
        RideLegPose feet;
    };
    std::optional<RecordedContacts> recorded_contacts;
    unsigned left_foot = 0, right_foot = 0;
    glm::dmat4 attachment{1};
    Sample current{-1, 0, 0, 0, 0};
    std::optional<ReplayPair> current_replay;
    unsigned evaluated_levels = 0;
    bool flip_z = false, suppress_root = false;

    Data(const Installation& game, std::string_view player_config, std::string_view animation_file,
         bool inspect_all, std::vector<ReplayAnimation> animations = {}, const ReplayAnimation* initial = nullptr)
        : character(resource_key(player_config)),
          clip(initial || !animations.empty() ? std::string{} : resource_key(animation_file)) {
        const auto players = read_settings(game.require("data/characters/player_types.txt"));
        const auto player = std::ranges::find_if(players, [&](const Setting& entry) {
            return entry.name == "player" && resource_key(text(entry.children, "player_config_file")) == character;
        });
        if (player == players.end()) throw std::runtime_error("Unknown player configuration: " + character);
        for (const auto& field : read_settings(game.require(character))) {
            if (field.name == "uniform_scale") scale = number(field);
            else if (field.name == "board_offset") offset = vector3(field);
            else if (field.name == "board_scale") board_scale = vector3(field);
            else if (field.name == "shadow_file") shadow_file = text(field);
        }
        if (scale <= 0) throw std::runtime_error("Invalid player uniform scale");

        const auto rig = read_settings(game.require(text(player->children, "bone_config_file")));
        const auto& config = block(rig, "bone_config");
        skeleton = resource_key(text(config, "def_skl"));
        const bool blended = initial || !animations.empty() || clip.ends_with(".dat");
        source = media::media_bytes(game.require(blended ? skeleton : clip));
        animation = media::read_skl(source);
        if (animation.keys_per_bone < 2) throw std::runtime_error("SKL sequence needs at least two frames");
        const bool separate_hierarchy = !blended && skeleton != clip;
        const auto hierarchy_bytes = separate_hierarchy ? media::media_bytes(game.require(skeleton)) : std::string{};
        const auto hierarchy_file = separate_hierarchy ? media::read_skl(hierarchy_bytes) : Sequence{};
        const auto& hierarchy = separate_hierarchy ? hierarchy_file : animation;
        // Bone_Index scans in file order, even if a later entry matches verbatim.
        for (std::uint32_t i = 0; i < hierarchy.tracks.size(); ++i)
            indices.try_emplace(hierarchy.tracks[i].name, i);
        bind_tracks(hierarchy, animation, indices, bones);

        mesh = read_settings(game.require(text(player->children, "mesh_config_file")));
        skins = skin_levels(mesh, inspect_all || initial || !animations.empty());
        levels = bind_skins(game, skins, indices);
        info_skin = text(config, "info_skin");
        pending.emplace();
        pending->bytes = media::media_bytes(game.require(info_skin));
        pending->skin = media::read_skn(pending->bytes);
        const auto& entries = block(rig, "info_skin");
        helpers.reserve(entries.size());
        for (const auto& entry : entries) {
            if (entry.name != "skin_point") continue;
            auto name = text(entry.children, "handle");
            const bool display = inspect_all || name == "point_lfoot" || name == "point_rfoot" ||
                                 name == "point_board_triangle";
            auto& point = helpers.emplace_back(std::move(name), BoundPart{});
            if (display) point.part.bind(pending->skin, point.name, indices, true);
        }
        const auto point = [&](std::string_view name) {
            const auto it = std::ranges::find(helpers, name, &InfoPoint::name);
            if (it == helpers.end()) throw std::runtime_error("Missing board helper: " + std::string(name));
            return &it->part;
        };
        left = point("point_lfoot");
        right = point("point_rfoot");
        triangle = point("point_board_triangle");
        if (blended) {
            const bool replay_effects = !animations.empty();
            if (!initial && animations.empty()) animations = read_replay_animations(game.require(clip));
            // Leg correction is separate from the BNI resource imports.
            std::map<std::string_view, std::uint32_t> joints;
            for (std::uint32_t i = 0; i < hierarchy.tracks.size(); ++i)
                joints.emplace(hierarchy.tracks[i].name, i);
            leg_correction = bind_leg_correction(joints, scale);
            if (leg_correction) {
                left_foot = joints.at("Bip01 L Foot");
                right_foot = joints.at("Bip01 R Foot");
            }
            blends = std::make_unique<BlendedPoses>(game, std::move(animations), hierarchy, indices, rig,
                                                   animated_bones(), bones, replay_effects);
            if (initial) set_live_pose(*initial);
        } else {
            // A separate hierarchy's names borrow the constructor's input bytes.
            indices.clear();
        }
        if (!blended || inspect_all) pending.reset();
    }

    std::vector<std::size_t> animated_bones() const {
        // BNI 10004918..10004948 masks all slots that are not parents.
        const auto masked = bones.size();
        std::vector<std::size_t> animated(bones.size(), masked);
        for (const auto& bone : bones)
            if (bone.parent_index >= 0) animated[bone.parent_index] = bone.parent_index;

        // Stock SKNs never reference their masked ends. Keep animating a
        // terminal bone that a custom rig uses for skinning or gameplay.
        const auto retain = [&](std::span<const media::Influence> influences) {
            for (const auto& influence : influences)
                if (influence.weight != 0) animated[influence.bone] = influence.bone;
        };
        for (const auto& part : levels) retain(part.influences);
        for (const auto& helper : helpers) {
            if (!helper.part.influences.empty()) {
                retain(helper.part.influences);
                continue;
            }
            // Discover usage without forcing deferred helper binding or its
            // validation before any consumer requests the point.
            const auto& skin = pending->skin;
            const auto part = std::ranges::find(skin.parts, std::string_view(helper.name), &media::SkinPart::name);
            if (part == skin.parts.end()) continue;
            for (std::uint32_t i = 0; i < part->influences; ++i) {
                const auto influence = part->influence(i);
                if (influence.vertex != 0) break;
                if (influence.weight == 0) continue;
                const auto bone = indices.find(skin.bones[influence.bone]);
                if (bone != indices.end()) animated[bone->second] = bone->second;
            }
        }
        if (leg_correction) {
            animated[left_foot] = left_foot;
            animated[right_foot] = right_foot;
        }
        return animated;
    }

    bool live() const { return blends && blends->records.empty(); }

    void set_review_records(std::span<const ReplayAnimation> poses) {
        blends->set_review_records(poses);
        current_replay.reset();
        recorded_contacts.reset();
    }

    double duration() const { return blends ? blends->records.size() / 100.0 : animation.duration; }

    void sample(double seconds, bool smooth_replay) {
        if (blends) {
            if (live()) throw std::logic_error("Live poses have no playback timeline");
            const auto next = blends->frame_at(seconds, smooth_replay);
            sample_replay({next.first, next.first + (next.fraction != 0), float(next.fraction)});
            current = next;
            return;
        }
        const auto next = locate(animation, current, seconds);
        if (next.time == current.time) return;
        for (auto& bone : bones) {
            if (current.time < 0 || current.first != next.first) {
                bone.start = current.time >= 0 && current.first + 1 == next.first
                    ? bone.end : decode(bone.track.key(next.first));
                bone.end = decode(bone.track.key(next.first + 1));
            }
            bone.local = Sample::interpolate(bone.start, bone.end, next.fraction);
        }
        current.time = -1; // A rejected attachment must not leave a valid cache key.
        compose();
        current = next;
    }

    bool has_sampled_replay(ReplayPair frame) const {
        return current_replay && current_replay->current == frame.current && current_replay->next == frame.next &&
               current_replay->fraction == frame.fraction;
    }

    void sample_replay(ReplayPair frame) {
        if (!blends || live()) throw std::logic_error("Expected a recorded pose sampler");
        if (has_sampled_replay(frame)) return;
        current_replay.reset();
        blends->sample(frame, bones);
        compose(blends->records, frame);
        current_replay = frame;
    }

    void set_live_pose(const ReplayAnimation& frame) {
        if (!live()) throw std::logic_error("Expected a live pose sampler");
        blends->sample_live(frame, bones);
        compose({&frame, 1});
    }

    std::span<const media::Influence> influences(unsigned index) {
        auto& point = helpers.at(index);
        auto& bound = point.part.influences;
        if (bound.empty())
            bound = bind_influences(pending->skin, skin_part(pending->skin, point.name), indices, true);
        return bound;
    }

    // G 1008d9e8..1008da0d evaluates the info skin before leg correction.
    // Only the scratch hierarchy changes; the displayed bones and skin stay valid.
    RawPose sample_raw(const ReplayAnimation& animation) {
        const auto keys = blends->local_keys(animation);
        raw.resize(keys.size());
        for (std::size_t i = 0; i < keys.size(); ++i) {
            const auto parent = bones[i].parent_index;
            raw[i] = parent < 0 ? bone::root_frame(keys[i]) : bone::compose(raw[parent], keys[i]);
        }
        return {raw, float(scale), animation.flip_output_z};
    }

    RideLegPose board_helpers(const RawPose& pose) const {
        return {{}, {}, pose.helper(left->influences), pose.helper(right->influences),
                pose.helper(triangle->influences)};
    }

    void evaluate_helpers(std::span<const ReplayAnimation> frames, ReplayPair frame) {
        for (auto& bone : bones) {
            if (bone.parent_index < 0) {
                bone.global = bone.local;
                // G 1008d39c constructs rider frames with root suppression.
                // BNI 1000341d zeros the global offset, not the stored key.
                if (blends || suppress_root) bone.global.position = dvec3(0);
            } else bone.global = bones[bone.parent_index].global.compose(bone.local);
        }
        if (leg_correction && !frames.empty()) leg_correction->apply(bones, frames, frame.current, frame.fraction);
        left->evaluate(bones, scale);
        right->evaluate(bones, scale);
        triangle->evaluate(bones, scale);
    }

    void compose(std::span<const ReplayAnimation> frames = {}, ReplayPair frame = {}) {
        evaluate_helpers(frames, frame);

        // Direction reversal off. The player's offset is expressed in
        // board axes, not bone units, and must not be scaled a second time.
        const auto& l = left->positions.front();
        const auto& r = right->positions.front();
        const auto z = unit(l - r);
        const auto y = unit(glm::cross(r - triangle->positions.front(), z));
        const auto x = glm::cross(y, z);
        const auto origin = (l + r) * 0.5 + x * offset.x + y * offset.y + z * offset.z;
        attachment = {glm::dvec4(x, 0), glm::dvec4(y, 0), glm::dvec4(z, 0), glm::dvec4(origin, 1)};
        flip_z = !frames.empty() && frames[frame.next].flip_output_z;
        evaluated_levels = 0;
    }

    const BoundPart& evaluate(unsigned level) {
        auto& part = levels.at(level);
        const unsigned bit = 1u << level;
        if (!(evaluated_levels & bit)) {
            part.evaluate(bones, scale);
            evaluated_levels |= bit;
        }
        return part;
    }

    // Capsule axes follow the joints; radii and the ends of head and hands
    // come from the finest skin, so every character fits its own body.
    void fit_body() {
        auto& parts = body.emplace();
        if (levels.empty()) return;
        std::vector<Transform> rest;
        rest.reserve(bones.size());
        for (const auto& bone : bones) {
            const auto local = decode(bone.track.key(0));
            rest.push_back(bone.parent_index < 0 ? local : rest[bone.parent_index].compose(local));
        }
        const auto joint = [&](std::string_view name) -> std::optional<unsigned> {
            const auto found = indices.find(name);
            if (found == indices.end()) return std::nullopt;
            return found->second;
        };
        // A vertex belongs to the nearest of these above its strongest bone,
        // otherwise to the torso. Boot vertices are left out: the boot sits on
        // the board and is no part of the shin capsule.
        constexpr int torso = int(BodyPart::torso), none = -1;
        constexpr std::array<std::pair<std::string_view, int>, 11> roots{{
            {"Bip01 Head", int(BodyPart::head)},
            {"Bip01 L UpperArm", int(BodyPart::left_upper_arm)}, {"Bip01 L Forearm", int(BodyPart::left_forearm)},
            {"Bip01 R UpperArm", int(BodyPart::right_upper_arm)}, {"Bip01 R Forearm", int(BodyPart::right_forearm)},
            {"Bip01 L Thigh", int(BodyPart::left_thigh)}, {"Bip01 L Calf", int(BodyPart::left_shin)},
            {"Bip01 R Thigh", int(BodyPart::right_thigh)}, {"Bip01 R Calf", int(BodyPart::right_shin)},
            {"Bip01 L Foot", none}, {"Bip01 R Foot", none},
        }};
        std::vector<int> owner(bones.size(), torso);
        for (std::size_t i = 0; i < bones.size(); ++i) {
            if (bones[i].parent_index >= 0) owner[i] = owner[bones[i].parent_index];
            for (const auto& [name, part] : roots)
                if (joint(name) == i) owner[i] = part;
        }
        const auto& skin = *std::ranges::max_element(levels, {}, [](const BoundPart& part) {
            return part.positions.size();
        });
        std::array<std::vector<dvec3>, body_parts> vertices;
        dvec3 position(0);
        std::uint32_t index = 0;
        double strongest = -1;
        int part = none;
        const auto finish = [&] {
            if (part != none) vertices[part].push_back(position);
            position = dvec3(0);
            strongest = -1;
            part = none;
        };
        for (const auto& [bone, offset, weight, vertex] : skin.influences) {
            if (vertex != index) {
                finish();
                index = vertex;
            }
            position += rest[bone].apply({offset[0], offset[1], offset[2]}) * double(weight);
            if (weight > strongest) {
                strongest = weight;
                part = owner[bone];
            }
        }
        finish();

        // Quantile of an unordered sample, which it reorders.
        const auto quantile = [](std::vector<double>& values, double q) {
            const auto at = values.begin() + std::ptrdiff_t(q * double(values.size() - 1) + .5);
            std::ranges::nth_element(values, at);
            return *at;
        };
        std::vector<double> samples;
        const auto fit = [&](BodyPart id, std::string_view from, std::string_view to) {
            const auto a = joint(from), b = joint(to);
            const auto& points = vertices[unsigned(id)];
            if (!a || !b || points.empty()) return;
            auto start = rest[*a].position, end = rest[*b].position;
            const bool head = id == BodyPart::head;
            const bool hand = id == BodyPart::left_forearm || id == BodyPart::right_forearm;
            if (head) {
                dvec3 centroid(0);
                for (const auto& p : points) centroid += p;
                end = centroid / double(points.size());
            }
            const auto length = glm::length(end - start);
            if (!(length > 0)) return;
            const auto along = (end - start) / length;
            const auto radius_of = [&](dvec3 p, dvec3 q) {
                const auto axis = q - p;
                const auto squared = glm::dot(axis, axis);
                samples.clear();
                for (const auto& v : points) {
                    const double t = squared > 0 ? std::clamp(glm::dot(v - p, axis) / squared, 0., 1.) : 0.;
                    samples.push_back(glm::length(v - p - axis * t));
                }
                return quantile(samples, body_fit_quantile);
            };
            double radius = radius_of(start, end);
            if (head || hand) {
                samples.clear();
                for (const auto& v : points) samples.push_back(glm::dot(v - start, along));
                const double high = quantile(samples, .97), low = quantile(samples, .03);
                if (head) {
                    end = start + along * std::max(low + radius, high - radius);
                    start += along * (low + radius);
                } else end = start + along * std::max(length, high - radius);
                radius = radius_of(start, end);
            }
            // The head moves as one; a limb end follows its own joint.
            const unsigned to_bone = head ? *a : *b;
            const auto local = [&](unsigned bone, dvec3 point) {
                return glm::conjugate(rest[bone].rotation) * (point - rest[bone].position);
            };
            parts[unsigned(id)] = {*a, to_bone, local(*a, start), local(to_bone, end), float(radius * scale)};
        };
        fit(BodyPart::head, "Bip01 Head", "Bip01 Head");
        fit(BodyPart::torso, "Bip01 Pelvis", "Bip01 Neck");
        fit(BodyPart::left_upper_arm, "Bip01 L UpperArm", "Bip01 L Forearm");
        fit(BodyPart::left_forearm, "Bip01 L Forearm", "Bip01 L Hand");
        fit(BodyPart::right_upper_arm, "Bip01 R UpperArm", "Bip01 R Forearm");
        fit(BodyPart::right_forearm, "Bip01 R Forearm", "Bip01 R Hand");
        fit(BodyPart::left_thigh, "Bip01 L Thigh", "Bip01 L Calf");
        fit(BodyPart::left_shin, "Bip01 L Calf", "Bip01 L Foot");
        fit(BodyPart::right_thigh, "Bip01 R Thigh", "Bip01 R Calf");
        fit(BodyPart::right_shin, "Bip01 R Calf", "Bip01 R Foot");
    }

    BodyCapsules body_capsules(const glm::mat4& placement) {
        if (!body) fit_body();
        const auto space = glm::dmat4(placement * skeleton_to_recording(flip_z));
        const auto point = [&](unsigned bone, const dvec3& local) {
            return glm::vec3(space * glm::dvec4(bones[bone].global.apply(local) * scale, 1));
        };
        BodyCapsules result;
        for (unsigned i = 0; i < body_parts; ++i) {
            const auto& part = (*body)[i];
            if (part.radius > 0)
                result[i] = {point(part.from_bone, part.from), point(part.to_bone, part.to), part.radius};
        }
        return result;
    }

    RiderPose pose(std::optional<unsigned> level) {
        std::span<const dvec3> positions;
        if (level) positions = evaluate(*level).positions;
        return {positions, attachment, flip_z};
    }
};

PoseSampler::PoseSampler(const Installation& game, std::string_view player_config, std::string_view animation_file)
    : data_(std::make_unique<Data>(game, player_config, animation_file, false)) {}
PoseSampler::PoseSampler(const Installation& game, std::string_view player_config, std::vector<ReplayAnimation> animations) {
    if (animations.empty()) throw std::runtime_error("Empty replay");
    data_ = std::make_unique<Data>(game, player_config, std::string_view{}, false, std::move(animations));
}
PoseSampler::PoseSampler(const Installation& game, std::string_view player_config, ReplayAnimation initial)
    : data_(std::make_unique<Data>(game, player_config, std::string_view{}, false,
                                   std::vector<ReplayAnimation>{}, &initial)) {}
PoseSampler::~PoseSampler() = default;
double PoseSampler::duration() const { return data_->duration(); }
void PoseSampler::suppress_root_motion() {
    // Main_Menu 10032c5a requests the same BNI frame option as live riders.
    data_->suppress_root = true;
    data_->current.time = -1;
    data_->current_replay.reset();
}
glm::dvec3 PoseSampler::board_offset() const { return data_->offset; }
std::string_view PoseSampler::player_config() const { return data_->character; }
const std::string& PoseSampler::shadow_file() const { return data_->shadow_file; }
const Settings& PoseSampler::mesh_settings() const { return data_->mesh; }

std::span<const RiderSkin> PoseSampler::skins() const { return data_->skins; }
float PoseSampler::uniform_scale() const { return float(data_->scale); }

RiderPose PoseSampler::sample(double seconds, std::optional<unsigned> level) {
    data_->sample(seconds, true);
    return data_->pose(level);
}

bool PoseSampler::has_sampled_replay(ReplayPair pair) const { return data_->has_sampled_replay(pair); }

RiderPose PoseSampler::sample_replay(ReplayPair pair, std::optional<unsigned> level) {
    data_->sample_replay(pair);
    return data_->pose(level);
}

void PoseSampler::begin_review(std::span<const ReplayAnimation> poses) {
    if (!data_->live() || poses.empty()) throw std::logic_error("Expected a live rig and a recorded review");
    data_->set_review_records(poses);
}

void PoseSampler::end_review() { data_->set_review_records({}); }

void PoseSampler::set_live_pose(const ReplayAnimation& animation) { data_->set_live_pose(animation); }

RideLegPose PoseSampler::sample_feet(const ReplayAnimation& animation) {
    auto& rig = *data_;
    if (!rig.live() || !rig.leg_correction) throw std::runtime_error("Live rider needs two leg chains");
    const auto pose = rig.sample_raw(animation);
    auto feet = rig.board_helpers(pose);
    feet.left_foot = pose.foot(rig.left_foot);
    feet.right_foot = pose.foot(rig.right_foot);
    return feet;
}

unsigned PoseSampler::info_point(std::string_view name) const {
    // G 1007cdb0 indexes the rig's declaration list, not the SKN part table.
    const auto& points = data_->helpers;
    const auto it = std::ranges::find(points, name, &InfoPoint::name);
    if (it == points.end()) throw std::runtime_error("Missing info skin point: " + std::string(name));
    return static_cast<unsigned>(it - points.begin());
}

void PoseSampler::info_points(std::span<const unsigned> indices, std::span<glm::vec3> points,
                              const ReplayAnimation& animation) const {
    if (!data_->blends) throw std::logic_error("Info points require a rider animation");
    if (indices.size() != points.size()) throw std::invalid_argument("Mismatched info point count");
    if (indices.empty()) return;
    const auto pose = data_->sample_raw(animation);
    for (std::size_t i = 0; i < indices.size(); ++i)
        points[i] = pose.helper(data_->influences(indices[i]));
}

const ReplayAnimation& PoseSampler::recorded_animation(std::size_t index) const {
    if (!data_->blends || data_->live()) throw std::logic_error("Expected a recorded pose sampler");
    const auto records = data_->blends->records;
    if (index >= records.size()) throw std::out_of_range("Recorded pose index outside replay");
    return records[index];
}

const ReplayAnimation& PoseSampler::helper_animation(std::optional<std::size_t> index) const {
    return index ? recorded_animation(*index) : neutral_helper_pose;
}

HeadMarkers PoseSampler::head_markers(const ReplayAnimation& animation) {
    if (!data_->blends) throw std::logic_error("Head markers require a rider animation");
    if (!data_->head_bindings) {
        HeadBindings bindings;
        for (std::size_t i = 0; i < bindings.size(); ++i) bindings[i] = info_point(head_handles[i]);
        data_->head_bindings = bindings;
    }
    const auto& parts = *data_->head_bindings;
    const auto pose = data_->sample_raw(animation);
    const auto marker = [&](unsigned index) { return pose.helper(data_->influences(index)); };
    return {marker(parts[0]), marker(parts[1]), marker(parts[2]), marker(parts[3])};
}

HeadMarkers PoseSampler::recorded_head_markers(std::size_t index) {
    return head_markers(recorded_animation(index));
}

BoardFrame PoseSampler::published_board(const Trajectory& recording, RecordedRig state) const {
    // G 100899f5..10089a3e: a fresh actor has not placed its board yet.
    if (!state.placement) return {glm::vec3(0), {1,0,0, 0,1,0, 0,0,1}};
    const auto index = *state.placement;
    const bool reversed = recorded_animation(index).flip_output_z;

    // G 1008d73c updates the cached information skin separately from the
    // board's latest rigid placement and stance at 1008d751. Keep values,
    // not a span into the hierarchy scratch also used by other effects.
    auto& contacts = data_->recorded_contacts;
    if (!contacts || contacts->helper_record != state.helpers) {
        const auto raw = data_->sample_raw(helper_animation(state.helpers));
        contacts = Data::RecordedContacts{state.helpers, data_->board_helpers(raw)};
    }

    const auto& point = recording.points[index];
    const auto& rotation = recording.orientations[index];
    RideBody body{};
    body.position = {point.x, point.y, point.z};
    for (int i = 0; i < 9; ++i) body.rotation[i] = rotation[i % 3][i / 3];
    return board_frame(body, contacts->feet, data_->offset, reversed);
}

BoardFrame PoseSampler::display_board(const RideBody& body) const {
    // G 1008dec9/1008df29: place the drawn deck using the corrected info skin,
    // without altering the held raw helpers used by the tick publication.
    const auto& rig = *data_;
    const auto joint = [&](unsigned index) -> bone::Frame {
        const auto& corrected = rig.bones[index].global;
        return {glm::mat3(glm::mat3_cast(corrected.rotation)), glm::vec3(corrected.position)};
    };
    // The axis permutation and reflection commute with the per-influence sum.
    const auto axes = glm::mat3(skeleton_to_recording(rig.flip_z));
    const auto point = [&](const BoundPart& part) {
        return axes * info_skin_point(part.influences, float(rig.scale), joint);
    };
    const RideLegPose feet{{}, {}, point(*rig.left), point(*rig.right), point(*rig.triangle)};
    return board_frame(body, feet, rig.offset, rig.flip_z);
}

BoardGeometry PoseSampler::board_geometry(const surrender::Mesh& mesh, const Settings& triangle_config,
                                          const BoardPlacement& placement, const ModelAxes& axes) const {
    if (mesh.positions.empty() || mesh.triangles.empty()) throw std::runtime_error("Empty board mesh");
    const auto scale = board_triangle_scale(triangle_config);
    BoardGeometry board;
    auto& vertices = board.vertices;
    vertices.reserve(mesh.positions.size());
    for (const auto& p : mesh.positions) vertices.emplace_back(axes.position(mesh, p, scale));

    // SR imports only triangle corners. Unreferenced HX positions must
    // affect neither the original center nor the final board dimensions.
    glm::vec3 low(vertices[mesh.triangles.front()[0]]), high = low;
    for (const auto& face : mesh.triangles) {
        for (const auto index : face) {
            const glm::vec3 p(vertices[index]);
            low = glm::min(low, p);
            high = glm::max(high, p);
        }
    }
    auto shift = (low + high) * -.5f;
    shift.y += placement.y_offset;

    // HTL 100067d0, Rot_ZYX. The matrix stores floats; cos(y) and a
    // reused product are rounded before completing the second row.
    const double x = placement.rotation.x, y = placement.rotation.y, z = placement.rotation.z;
    const double cx = std::cos(x), sx = std::sin(x);
    const double cy = float(std::cos(y)), sy = std::sin(y);
    const double cz = std::cos(z), sz = std::sin(z);
    const glm::vec3 row_x(cz * cy, sy * sx * cz - sz * cx, sy * cx * cz + sz * sx);
    const glm::vec3 row_y(sz * cy, sy * sx * sz + cz * cx, float(sy * cx) * sz - cz * sx);
    const glm::vec3 row_z(-sy, cy * sx, cy * cx);
    const glm::vec3 player_scale(data_->board_scale * data_->scale);
    for (auto& v : vertices) {
        // SR 10048b40, 10048a00, 10048910 store the result of each pass.
        const dvec3 p(glm::vec3(v) + shift);
        const glm::vec3 rotated(row_x.x * p.x + row_x.y * p.y + row_x.z * p.z,
                                row_y.z * p.z + row_y.x * p.x + row_y.y * p.y,
                                row_z.x * p.x + row_z.y * p.y + row_z.z * p.z);
        v = rotated * player_scale;
    }

    // G 1007bea1..1007bf77 constructs ±max corners, not half-ranges.
    high = glm::vec3(vertices[mesh.triangles.front()[0]]);
    for (const auto& face : mesh.triangles)
        for (const auto index : face) high = glm::max(high, glm::vec3(vertices[index]));
    board.half_extent = {high.x, high.z};
    return board;
}

void BoardGeometry::turn_for_goofy() {
    // G 100887b0 -> HTL 10006170 -> SR 10048a00. Rotate the graphics
    // once after measuring the deck, not when a trick changes stance.
    constexpr double angle = std::numbers::pi_v<float>;
    const double sine = float(std::sin(angle));
    const double cosine = float(std::cos(angle));
    for (auto& p : vertices) {
        const double x = p.x;
        p.x = float(cosine * x + sine * p.z);
        p.z = float(-sine * x + cosine * p.z);
    }
}

glm::vec2 PoseSampler::board_half_extent(const Installation& game, const BoardConfig& board) const {
    const BoardAsset asset(game, board);
    return board_geometry(asset.mesh(), asset.triangle, board.placement, ModelAxes(game)).half_extent;
}

glm::mat4 PoseSampler::composed_deck() const {
    if (!data_->blends) throw std::logic_error("A deck frame requires a rider animation");
    auto attachment = glm::mat4(data_->attachment);
    if (data_->flip_z) attachment = reversed_attachment(attachment, float(data_->offset.z));
    return skeleton_to_recording(data_->flip_z) * attachment;
}

RiderPose PoseSampler::live_pose(std::optional<unsigned> level) {
    if (!data_->live()) throw std::logic_error("Expected a live pose sampler");
    return data_->pose(level);
}

BodyCapsules PoseSampler::body_capsules(const glm::mat4& placement) {
    if (!data_->blends) throw std::logic_error("Body capsules require a rider animation");
    return data_->body_capsules(placement);
}

nlohmann::json inspect_pose(const Installation& game, std::string_view character_config,
                            std::string_view animation_file, double seconds) {
    if (!std::isfinite(seconds)) throw std::runtime_error("Pose time must be finite");
    PoseSampler::Data pose(game, character_config, animation_file, true);
    pose.sample(seconds, false);
    json result = {{"player_config", pose.character}, {"animation_file", pose.clip}, {"hierarchy", pose.skeleton},
                   {"space", "scaled_skeleton"}, {"uniform_scale", pose.scale},
                   {"duration", pose.duration()}, {"requested_seconds", seconds}, {"seconds", pose.current.time},
                   {"bone_count", pose.bones.size()}};
    if (pose.blends) {
        result["sample"] = pose.current.first;
        result["recorded_animation"] = describe_replay_animation(pose.blends->records[pose.current.first]);
        result["leg_correction"] = pose.leg_correction.has_value();
         result["corrections_applied"] = pose.leg_correction.has_value();
    } else {
        result["keys_per_bone"] = pose.animation.keys_per_bone;
        result["first_key"] = pose.current.first;
        result["fraction"] = pose.current.fraction;
    }
    for (const auto& bone : pose.bones) {
        result["bones"].push_back({{"name", bone.name}, {"parent", bone.parent}, {"root", bone.parent_index < 0},
                                   {"local", bone.local.describe(pose.scale)}, {"global", bone.global.describe(pose.scale)}});
    }
    for (unsigned i = 0; i < pose.skins.size(); ++i)
        result["lods"].push_back(describe_skin(pose.skins[i], pose.evaluate(i)));
    const auto& m = pose.attachment;
    auto& board = result["board"];
    board = {{"info_skin", pose.info_skin}, {"origin", xyz(dvec3(m[3]))},
             {"basis_columns", {xyz(dvec3(m[0])), xyz(dvec3(m[1])), xyz(dvec3(m[2]))}},
             {"offset", xyz(pose.offset)}, {"scale", xyz(pose.board_scale)}, {"reverse_direction", false}};
    for (auto& [name, point] : pose.helpers) {
        if (&point != pose.left && &point != pose.right && &point != pose.triangle)
            point.evaluate(pose.bones, pose.scale);
        board["helpers"][name] = xyz(point.positions.front());
    }
    return result;
}
} // namespace boarder
