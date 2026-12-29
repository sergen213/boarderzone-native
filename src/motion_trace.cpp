#include "motion_trace.hpp"
#include "live_ride.hpp"
#include "path_report.hpp"
#include "movement.hpp"
#include "board_contact.hpp"
#include "contact_response.hpp"
#include "downhill.hpp"
#include "halfpipe.hpp"
#include "ride_objects.hpp"
#include "ride_recovery.hpp"
#include "ride_controls.hpp"
#include "ride_forces.hpp"
#include "ride_surface.hpp"
#include "rider_config.hpp"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <optional>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace boarder {
namespace {
using nlohmann::json;
constexpr auto game_digest = "aa8ad500f5eb12f3b1eeca33a6c103ddfe16cacf7ad4a64bba190312ec278c9e";
constexpr auto host_digest = "b1e4fff8a9095b921c8e41ea3976026ca6e2cb4137868b3464a6fbd1b730fc7d";

class TraceReader {
public:
    explicit TraceReader(const fs::path& path) {
        if (!fs::is_regular_file(path)) throw std::runtime_error("Cannot open trace: " + path.string());
        file_.open(path);
        if (!file_) throw std::runtime_error("Cannot open trace: " + path.string());
        json header;
        if (!next(header) || (header.at("version") != 1 && header.at("version") != 2) ||
            header.at("game") != game_digest || header.at("host") != host_digest)
            throw std::runtime_error("Unsupported motion trace version or build");
        includes_contacts = header.at("version") == 2;
        if (header.contains("polls")) {
            const auto& count = header.at("polls");
            if (!count.is_number_unsigned() || count == 0 || count > max_lines)
                throw std::runtime_error("Invalid keyboard recording length");
            polls = count.get<unsigned>();
        }
    }

    bool next(json& row) {
        char buffer[8192];
        if (!file_.getline(buffer, sizeof(buffer))) {
            if (file_.eof() && !file_.bad() && file_.gcount() == 0) return false;
            throw std::runtime_error("Unreadable or oversized motion record");
        }
        if (++line > max_lines || file_.eof()) throw std::runtime_error("Oversized or incomplete motion trace");
        row = json::parse(buffer, buffer + file_.gcount() - 1, [](int depth, json::parse_event_t, json&) {
            if (depth > 4) throw std::runtime_error("Unexpected nesting in motion trace");
            return true;
        });
        if (!row.is_object()) throw std::runtime_error("Expected a motion record at line " + std::to_string(line));
        return true;
    }
    unsigned line = 0, polls = 0;
    bool includes_contacts = false;
private:
    static constexpr unsigned max_lines = 200000;
    std::ifstream file_;
};

float scalar(const json& value) {
    if (!value.is_number()) throw std::runtime_error("Non-numeric motion value");
    const double number = value.get<double>();
    if (!std::isfinite(number) || std::abs(number) > std::numeric_limits<float>::max())
        throw std::runtime_error("Invalid motion value");
    return float(number);
}

void require_array(const json& field, std::size_t count) {
    if (!field.is_array() || field.size() != count) throw std::runtime_error("Wrong motion field width");
}

glm::vec3 vector(const json& field) {
    require_array(field, 3);
    return {scalar(field[0]), scalar(field[1]), scalar(field[2])};
}

RideBasis basis(const json& field) {
    RideBasis result;
    require_array(field, result.size());
    std::transform(field.begin(), field.end(), result.begin(), scalar);
    return result;
}

struct Check {
    unsigned samples = 0, mismatches = 0, first_error_line = 0;
    double max_difference = 0;

    void compare(double computed, double observed, unsigned line) {
        if (!std::isfinite(computed)) throw std::runtime_error("Non-finite native result at line " + std::to_string(line));
        ++samples;
        if (observed == computed) return;
        if (!mismatches++) first_error_line = line;
        max_difference = std::max(max_difference, std::abs(observed - computed));
    }
    void compare(glm::vec3 computed, glm::vec3 observed, unsigned line) {
        for (int axis = 0; axis < 3; ++axis) compare(computed[axis], observed[axis], line);
    }
    void compare(const RideBasis& computed, const RideBasis& observed, unsigned line) {
        for (std::size_t i = 0; i < observed.size(); ++i) compare(computed[i], observed[i], line);
    }
    json report() const {
        if (!samples) throw std::runtime_error("Missing required motion observations");
        json result{{"values", samples}, {"mismatches", mismatches}, {"max_absolute_error", max_difference}};
        if (mismatches) result["first_error_line"] = first_error_line;
        return result;
    }
};

struct KeyTrace {
    RideInputState state;
    Check steering, flags;
    unsigned simultaneous = 0;

