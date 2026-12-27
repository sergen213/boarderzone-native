#include "jump_charge.hpp"
#include "installation.hpp"
#include "ride_finish.hpp"
#include "rider_config.hpp"
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace {
using namespace boarder;
constexpr JumpTuning stock{0.4f, 0.85f, 0.04f, 250};
void check(bool ok, const char* message) { if (!ok) throw std::logic_error(message); }

JumpCharge release_after(unsigned held) {
    JumpCharge state;
    for (unsigned i = 0; i < held; ++i)
        check(!state.step(stock, JumpInput::held), "Impulse before release");
    check(!state.step(stock, JumpInput::released), "Early stock impulse");
    return state;
}

void timing() {
    auto state = release_after(0);
    check(state.release == JumpRelease::none && !state.pending, "Released from idle");
    state.step(stock, JumpInput::held);
    state.step(stock, JumpInput::deferred);
    check(state.charging && state.load_time == 0, "Press or state mismatch advanced timer");
    state.step(stock, JumpInput::released);
    check(state.load_time == 0.01f && !state.load_fraction && state.pending == 0.7f && state.move_time == 0.01f,
          "One-tick tap did not separate display, pending and move timers");
    for (int i = 0; i < 3; ++i)
        check(!state.step(stock, JumpInput::deferred), "Transferred at or before threshold");
    check(state.step(stock, JumpInput::deferred) == 0.7f && !state.pending, "Missed first tick over threshold");
    check(!state.step(stock, JumpInput::released), "Repeated transfer");
    const auto eight = release_after(8);
    check(eight.release == JumpRelease::short_tap && eight.load_fraction == 0.45647058f && eight.pending == 0.7f,
          "Rounded eighth tick up to 0.08");
    const auto nine = release_after(9);
    check(nine.release == JumpRelease::charged && nine.pending == 0.4635294f, "Wrong first charged release");
    check(release_after(85).pending == 0.99999964f && release_after(86).pending == 1, "Wrong saturation tick");
}

void charge_rounding() {
    // At 97 ticks both original charge calculations reach a float midpoint
    // with 53-bit arithmetic. Extended precision rounds one float lower.
    constexpr JumpTuning tuning{.008390819f, 1.2f, .049999997f, 250};
    JumpCharge state;
    for (int i = 0; i < 97; ++i) state.step(tuning, JumpInput::held);
    check(!state.step(tuning, JumpInput::released) &&
          state.load_fraction == .80994105f && state.pending == .80994105f,
          "Meter or pending jump lost the 53-bit charge rounding");

    // The fifth update exceeds the duration even though its float store
    // equals the duration. Comparing the stored timer would delay takeoff.
    for (int i = 0; i < 3; ++i)
        check(!state.step(tuning, JumpInput::deferred), "Transferred before crossing the move duration");
    check(state.step(tuning, JumpInput::deferred) == .80994105f && state.move_time == tuning.move_time,
          "Transfer used the rounded timer or changed the charged pulse");
}

void impulses() {
    JumpContact contact{{0, 1, 0}, {0, 0.5f, 0}, 0.5f, 0.25f, 1.5f, 1};
    check(jump_impulse(stock, 0, contact) == glm::vec3(0), "Minimum clamp generated an idle impulse");
    check(jump_impulse(stock, 1, contact) == glm::vec3(0, -187.5f, 0), "Wrong projection or impulse direction");
    contact.offset = 4;
    check(jump_impulse(stock, 0.5f, contact).y == -187.5f, "Contact maximum applied after scaling");
    check(jump_impulse(stock, 1, contact).y == -250, "Exceeded rider limit");
    contact.offset = -1;
    check(jump_impulse(stock, 1, contact).y == -100, "Lost initial fraction floor");
    contact.minimum = 0.5f;
    check(jump_impulse(stock, 1, contact).y == -125, "Lost contact minimum");
}

struct Directory {
    fs::path root;
    Directory() {
        auto pattern = (fs::temp_directory_path() / "boarder-jump-XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::runtime_error("Cannot create jump fixture");
        root = pattern;
    }
    ~Directory() { std::error_code error; fs::remove_all(root, error); }
};

void configuration() {
    Directory temp;
    const auto directory = temp.root / "Data/Characters";
    fs::create_directories(directory / "Test");
    const auto general = directory / "plrgencnf.txt";
    const auto player = directory / "Test/plrcnf.txt";
    constexpr auto name = "data/characters/test/plrcnf.txt";
    auto settings = [&](std::string_view initial, std::string_view load, std::string_view move) {
        std::ofstream(general) << "jump_init_magnitude_factor=" << initial << ";jump_max_load_time=" << load
                               << ";jump_move_time_len=" << move << ';';
    };
    std::ofstream(general) << "jump_init_magnitude_factor=0.5;jump_max_load_time=1;jump_max_load_time=0.2;"
                              "jump_move_time_len=0.04;jump_move_time_len=0.005;Jump_move_time_len=1;"
                              "jump_move_up=0.1;jump_move_up=0.25;spin_scale=1;spin_scale=2;Spin_scale=bad;"
                              "flip_scale=1;flip_scale=0;";
    std::ofstream(player) << "max_jump_impulse=200;max_jump_impulse=310;MAX_JUMP_IMPULSE=0;";
    const Installation game(temp.root);
    const auto report = inspect_jump_charge(game, name, 10);
    check(report.at("ticks_after_release_to_transfer") == 0 && report.at("release_state") == 5 &&
          report.at("impulse_magnitude_if_contact_factor_is_one") == 232.49998f, "Ignored installed tuning");
    check(inspect_jump_charge(game, name, 0).at("ticks_after_release_to_transfer").is_null(), "Idle reported a transfer");
    const auto launch = read_ride_finish_tuning({game, name});
    check(launch.move_up == .25f && launch.spin_scale == 2 && launch.flip_scale == 0,
          "Jump lift or rotation ignored the last exact assignment");
    auto reject = [&] {
        try { read_jump_tuning(game, name); } catch (const std::runtime_error&) { return; }
        throw std::logic_error("Accepted invalid jump settings");
    };
    settings("1.1", "1", "0.1"); reject();
    settings("0.5", "-0.1", "0.1"); reject();
    settings("0.5", "1", "-0.1"); reject();
    settings("0.5", "1", "0.1");
    std::ofstream(player) << "max_jump_impulse=nan;max_jump_impulse=310;"; reject();
    std::ofstream(player) << "max_jump_impulse=-1;"; reject();
    std::ofstream(player) << "mass=50;Max_jump_impulse=1;";
    std::ofstream(general) << "jump_move_time_len=bad;jump_move_time_len=0.04;"; reject();
    std::ofstream(general) << "jump_max_load_time=2;jump_max_load_time=0;";
    const auto instant = inspect_jump_charge(game, name, 10);
    check(instant.at("impulse_magnitude_if_contact_factor_is_one") == 450 &&
          instant.at("ticks_after_release_to_transfer") == 4,
          "Zero charge time did not saturate the jump independently of transfer delay");
    std::ofstream(general) << "jump_move_time_len=0.04;Jump_max_load_time=0;";
    const auto partial = inspect_jump_charge(game, name, 10);
    check(partial.at("transfer_fraction") == .62f,
          "Omitting charge time used the zero-time rule or lost the original initial fraction");
    std::ofstream(general) << "jump_move_time_len=0.04;jump_move_time_len=0;";
    check(inspect_jump_charge(game, name, 1).at("ticks_after_release_to_transfer") == 0,
          "Zero movement duration delayed a tap");
    try { read_ride_finish_tuning({game, name}); } catch (const std::runtime_error&) { return; }
    throw std::logic_error("Jump lift accepted zero movement duration");
}
} // namespace

int main() {
    try { timing(); charge_rounding(); impulses(); configuration(); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
