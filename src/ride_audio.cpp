#include "ride_audio.hpp"
#include "media_reader.hpp"
#include "ride_forces.hpp"
#include "ride_surface.hpp"
#include "sound.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <glm/geometric.hpp>
#include <nlohmann/json.hpp>

namespace boarder {
RideAudioTuning RideAudioTuning::read(const fs::path& path) {
    // G 100a0600..100a0c77 initializes a..u to zero, +88 to 3d23d70a.
    // HTL 100016fb/10001a41 matches exact names and applies each assignment.
    RideAudioTuning tuning{};
    tuning.attenuation_floor = 0.04f;
    for (const auto& field : read_settings(path)) {
        if (field.name == "a") tuning.riding_speed = number(field);
        else if (field.name == "b") tuning.riding_cant = number(field);
        else if (field.name == "c") tuning.riding_response = number(field);
        else if (field.name == "d") tuning.landing_threshold = number(field);
        else if (field.name == "e") tuning.landing_scale = number(field);
        else if (field.name == "f") tuning.landing_minimum = number(field);
        else if (field.name == "g") tuning.landing_maximum = number(field);
        else if (field.name == "i") tuning.canting_scale = number(field);
        else if (field.name == "j") tuning.canting_maximum = number(field);
        else if (field.name == "k") tuning.canting_response = number(field);
        else if (field.name == "m") tuning.full_stop_threshold = number(field);
        else if (field.name == "n") tuning.jump_clearance = number(field);
        else if (field.name == "player_attenuation_floor") tuning.attenuation_floor = number(field);
    }
    return tuning;
}

namespace {
using nlohmann::json;

RideAudioCue read_cue(const Settings& settings, std::string_view key) {
    // Both editions G 100c330d..100c39a4 copy "<not set>" (101c2bc8)
    // into each filename. 100c3b10 still requests the literal cache key;
    // an unresolved sample is not the empty voice used for no request.
    // 100c3bc0..100c3c9b binds volume and frequency, not effect.
    RideAudioCue cue{"<not set>", 1, 1, 1};
    for (const auto& field : settings) {
        std::string_view suffix = field.name;
        if (!suffix.starts_with(key)) continue;
        suffix.remove_prefix(key.size());
        if (suffix.empty()) cue.file = text(field);
        else if (suffix == "_volume") cue.volume = number(field);
        else if (suffix == "_frequency") cue.frequency = number(field);
        else if (suffix == "_effect") cue.effect = number(field);
    }
    return cue;
}

bool bind_sample(const RideAudioCue*& binding, const RideAudioCue& cue) {
    // G 1010a2b5..1010a2f1 keys on the case-sensitive string (1010aacd)
    // and loop mode. Only an exact match retains the previous tuning.
    if (binding && binding->file == cue.file) return false;
    binding = &cue;
    return true;
}

RideAudioVoice voice(const RideAudioCue* cue, float gain, bool start) {
    if (!cue) return {};
    return {cue->file, gain * cue->volume, cue->frequency, start};
}

float smooth(float previous, double target, float response) {
    return float((1.0 - response) * previous + response * target);
}

json sample_info(const Installation& game, const std::string& file) {
    const auto found = game.files().find(file);
    if (found == game.files().end()) return {{"available", false}, {"error", "missing"}};
    try {
        const auto bytes = media::media_bytes(found->second);
        const auto sample = read_au(bytes);
        return {{"available", true}, {"rate_hz", sample.rate}, {"channels", sample.channels},
                {"frames", sample.encoded.size() / sample.channels}};
    } catch (const std::runtime_error& error) {
        return {{"available", false}, {"error", error.what()}};
    }
}
} // namespace

RideAudioClock::RideAudioClock(unsigned phase) : enabled_calls_(phase) {
    if (phase >= calls_per_dispatch) throw std::invalid_argument("Invalid ride sound phase");
}

bool RideAudioClock::advance(bool sound_enabled) {
    // G 10109d55..10109db4: test the pre-increment count against five.
    if (!sound_enabled || ++enabled_calls_ < calls_per_dispatch) return false;
    enabled_calls_ = 0;
    return true;
}

RideAudioContact::Transition RideAudioContact::transition(bool airborne) const {
    if (airborne != grounded_) return Transition::steady;
    return airborne ? Transition::takeoff : Transition::landing;
}

RideAudioContact::Transition RideAudioContact::observe(bool airborne) {
    const auto edge = transition(airborne);
    grounded_ = !airborne;
    return edge;
}

RideAudioEdge RideAudioContact::takeoff(const HeightField* terrain, glm::vec3 position,
                                       glm::vec3 velocity, float clearance) {
    if (!terrain) return RideAudioEdge::unknown_clearance;
    // G 100a1aea and HTL 10002150: position + 0.5 * velocity. The
    // threshold is config n, not the half-second multiplier on the stack.
    const auto projected = position + 0.5f * velocity;
    // G 100a1b42 calls the collision spline (100c8e30), not the render spline.
    const double distance = ride_surface_height(*terrain, projected.x, projected.z) - projected.y;
    return distance > clearance ? RideAudioEdge::jump : RideAudioEdge::below_clearance;
}

std::optional<bool> RideAudioContact::hard_landing(const HeightField* terrain, glm::vec3 position,
                                                   glm::vec3 velocity, const glm::vec3* board_axis,
                                                   float threshold) {
    // G 1008ed40 uses the transverse projection, not the Cant control.
    const auto plane = board_slip_plane(terrain, position, velocity, board_axis);
    if (!plane) return std::nullopt;
    return std::abs(plane->lateral()) > threshold;
}

RideAudioBank::RideAudioBank(const Installation& game, std::string_view course_config)
    : materials_file(resource_key(text(read_settings(game.require(course_config)), "materials_file"))),
      tuning(RideAudioTuning::read(game.require(RideAudioTuning::config_file))) {
    for (const auto& entry : read_settings(game.require(materials_file))) {
        if (resource_key(entry.name) != "material_entry") continue;
        auto file = resource_key(ground_material_file(block(entry.children, "Config_Entry")));
        auto& material = materials.emplace_back(std::move(file), std::nullopt);
        const auto found = game.files().find(material.file);
        if (found == game.files().end()) continue;
        const auto fields = read_settings(found->second);
        // G 100c2f0c..100c2f91 initializes the name from 101c4514.
        material.cues.emplace(ground_material_name(fields),
            read_cue(fields, "sound_riding"), read_cue(fields, "sound_canting"),
            read_cue(fields, "sound_jump"), read_cue(fields, "sound_landing"));
    }
    if (materials.empty() || materials.size() > 16) throw std::runtime_error("Invalid ground material count");
}

void RideAudioState::deactivate() {
    // G 100a1520 -> 100a4100 releases the play handle (+14), not the
    // sample (+24). Fold the next activation's gain reset (100a1510) here.
    riding_.started = canting_.started = false;
    riding_.gain = canting_.gain = 0;
}

RideAudioUpdate RideAudioState::update(const RideAudioInput& input, const HeightField* terrain) {
    const auto& tile = input.tile;
    if (tile.first >= bank_.materials.size() || tile.second >= bank_.materials.size())
        throw std::runtime_error("Unknown ride audio material ID");
    // G 100a1790..100a17bf: unsigned comparison, second wins ties. No blending.
    const unsigned id = tile.first_weight > tile.second_weight ? tile.first : tile.second;
    const auto& layer = bank_.materials[id];
    if (!layer.cues) throw std::runtime_error("Missing ride audio material: " + layer.file);
    const auto& material = *layer.cues;
    const auto& tuning = bank_.tuning;
    const bool grounded = !input.airborne;
    bind_sample(jump_, material.jump);
    bind_sample(landing_, material.landing);

    const glm::dvec3 velocity(input.velocity);
    const float speed_squared = float(glm::dot(velocity, velocity));
    const float speed = std::sqrt(speed_squared);
    const double cant = std::abs(input.cant);
    const double riding_target = grounded ? cant * tuning.riding_cant + double(speed) * tuning.riding_speed : 0;
    const double canting_target = grounded ? cant * speed * tuning.canting_scale : 0;
    const auto loop_voice = [&](Loop& loop, const RideAudioCue& cue, double target, float response) {
        // G 100c3bc0/100c3bf0 gate 100a4130 on a changed sample, not a
        // stopped handle. The envelope still advances and feeds jump volume.
        const bool start = grounded && bind_sample(loop.binding, cue);
        if (start) loop.started = true;
        loop.gain = smooth(loop.gain, target, response);
        return loop.started ? voice(loop.binding, loop.gain, start) : RideAudioVoice{};
    };
    RideAudioUpdate result{id,
        loop_voice(riding_, material.riding, riding_target, tuning.riding_response),
        loop_voice(canting_, material.canting, std::min(canting_target, double(tuning.canting_maximum)),
                   tuning.canting_response), {}, {}};

    // G 100a19bb..100a1ad1: saved velocity is from the previous selected
    // audio update, not the immediately preceding physics call.
    const auto transition = contact_.observe(input.airborne);
    if (transition == RideAudioContact::Transition::landing) {
        // G 100a1a70..100a1ace: both impact branches reach the same
        // angle check. Only the effect gain needs the saved velocity.
        const auto hard_landing = RideAudioContact::hard_landing(terrain, input.position, input.velocity,
            input.board_axis ? &*input.board_axis : nullptr, tuning.full_stop_threshold);
        result.hard_landing_speech = hard_landing.value_or(false);
        result.unresolved_full_stop = !hard_landing || (result.hard_landing_speech && !previous_vertical_velocity_);
        // G 100a0efc clears contact but the constructor does not initialize
        // +268. The first defined velocity store is at 100a1bf6, after use.
        if (!previous_vertical_velocity_) {
            result.edge = RideAudioEdge::unknown_previous_velocity;
        } else {
            const float impact_speed = std::abs(*previous_vertical_velocity_);
            const float gain = std::min(tuning.landing_maximum,
                std::max(tuning.landing_minimum, impact_speed * tuning.landing_scale));
            if (impact_speed > tuning.landing_threshold) {
                result.edge = RideAudioEdge::landing;
                result.impact = voice(landing_, gain, true);
            } else {
                result.edge = RideAudioEdge::crunch;
                result.impact = {RideAudioBank::crunch, gain, 1, true};
            }
            if (result.hard_landing_speech) result.full_stop = {RideAudioBank::full_stop, gain, 1, true};
        }
    } else if (transition == RideAudioContact::Transition::takeoff) {
        result.edge = RideAudioContact::takeoff(terrain, input.position, input.velocity, tuning.jump_clearance);
        if (result.edge == RideAudioEdge::jump) result.impact = voice(jump_, riding_.gain, true);
    }
    previous_vertical_velocity_ = input.velocity.y;
    return result;
}

json inspect_ride_audio(const Installation& game, std::string_view course_config) {
    const RideAudioBank bank(game, course_config);
    const auto& tuning = bank.tuning;
    json samples = json::object();
    auto describe = [&](const std::string& file, bool loop) -> json {
        auto& sample = samples[file];
        if (sample.is_null()) sample = sample_info(game, file);
        return {{"file", file}, {"loop", loop}, {"available", sample["available"]}};
    };
    auto describe_cue = [&](const RideAudioCue& cue, bool loop) {
        auto info = describe(resource_key(cue.file), loop);
        info["volume"] = cue.volume;
        info["frequency"] = cue.frequency;
        info["effect"] = cue.effect;
        return info;
    };
    json materials = json::array();
    for (const auto& layer : bank.materials) {
        if (!layer.cues) {
            materials.push_back({{"id", materials.size()}, {"file", layer.file}, {"error", "missing material"}});
            continue;
        }
        const auto& cues = *layer.cues;
        materials.push_back({{"id", materials.size()}, {"file", layer.file}, {"name", cues.name},
            {"riding", describe_cue(cues.riding, true)}, {"canting", describe_cue(cues.canting, true)},
            {"jump", describe_cue(cues.jump, false)}, {"landing", describe_cue(cues.landing, false)}});
    }
    return {{"config", resource_key(course_config)}, {"materials_file", bank.materials_file},
            {"materials", std::move(materials)}, {"crunch", describe(std::string(bank.crunch), false)},
            {"full_stop", describe(std::string(bank.full_stop), false)}, {"samples", std::move(samples)},
            {"tuning", {{"file", RideAudioTuning::config_file}, {"riding_speed", tuning.riding_speed}, {"riding_cant", tuning.riding_cant},
                {"riding_response", tuning.riding_response}, {"landing_threshold", tuning.landing_threshold},
                {"landing_scale", tuning.landing_scale}, {"landing_minimum", tuning.landing_minimum},
                {"landing_maximum", tuning.landing_maximum}, {"canting_scale", tuning.canting_scale},
                {"canting_maximum", tuning.canting_maximum}, {"canting_response", tuning.canting_response},
                {"full_stop_threshold", tuning.full_stop_threshold}, {"jump_clearance", tuning.jump_clearance},
                {"attenuation_floor", tuning.attenuation_floor}}},
            {"enabled_observer_calls_per_dispatch", RideAudioClock::calls_per_dispatch},
            {"material_selection", "Greater weight byte; second on ties"},
            {"source", "Boarder Zone Player_Sound static analysis and installed AU headers; not playback parity"},
            {"unverified", {"Live observer list and clock phase", "First grounded update's saved velocity",
                "Effect field use, spatial mixing, interruption and audible timing"}}};
}
} // namespace boarder