    RideActions poll(const json& row, unsigned line) {
        const auto& raw = row.at("raw");
        const auto& keys = row.at("keys");
        require_array(raw, 2);
        require_array(keys, 5);
        for (const auto& key : keys)
            if (!key.is_number_unsigned() || key > 1) throw std::runtime_error("Invalid keyboard flag");
        const auto turn = scalar(row.at("turn")), horizontal = scalar(raw[0]), vertical = scalar(raw[1]);
        const auto axis = [](float value) { return value == 0 || value == 1 || value == -1; };
        if (!axis(turn) || !axis(horizontal) || !axis(vertical) ||
            (horizontal != turn && !(horizontal == -1 && turn == 1)))
            throw std::runtime_error("Invalid raw keyboard axes");
        simultaneous += turn != horizontal;
        const RideActions actions{horizontal < 0, turn > 0, vertical > 0, vertical < 0, keys[2] == 1, keys[3] == 1, keys[4] == 1};
        state.poll(actions);
        steering.compare(state.steering, scalar(row.at("steering")), line);
        flags.compare(state.push, keys[0] == 1, line);
        flags.compare(state.crouch, keys[1] == 1, line);
        return actions;
    }

    json report() const {
        return {{"polls", steering.samples}, {"both_horizontal", simultaneous}, {"steering", steering.report()},
                {"forward_flags", flags.report()}, {"status", steering.mismatches || flags.mismatches ? "FAIL" : "PASS"}};
    }
};

bool flag(const json& row, const char* key) {
    const auto& field = row.at(key);
    if (!field.is_number_unsigned() || field > 1) throw std::runtime_error(std::string("Invalid physics flag: ") + key);
    return field == 1;
}

GroundControls read_controls(const json& input) {
    const auto& offsets = input.at("offsets");
    const auto& turn = input.at("turn_cant");
    require_array(offsets, 2);
    require_array(turn, 2);
    const auto& state = input.at("state");
    if (!state.is_number_integer() || state < 0 || state > INT32_MAX)
        throw std::runtime_error("Invalid ride control state");
    return {flag(input, "falling"), flag(input, "squatting"), state.get<int>(),
            scalar(offsets[0]), scalar(offsets[1]), scalar(turn[0]), scalar(turn[1]),
            flag(input, "halfpipe"), scalar(input.at("direction_scale"))};
}

std::array<SceneryContact, 4> read_scenery(const json& candidates) {
    require_array(candidates, 4);
    std::array<SceneryContact, 4> hits{};
    for (std::size_t i = 0; i < hits.size(); ++i) {
        const auto& hit = candidates[i];
        if (hit.is_null()) continue;
        require_array(hit, 4);
        hits[i] = {scalar(hit[0]), {scalar(hit[1]), scalar(hit[2]), scalar(hit[3])}};
        if (hits[i].normal == glm::vec3(0)) throw std::runtime_error("Degenerate scenery hit");
    }
    return hits;
}

struct ResponseTrace {
    Check position, rotation, momentum, angular_momentum, velocity, angular_velocity, normalization;
    unsigned missing_substeps = 0;

    void step(const json& row, const HeightField& terrain, const BoardContact& probes, const BoardProbeHeights& heights,
              RideBody body, RideVelocity speed, GroundControls controls, float mass, double friction, unsigned line) {
        auto corrected = basis(row.at("before_normalize"));
        finalize_ride_rotation(corrected);
        normalization.compare(corrected, basis(row.at("after_normalize")), line);

        const auto& input = row.at("response_input");
        const auto& force = row.at("force_input");
        RideBody previous{};
        previous.momentum = vector(row.at("momentum"));
        float seconds = .01f;
        if (input.contains("previous_position")) {
            previous.position = vector(input.at("previous_position"));
            previous.rotation = basis(input.at("previous_rotation"));
            seconds = scalar(input.at("seconds"));
            // G 10099d04–10099d20 subtracts time to impact, then adds
            // a 2 ms bias before reintegrating.
            constexpr float maximum_step = .01f + .002f;
            if (!(seconds > 0 && seconds <= maximum_step)) throw std::runtime_error("Invalid integration substep");
            controls.falling = flag(input, "falling");
            controls.state = input.at("state").get<int>();
            const auto& offsets = input.at("offsets");
            require_array(offsets, 2);
            controls.first_offset = scalar(offsets[0]);
            controls.second_offset = scalar(offsets[1]);
        } else {
            // Early observations didn't record the state after a swept
            // collision replaced the integration. Never use the wrong pose.
            if (body.position != vector(row.at("next_position")) || body.rotation != basis(row.at("next_rotation"))) {
                ++missing_substeps;
                return;
            }
            previous.position = vector(row.at("position"));
            previous.rotation = basis(row.at("rotation"));
        }
        body.momentum = vector(input.at("momentum"));
        body.angular_momentum = vector(input.at("angular_momentum"));
        body.inverse_inertia = basis(row.at("inverse_inertia"));
        body.inverse_mass = 1.f / mass;
        speed.angular = vector(input.at("angular_velocity"));
        const auto target = row.contains("balance") ? vector(row.at("balance").at("target")) : vector(input.at("target"));
        const ContactResponseInputs parameters{basis(input.at("inertia")), mass, friction, flag(input, "suppress_drag"),
                                               target, heights, flag(force, "no_contact"), seconds};
        apply_contact_response(body, speed, previous, probes, terrain, parameters, controls);
        const auto& expected = row.at("response");
        position.compare(body.position, vector(expected.at("position")), line);
        rotation.compare(body.rotation, basis(expected.at("rotation")), line);
        momentum.compare(body.momentum, vector(expected.at("momentum")), line);
        angular_momentum.compare(body.angular_momentum, vector(expected.at("angular_momentum")), line);
        velocity.compare(speed.linear, vector(expected.at("velocity")), line);
        angular_velocity.compare(speed.angular, vector(expected.at("angular_velocity")), line);
    }

    bool failed() const {
        return position.mismatches || rotation.mismatches || momentum.mismatches || angular_momentum.mismatches ||
               velocity.mismatches || angular_velocity.mismatches || normalization.mismatches;
    }
    json report() const {
        return {{"calls", position.samples / 3}, {"missing_swept_inputs", missing_substeps},
                {"position", position.report()}, {"rotation", rotation.report()}, {"momentum", momentum.report()},
                {"angular_momentum", angular_momentum.report()}, {"velocity", velocity.report()},
                {"angular_velocity", angular_velocity.report()}, {"final_rotation", normalization.report()}};
    }
};

// Compare at the actual branch boundaries. A mismatch in one operation must
// not make every subsequent independent comparison fail as well.
struct RideTrace {
    RideForceTuning tuning;
    Check force_count, resistance, direction, contact, scenery, corrections, clearance;
    unsigned airborne = 0, ground = 0;
    ResponseTrace response;
    RideControlTuning input_settings;
    Check steering, cant, squat;
    int previous_state = -1;

    explicit RideTrace(const RiderConfig& config)
        : tuning(read_ride_force_tuning(config)), input_settings(read_ride_control_tuning(config)) {}

    void step(const json& row, const RideSurfaceSample& sample, const HeightField& terrain,
              const RideInputState& keys, unsigned line) {
        const auto& input = row.at("force_input");
        const auto& observed = row.at("forces");
        const auto motion = vector(input.at("velocity"));
        const auto controls = read_controls(input);
        const float speed = scalar(input.at("speed"));
        // The capture sees the state after dispatch. An entry-state change
        // can retain squat for this tick (e.g. state 1 to state 7).
        const auto filtered = ride_controls(input_settings, keys, speed, previous_state);
        steering.compare(filtered.steering, controls.steering, line);
        cant.compare(filtered.cant_angle, controls.cant_angle, line);
        squat.compare(filtered.squatting, controls.squatting, line);
        previous_state = controls.state;
        GroundForces generated;
        if (flag(input, "no_contact")) {
            ++airborne;
            generated.resistance = ride_air_resistance(tuning, motion, controls.falling);
        } else {
            ++ground;
            const auto& board = input.at("board_friction");
            require_array(board, 2);
            generated = ride_ground_forces(tuning, {scalar(board[0]), scalar(board[1])}, sample.blended, controls,
                                           basis(input.at("rotation")), motion, speed);
        }
        force_count.compare(generated.direction ? 3 : 2, observed.size(), line);
        resistance.compare(generated.resistance, vector(observed.at(0)), line);
        if (generated.direction && observed.size() >= 3)
            direction.compare(*generated.direction, vector(observed[1]), line);
        probes(row, terrain, controls, sample.blended.friction_factor, line);
    }

    void probes(const json& step, const HeightField& terrain, GroundControls controls, double friction, unsigned line) {
        const auto& row = step.at("contact");
        RideBody body{};
        body.position = vector(row.at("position"));
        body.rotation = basis(row.at("rotation"));
        const auto heights = vector(row.at("heights"));
        const auto hits = read_scenery(row.at("scenery"));
        const auto& expected = row.at("corrected");
        require_array(expected, 4);
        const BoardProbeHeights offsets{heights.x, heights.y, heights.z};
        const auto velocity = vector(row.at("velocity"));
        const auto result = evaluate_board_contact(terrain, body, offsets, velocity, hits);
        response.step(step, terrain, result, offsets, body, {velocity, {}}, controls, tuning.mass, friction, line);
        contact.compare(result.no_contact, flag(row, "no_contact"), line);
        scenery.compare(result.scenery_contact, flag(row, "scenery_contact"), line);
        clearance.compare(result.maximum_clearance, scalar(row.at("maximum_clearance")), line);
        for (std::size_t i = 0; i < hits.size(); ++i)
            corrections.compare(result.probes[i].corrected_position, vector(expected[i]), line);
    }

    bool failed() const {
        return force_count.mismatches || resistance.mismatches || direction.mismatches || contact.mismatches ||
               scenery.mismatches || corrections.mismatches || clearance.mismatches || response.failed() ||
               steering.mismatches || cant.mismatches || squat.mismatches;
    }
    json report() const {
        return {{"airborne_calls", airborne}, {"ground_calls", ground}, {"force_count", force_count.report()},
                {"steering", steering.report()}, {"cant", cant.report()}, {"squat", squat.report()},
                {"response", response.report()},
                {"resistance", resistance.report()}, {"direction", direction.samples ? direction.report() : json(nullptr)},
                {"no_contact", contact.report()}, {"scenery_contact", scenery.report()},
                {"corrected_points", corrections.report()}, {"maximum_clearance", clearance.report()}};
    }
};

struct StepTrace {
    Check gravity, inverse_mass, momentum, velocity, angular_velocity, position, rotation;
    unsigned count = 0;
    void step(const json& row, unsigned line, float mass) {
        if (row.at("fpu") != 0x27f || scalar(row.at("dt")) != .01f)
            throw std::runtime_error("Unsupported integration clock or floating-point mode");
        RideBody body{vector(row.at("position")), vector(row.at("momentum")), vector(row.at("angular_momentum")),
                      basis(row.at("rotation")), basis(row.at("inverse_inertia")), 1.f / mass};
        inverse_mass.compare(body.inverse_mass, scalar(row.at("inverse_mass")), line);
        const auto& observed = row.at("forces");
        std::array<glm::vec3, 64> forces;
        if (!observed.is_array() || observed.empty() || observed.size() > forces.size())
            throw std::runtime_error("Invalid force count");
        std::transform(observed.begin(), observed.end(), forces.begin(), vector);
        // G 10099487 appends gravity last. Other forces are still inputs to this check.
        auto& down = forces[observed.size() - 1];
        const auto observed_gravity = down;
        down = gravity_force(mass);
        gravity.compare(down, observed_gravity, line);
        const auto speed = integrate_body(body, {forces.data(), observed.size()}, .01f);
        momentum.compare(body.momentum, vector(row.at("next_momentum")), line);
        velocity.compare(speed.linear, vector(row.at("velocity")), line);
        angular_velocity.compare(speed.angular, vector(row.at("angular_velocity")), line);
        position.compare(body.position, vector(row.at("next_position")), line);
        rotation.compare(body.rotation, basis(row.at("next_rotation")), line);
        ++count;
    }
    bool failed() const {
        return gravity.mismatches || inverse_mass.mismatches || momentum.mismatches || velocity.mismatches ||
               angular_velocity.mismatches || position.mismatches || rotation.mismatches;
    }
    json report() const {
        return {{"calls", count}, {"inverse_mass", inverse_mass.report()}, {"gravity", gravity.report()},
                {"momentum", momentum.report()}, {"velocity", velocity.report()}, {"angular_velocity", angular_velocity.report()},
                {"position", position.report()}, {"rotation", rotation.report()}};
    }
};
} // namespace

json verify_motion(const Installation& game, std::string_view course, std::string_view player,
                   const fs::path& trace, const fs::path& input_output) {
    TraceReader input(trace);
    if (input.polls) throw std::runtime_error("Use --play-input with a keyboard recording");
    const RideSurface surface(game, course);
    KeyTrace keyboard;
    Check materials;
    StepTrace physics;
    std::optional<RideTrace> ride;
    std::optional<RideSurfaceSample> material;
    std::vector<CourseGate> gates;
    std::optional<glm::vec3> older;
    bool finished = false;
    if (input.includes_contacts) {
        ride.emplace(RiderConfig(game, player));
        gates = read_course_gates(game.require(course_content_directory(course) + "object_data.txt"), surface.terrain());
    }
    const float mass = ride ? ride->tuning.mass : rider_mass(read_settings(game.require(player)));
    json row;
    std::string recorded;
    while (input.next(row)) {
        if (row.contains("keys")) {
            keyboard.poll(row, input.line);
            if (!input_output.empty()) {
                recorded += row.dump();
                recorded += '\n';
            }
        } else if (row.contains("point")) {
            const auto point = vector(row.at("point"));
            const auto& word = row.at("tile");
            if (!word.is_number_unsigned() || word > UINT32_MAX) throw std::runtime_error("Invalid material word");
            const auto sample = surface.sample(point.x, point.z);
            materials.compare(sample.packed_word(), word.get<std::uint32_t>(), input.line);
            if (ride) {
                if (material) throw std::runtime_error("Unpaired material observation");
                material = sample;
            }
        } else if (row.contains("position")) {
            physics.step(row, input.line, mass);
            if (ride) {
                if (!material) throw std::runtime_error("Missing material observation for force calculation");
                if (finished) ride->step(row, *material, surface.terrain(), keyboard.state.finish_turn(), input.line);
                else {
                    ride->step(row, *material, surface.terrain(), keyboard.state, input.line);
                    // Use observed endpoints only in the isolated operation check.
                    // G 10084ae6 notifies the rider after this step's forces.
                    if (row.contains("finish")) {
                        const auto& end = row.at("finish");
                        const auto previous = vector(end.at("previous"));
                        const auto current = vector(end.at("position"));
                        for (const auto& gate : gates)
                            if (gate.stage == 3 && crosses_race_gate(gate, older.value_or(previous), current))
                                finished = true;
                        older = previous;
                    }
                }
                material.reset();
            }
        } else throw std::runtime_error("Unknown motion record at line " + std::to_string(input.line));
    }
    auto integration = physics.report();
    const bool failed = materials.mismatches || keyboard.steering.mismatches || keyboard.flags.mismatches ||
                        physics.failed() || (ride && ride->failed());
    const bool partial = ride && (ride->response.missing_substeps || material);
    json result{{"status", failed ? "FAIL" : partial ? "PARTIAL" : "PASS"}, {"course", course}, {"player", player},
                {"scope", "Independent observations, not a closed-loop race or a swept scenery test"},
                {"keyboard", keyboard.report()}, {"material_words", materials.report()}, {"integration", std::move(integration)}};
    if (ride) result["forces_and_contact"] = ride->report();
    if (!input_output.empty()) {
        const json header{{"version", 1}, {"game", game_digest}, {"host", host_digest}, {"polls", keyboard.steering.samples}};
        std::ofstream output(input_output, std::ios::binary | std::ios::noreplace);
        if (!output) throw std::runtime_error("Select a new input filename: " + input_output.string());
        output << header.dump() << '\n' << recorded;
        output.close();
        if (!output) throw std::runtime_error("Failed writing keyboard recording: " + input_output.string());
        result["input_file"] = input_output.string();
    }
    return result;
}

namespace {
int integer(const json& value) {
    if (!value.is_number_integer() || value < 0 || value > INT32_MAX)
        throw std::runtime_error("Invalid state in ride trace");
    return value.get<int>();
}

void compare_pair(Check& check, glm::vec3 first, glm::vec3 second, const json& expected, unsigned line) {
    require_array(expected, 6);
    for (int axis = 0; axis < 3; ++axis) {
        check.compare(first[axis], scalar(expected[axis]), line);
        check.compare(second[axis], scalar(expected[axis + 3]), line);
    }
}

struct StaticProbeComparison {
    Check present, depth, normal;
    void step(const json& contact, const BoardProbeHeights& heights, std::span<const RideObject> objects,
              const std::array<SceneryContact, 4>& observed, unsigned line) {
        RideBody pose{};
        pose.position = vector(contact.at("position"));
        pose.rotation = basis(contact.at("rotation"));
        const auto predicted = ride_object_contacts(pose, heights, objects);
        const float absent = std::numeric_limits<float>::max();
        for (std::size_t i = 0; i < predicted.size(); ++i) {
            present.compare(predicted[i].depth != absent, observed[i].depth != absent, line);
            if (predicted[i].depth == absent || observed[i].depth == absent) continue;
            depth.compare(predicted[i].depth, observed[i].depth, line);
            normal.compare(predicted[i].normal, observed[i].normal, line);
        }
    }
    json report() const {
        return {{"scope", "Independent static meshes at the observed pose; not used as trajectory inputs"},
                {"presence", present.report()}, {"depth", depth.samples ? depth.report() : json(nullptr)},
                {"normal", normal.samples ? normal.report() : json(nullptr)}};
    }
};

RideAnimation read_animation(const json& surface, const json& row) {
    const auto& dispatch = surface.at("dispatch");
    const auto& force = row.at("force_input");
    const auto& input = row.at("response_input");
    const auto& jump = row.at("jump");
    const auto& states = dispatch.at("states");
    const auto& pending = surface.at("pending");
    require_array(states, 2);
    require_array(pending, 2);
    const auto& angles = jump.at("spin_flip");
    require_array(angles, 2);
    const auto& air = surface.at("air_control");
    require_array(air, 2);
    if (integer(air[1]) > 1) throw std::runtime_error("Invalid fall flag");
    // G 10096229..10096241 defers a queued impact while either the
    // controller or its animation is still changing stance.
    const int queued = integer(states[0]), current = integer(states[1]);
    const int animation = integer(dispatch.at("animation"));
    const int entry = queued == 12 || current == 9 || animation == 9 ? current : queued;
    const auto h = vector(row.at("contact").at("heights"));
    return {entry, integer(pending[1]), integer(pending[0]), animation,
            scalar(dispatch.at("seconds")), scalar(angles[0]), scalar(angles[1]), scalar(surface.at("pitch")),
            scalar(force.at("direction_scale")), flag(surface, "reversed"), air[1] == 1, flag(input, "suppress_drag"),
            {h.x, h.y, h.z}, row.contains("balance") ? vector(row.at("balance").at("target")) : vector(input.at("target")),
            {flag(jump, "moving"), scalar(jump.at("pulse")), scalar(angles[0]), scalar(angles[1])}};
}

// Do not share simulation state with the trace-fed branch. Only the raw
// keyboard events are allowed to enter this run, including countdown and runout.
struct KeyboardRide {
    explicit KeyboardRide(LiveRide& replay) : live(replay) {}

    LiveRide& live;
    Check position, velocity, rotation, probes, contact;
    unsigned steps = 0, exact_prefix = 0, finish_observation = 0;
    json first_probe_error;

    void compare(const json& row, unsigned line) {
        const auto& frame = live.frame();
        const auto& original = row.at("finish");
        const auto& linear = original.at("velocity");
        require_array(linear, 6);
        position.compare(frame.position, vector(original.at("position")), line);
        for (int i = 0; i < 3; ++i) velocity.compare(frame.velocity[i], scalar(linear[i]), line);
        const auto basis_expected = basis(row.at("after_normalize"));
        for (int i = 0; i < 9; ++i) rotation.compare(frame.rotation[i % 3][i / 3], basis_expected[i], line);
        const auto& heights = row.at("contact").at("heights");
        require_array(heights, 3);
        for (int i = 0; i < 3; ++i) probes.compare(frame.probe_heights[i], scalar(heights[i]), line);
        if (probes.mismatches && first_probe_error.is_null())
            first_probe_error = {{"tick",frame.tick}, {"observed",heights}, {"computed",frame.probe_heights}};
        contact.compare(frame.airborne, flag(row.at("contact"), "no_contact"), line);
        ++steps;
        if (frame.phase == RacePhase::finished && !finish_observation) finish_observation = steps;
        if (!position.mismatches && !rotation.mismatches && !velocity.mismatches && !contact.mismatches)
            exact_prefix = steps;
    }

    json report(unsigned sequence_error_line) const {
        return {{"ticks",steps}, {"exact_motion_prefix",exact_prefix}, {"position",position.report()},
                {"rotation",rotation.report()}, {"velocity",velocity.report()}, {"contact",contact.report()},
                {"probe_heights",probes.report()}, {"first_probe_error",first_probe_error}, {"final",live.report()},
                {"finish_observation",finish_observation}, {"sequence_error_line",sequence_error_line}};
    }
};

// Never repair a diverging pose with the next reference position. Older
// recordings omitted overlap decisions and can only prove the preceding prefix.
struct RideChain {
    RideRecovery recovery;
    std::vector<RecoveryPath> paths;
    RideStartTuning tuning;
    std::optional<HalfpipeRide> pipe;
    unsigned recoveries = 0;
    Check position, rotation, momentum, velocity, cached, collision, targets, contact;
    unsigned ticks = 0, pushes = 0, jumps = 0, impacts = 0, separations = 0;
    bool missing_overlap = false;
    StaticProbeComparison meshes;

    RideChain(RideSpawn spawn, std::vector<RecoveryPath> paths, RideStartTuning tuning)
        : recovery(spawn), paths(std::move(paths)), tuning(tuning) {}

    void step(DownhillState& state, const DownhillSettings& settings, const RideSurface& surface,
              const RideObjects& objects, const RideInputState& keys, const json& dispatch, const json& row, unsigned line) {
        if (!row.contains("finish") || !row.contains("jump") || !dispatch.contains("dispatch"))
            throw std::runtime_error("Expected a complete downhill observation with animation inputs");
        // G 10098ace checks the level flag before applying the previous
        // forecast and selecting a new wall. Never switch modes from a trace.
        if (flag(row.at("force_input"), "halfpipe") != pipe.has_value())
            throw std::runtime_error("Halfpipe flag differs from the selected course and weather at line " +
                                     std::to_string(line));
        const auto animation = read_animation(dispatch, row);
        const auto& probes = row.at("contact");
        RideIntersections intersections{};
        if (pipe) intersections.event.pipe = &*pipe;
        intersections.scenery = read_scenery(probes.at("scenery"));
        meshes.step(probes, animation.heights, objects.objects(), intersections.scenery, line);
        if (missing_overlap) return;
        SweepHit candidate;
        if (row.contains("sweep")) {
            const auto& hit = row.at("sweep");
            candidate = {scalar(hit.at("fraction")), vector(hit.at("normal")), vector(hit.at("offset"))};
            if (!(candidate.fraction >= 0 && candidate.fraction < 1)) throw std::runtime_error("Invalid sweep fraction");
            intersections.solids = {&candidate, 1};
        }
        std::array<bool, 128> decisions;
        if (row.contains("overlap")) {
            const auto& overlap = row.at("overlap");
            intersections.separation_normal = vector(overlap.at("normal"));
            const auto& retries = overlap.at("retries");
            if (!retries.is_array() || retries.size() > decisions.size()) throw std::runtime_error("Invalid retry count");
            unsigned clear = 0;
            for (std::size_t i = 0; i < retries.size(); ++i) {
                if (clear == 5 || integer(retries[i]) > 1) throw std::runtime_error("Invalid overlap decision");
                decisions[i] = retries[i] == 1;
                clear += !decisions[i];
            }
            if (clear != 5) throw std::runtime_error("Incomplete overlap decisions");
            intersections.retry_overlaps = {decisions.data(), retries.size()};
            ++separations;
        } else if (row.at("jump").at("position") != row.at("response").at("position")) {
            missing_overlap = true;
            return;
        }

        // G 10096aa3: leaving a fall calls 10085170 before force sampling.
        // Only the transition comes from the trace; the marker is ours.
        if (animation.entry_state == 11 && animation.state == 1) {
            recovery.queue(RecoveryCause::fall);
            recovery.apply(state, surface.terrain(), tuning, animation.reversed);
            if (pipe) pipe->reset();
            ++recoveries;
        }
        // +438/+444 are sampled on entry to the force branch. Yaw and
        // pitch increments occur later, before the trial integration.
        compare_pair(targets, state.targets.yaw, state.targets.pitch, dispatch.at("targets"), line);
        const auto result = step_downhill(state, settings, surface, keys, animation, intersections);
        recovery.observe(paths, state.body.position);
        ++ticks;
        pushes += result.released_push;
        jumps += animation.jump.pulse > 0;
        impacts += result.impact.has_value();
        collision.compare(result.impact.has_value(), row.contains("sweep"), line);
        if (result.impact && row.contains("sweep")) {
            collision.compare(result.impact->impulse, vector(row.at("sweep").at("impulse")), line);
            collision.compare(result.falling, flag(row.at("sweep"), "falling"), line);
        }
        collision.compare(result.integrated_seconds, scalar(row.at("response_input").at("seconds")), line);
        const auto& expected = row.at("finish");
        position.compare(state.body.position, vector(expected.at("position")), line);
        position.compare(result.previous_position, vector(expected.at("previous")), line);
        rotation.compare(state.body.rotation, basis(row.at("after_normalize")), line);
        compare_pair(momentum, state.body.momentum, state.body.angular_momentum, expected.at("momentum"), line);
        compare_pair(velocity, state.velocity.linear, state.velocity.angular, expected.at("velocity"), line);
        const auto& cache = expected.at("cache");
        require_array(cache, 5);
        const auto& motion = state.motion;
        const float values[]{motion.speed, motion.clearance, motion.previous_clearance, motion.support_force, motion.acceleration};
        for (unsigned i = 0; i < 5; ++i) cached.compare(values[i], scalar(cache[i]), line);
        cached.compare(motion.smoothed_acceleration, vector(expected.at("smooth")), line);
        contact.compare(motion.no_contact, flag(probes, "no_contact"), line);
        contact.compare(result.contact.scenery_contact, flag(probes, "scenery_contact"), line);
    }

    bool failed() const {
        return position.mismatches || rotation.mismatches || momentum.mismatches || velocity.mismatches ||
               cached.mismatches || collision.mismatches || targets.mismatches || contact.mismatches;
    }
};
} // namespace

json verify_ride(const Installation& game, std::string_view course, std::string_view player,
                 std::string_view board, std::string_view weather, const fs::path& trace, bool goofy) {
    TraceReader input(trace);
    if (!input.includes_contacts) throw std::runtime_error("Expected a complete downhill observation");
    const RideSurface surface(game, course);
    const auto& terrain = surface.terrain();
    const RiderConfig config(game, player);
    const auto settings = read_downhill_settings(config, {game, board});
    const RideObjects objects(game, terrain, course, weather);
    const auto spawn = read_solo_spawn(game, course);
    const auto tuning = read_start_tuning(config);
    auto state = start_downhill(terrain, start_body(terrain, spawn, tuning, goofy));
    KeyTrace keyboard;
    RideChain chain(spawn, read_recovery_paths(game, course), tuning);
    LiveRide live(game, course, player, board, weather, false, RaceDistance::Full, goofy);
    // Share the configuration decision, never the active wall, torque or
    // saved velocity. These two simulations can diverge on any tick.
    if (live.uses_halfpipe())
        chain.pipe.emplace(game, course_content_directory(course), terrain, settings.forces.mass);
    KeyboardRide independent(live);
    json row, dispatch;
    std::optional<RideInputState> runout;
    unsigned pending_poll_line = 0, sequence_error_line = 0;
    const auto note_sequence_error = [&](unsigned line) {
        if (!sequence_error_line) sequence_error_line = line;
    };
    while (input.next(row)) {
        if (row.contains("keys")) {
            if (pending_poll_line) note_sequence_error(pending_poll_line);
            const auto actions = keyboard.poll(row, input.line);
            const auto& frame = live.frame();
            // Countdown polls do not dispatch motion. Once released, every
            // simulated poll (including runout) needs its own observed step.
            pending_poll_line = frame.released && (!frame.terminal() || frame.crossed_finish()) ? input.line : 0;
            if (frame.crossed_finish()) {
                runout = keyboard.state.finish_turn();
                live.ride_out(actions);
            } else live.step(actions);
        } else if (row.contains("point") && dispatch.is_null()) {
            if (!pending_poll_line) note_sequence_error(input.line);
            std::swap(dispatch, row);
        } else if (row.contains("position") && !dispatch.is_null()) {
            chain.step(state, settings, surface, objects, runout ? *runout : keyboard.state, dispatch, row, input.line);
            independent.compare(row, input.line);
            dispatch = nullptr;
            pending_poll_line = 0;
        } else throw std::runtime_error("Unexpected ride event at line " + std::to_string(input.line));
    }
    if (!dispatch.is_null() || !chain.ticks) throw std::runtime_error("Incomplete ride observation");
    if (pending_poll_line) note_sequence_error(pending_poll_line);
    if (input.polls && input.polls != keyboard.steering.samples)
        throw std::runtime_error("Keyboard poll count does not match the motion trace header");
    const bool failed = chain.failed() || keyboard.flags.mismatches || keyboard.steering.mismatches;
    const bool partial = independent.exact_prefix != independent.steps || independent.probes.mismatches ||
                         chain.missing_overlap || chain.meshes.present.mismatches ||
                         chain.meshes.depth.mismatches || chain.meshes.normal.mismatches;
    return {{"status", failed ? "FAIL" : partial ? "PARTIAL" : "PASS"},
            {"scope", "One solo start, native recovery markers; observed animation, sweep and probe intersections"},
            {"auto_recoveries", chain.recoveries},
            {"course", course}, {"player", player}, {"board", board}, {"weather", weather}, {"goofy", goofy},
            {"halfpipe", chain.pipe.has_value()}, {"objects", objects.objects().size()},
            {"static_meshes", chain.meshes.report()},
            {"keyboard_only", independent.report(sequence_error_line)},
            {"keyboard", keyboard.report()}, {"ticks", chain.ticks}, {"pushes", chain.pushes}, {"jumps", chain.jumps},
            {"sweeps", chain.impacts}, {"separations", chain.separations}, {"missing_overlap", chain.missing_overlap},
            {"position", chain.position.report()}, {"rotation", chain.rotation.report()}, {"velocity", chain.velocity.report()},
            {"momentum", chain.momentum.report()}, {"cache", chain.cached.report()}, {"contact", chain.contact.report()},
            {"collision", chain.collision.report()}, {"turn_targets", chain.targets.report()}};
}

json play_recorded_input(const fs::path& recording) {
    TraceReader input(recording);
    if (!input.polls) throw std::runtime_error("Expected a keyboard recording from --record-input");
    KeyTrace keyboard;
    json row;
    while (input.next(row)) keyboard.poll(row, input.line);
    if (keyboard.steering.samples != input.polls) throw std::runtime_error("Keyboard recording length mismatch");
    return keyboard.report();
}
} // namespace boarder
