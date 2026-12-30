#include "downhill_sound.hpp"
#include "arcade.hpp"
#include "career.hpp"
#include "live_audio.hpp"
#include "network_field.hpp"
#include "race_field.hpp"
#include "race_timing.hpp"
#include "live_ride.hpp"
#include "path_report.hpp"
#include "review_actor.hpp"
#include "ride_audio.hpp"
#include "ride_sound_event.hpp"
#include "sound.hpp"
#include "sound_bounds.hpp"
#include "sound_residents.hpp"
#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <fstream>
#include <iostream>
#include <optional>
#include <random>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace {
using namespace boarder;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

struct Fixture {
    fs::path root = fs::temp_directory_path() / ("boarderzone-downhill-" + std::to_string(std::random_device{}()));
    Fixture() { check(fs::create_directory(root), "Cannot create audio fixture"); }
    ~Fixture() {
        std::error_code error;
        fs::remove_all(root, error);
    }

    void sliding_snow() const {
        au("ride.au", 441, 0x90);
        fs::create_directories(root / "Data/Characters");
        std::ofstream(root / "Data/Characters/PlrSndCnf.txt") << "a=100; c=1; player_attenuation_floor=1;";
        std::ofstream(root / "Course.txt") << R"(materials_file="Layers.txt";)";
        std::ofstream layers(root / "Layers.txt");
        for (unsigned i = 0; i < 16; ++i)
            layers << R"(Material_Entry { Config_Entry { material_file="Snow.txt"; }; };)";
        std::ofstream(root / "Snow.txt") << R"(material_name="snow"; sound_riding="ride.au";)";
    }

    void wind(bool patterned_whistle = false, unsigned whistle_frames = 121) const {
        fs::create_directories(root / "Data/GENERAL");
        fs::create_directories(root / "Data/snd");
        std::ofstream settings(root / "Data/GENERAL/Object_Classes.txt");
        settings.exceptions(std::ios::badbit | std::ios::failbit);
        settings << "Wind_Sound {\nsound_inertia = 0.02;\n";
        auto curve = [&](const char* prefix, float maximum, float height, float speed) {
            settings << prefix << "vol_min = 0;\n"
                     << prefix << "vol_max = " << maximum << ";\n"
                     << prefix << "h_vol_fact = " << height << ";\n"
                     << prefix << "v_vol_fact = " << speed << ";\n";
        };
        curve("humm_", 0.06f, 0, 0.003f);
        curve("whistle_", 0.2f, 0.02f, 0);
        curve("camera_humm_", 0.4f, 0, 0.01f);
        curve("camera_whistle_", 0.1f, 0.005f, 0.0006f);
        settings << "};\n";

        // Unsigned PCM: hum is positive on the left only; whistle is negative mono.
        auto wav = [&](const char* file, unsigned channels, unsigned rate) {
            std::ofstream out(root / "Data/snd" / file, std::ios::binary);
            out.exceptions(std::ios::badbit | std::ios::failbit);
            auto little = [&](unsigned value, unsigned bytes) {
                for (unsigned i = 0; i < bytes; ++i) out.put(static_cast<char>(value >> (8 * i)));
            };
            // Match the original whistle's odd, unpadded final data chunk.
            const unsigned frames = channels == 1 ? whistle_frames : 120;
            out << "RIFF";
            little(36 + frames * channels, 4);
            out << "WAVEfmt ";
            little(16, 4);
            little(1, 2);
            little(channels, 2);
            little(rate, 4);
            little(rate * channels, 4);
            little(channels, 2);
            little(8, 2);
            out << "data";
            little(frames * channels, 4);
            for (unsigned i = 0; i < frames; ++i) {
                const int whistle = patterned_whistle && i < 60 ? 192 : 64;
                out.put(static_cast<char>(channels == 2 ? 192 : whistle));
                if (channels == 2) out.put(static_cast<char>(128));
            }
        };
        wav("wind_humm.wav", 2, 6000);
        wav("wind_whistle.wav", 1, 11025);
    }

    void au(const char* name, unsigned frames, unsigned left, std::optional<unsigned> right = {},
            unsigned invert_after = 0) const {
        const auto file = root / name;
        fs::create_directories(file.parent_path());
        std::ofstream out(file, std::ios::binary);
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out << ".snd";
        const unsigned channels = right ? 2 : 1;
        for (unsigned field : {24u, channels * frames, 1u, 22050u, channels})
            for (int shift : {24, 16, 8, 0}) out.put(static_cast<char>(field >> shift));
        for (unsigned i = 0; i < frames; ++i) {
            const unsigned invert = invert_after && i >= invert_after ? 0x80 : 0;
            out.put(static_cast<char>(left ^ invert));
            if (right) out.put(static_cast<char>(*right ^ invert));
        }
    }
};

// Inspect actual mixed frames, not call counts or wall-clock durations. Only
// the callback writes data, and the game thread reads it after pausing.
struct Monitor {
    std::vector<float> data;
    std::atomic<std::size_t> used = 0;
    int rate = 0;

    static void SDLCALL record(void* user, const SDL_AudioSpec*, float* samples, int bytes) {
        auto& self = *static_cast<Monitor*>(user);
        const auto offset = self.used.load();
        const auto count = std::min(self.data.size() - offset, bytes / sizeof(float));
        std::copy_n(samples, count, self.data.data() + offset);
        self.used = offset + count;
    }

    void attach(DownhillSound& sound) {
        sound.pause(true);
        SDL_AudioSpec spec;
        check(SDL_GetAudioDeviceFormat(sound.device(), &spec, nullptr) && spec.channels == 2,
              "Expected stereo dummy playback");
        rate = spec.freq;
        data.resize(2 * rate / 8);
        check(SDL_SetAudioPostmixCallback(sound.device(), record, this), "Cannot monitor rider device");
    }

    void capture(DownhillSound& sound, int ms) {
        check(SDL_AudioDevicePaused(sound.device()), "Dispatch or reset unpaused rider effects");
        used = 0;
        sound.pause(false);
        const auto target = std::size_t(2 * rate * ms / 1000);
        const auto deadline = SDL_GetTicks() + 2000;
        while (used < target && SDL_GetTicks() < deadline) SDL_Delay(1);
        sound.pause(true);
        check(used >= target, "Dummy playback did not reach requested audio frame");
    }

    void expect(int ms, float left, float right, const char* message) const {
        // 0x90 and 0x10 decode to +/-15996. Allow for SDL rate conversion.
        constexpr float amplitude = 15996.f / 32768;
        const auto offset = 2 * (rate * ms / 1000);
        check(std::abs(data[offset] - left * amplitude) < 0.003f &&
                  std::abs(data[offset + 1] - right * amplitude) < 0.003f,
              message);
    }
};

void playback() {
    Fixture files;
    files.au("Ride.AU", 441, 0x90, 0xff); // 20 ms, left only
    files.au("Turn.au", 441, 0xff, 0x90);
    files.au("ice.au", 441, 0x10, 0xff);
    files.au("hit.au", 1764, 0x90, 0xff); // 80 ms at the file rate
    files.au("stop.au", 1764, 0xff, 0x90);
    const Installation game(files.root);
    Monitor monitor;
    constexpr auto missing = "Disconnected ride speakers";
    set_audio_output(missing);
    DownhillSound sound(game);
    monitor.attach(sound);
    check(sound.output_warning().contains(missing) && sound.output_warning().contains("system default") &&
              audio_output() == missing,
          "Missing ride output was silently replaced");
    check(!sound.has_wind() && sound.update_wind({0, 4, 0}, 6).whistle == 0,
          "Missing wind resources must leave rider playback usable");

    RideAudioUpdate event{};
    event.riding = {"ride.au", 0.5f, 1, true};
    event.canting = {"turn.au", 0.25f, 1, true};
    sound.update(event);
    monitor.capture(sound, 70);
    monitor.expect(55, 0.5f, 0.25f, "Independent loops did not continue across sample wraps");
    // Both constant channels must remain audible across every device-buffer
    // boundary, not only at a sample in the middle of a later buffer.
    for (int i = monitor.rate / 1000; i < monitor.rate * 70 / 1000; ++i)
        check(monitor.data[2 * i] > .2f && monitor.data[2 * i + 1] > .1f,
              "Resampler ran out of loop samples during a device callback");

    event.riding = {"ride.au", 1.5f, 1, false};
    event.canting = {"turn.au", 0, 1, false};
    sound.update(event);
    monitor.capture(sound, 30);
    monitor.expect(15, 1, 0, "Loop gain change, silence or source volume ceiling");

    event.riding = {"ice.au", 0.5f, 1, true};
    event.canting = {};
    sound.update(event);
    monitor.capture(sound, 30);
    monitor.expect(15, -0.5f, 0, "Material replacement did not stop previous loop");

    event = {};
    event.edge = RideAudioEdge::jump;
    event.impact = {"hit.au", 0.25f, 2, true};
    sound.update(event);
    sound.update(event); // Retrigger the same handle, don't stack it.
    event.edge = RideAudioEdge::crunch;
    event.impact.base_volume = 0.125f;
    sound.update(event);
    event.edge = RideAudioEdge::landing;
    event.impact.base_volume = 0.5f;
    event.full_stop = {"stop.au", 0.5f, 1, true};
    sound.update(event);
    sound.update({}); // A quiet dispatch must not cut off one-shots.
    monitor.capture(sound, 110);
    monitor.expect(20, 0.875f, 0.5f, "Wrong simultaneous impact, crunch, jump or stop mix");
    monitor.expect(60, 0, 0.5f, "Pitch multiplier did not halve impact duration");
    monitor.expect(100, 0, 0, "One-shot continued past EOF");

    event.riding = {"ride.au", 1, 1, true};
    sound.update(event);
    sound.reset();
    event = {};
    event.riding = {"ride.au", 1, 1, false};
    sound.update(event);
    monitor.capture(sound, 30);
    monitor.expect(15, 0, 0, "Reset retained queued effects or a volume update restarted a loop");
}

void publish_listener(DownhillSound& sound, const RideListener& view, bool dispatch = true) {
    sound.update_listener(view, dispatch);
    if (dispatch) sound.finish_spatial_dispatch();
}

void spatial_playback() {
    Fixture files;
    files.au("ride.au", 441, 0x90);
    files.au("impact.au", 44100, 0x90);
    const Installation game(files.root);
    Monitor monitor;
    DownhillSound sound(game, nullptr, 0.125f);
    monitor.attach(sound);
    RideAudioUpdate event{};
    event.riding = {"ride.au", 0.5f, 1, true};
    event.impact = {"impact.au", 0.25f, 1, true};
    event.edge = RideAudioEdge::landing;
    publish_listener(sound, {{2, 1, 3}, {0, 0, 2}, {8, 1, 3}});
    sound.update(event);
    auto expect = [&](float left, float right, const char* message) {
        monitor.capture(sound, 30);
        monitor.expect(15, left, right, message);
    };
    // Quantize each source separately: loop 15 steps, landing 7.
    constexpr float near = 22.f / 64;
    expect(0, near, "Right-hand rider or configured source floor");
    publish_listener(sound, {{2, 1, 3}, {0, 1, -1}, {8, 1, 3}}, false);
    expect(0, near, "Between dispatches the playing sources must hold their previous stereo mix");
    publish_listener(sound, {{2, 1, 3}, {0, 1, -1}, {8, 1, 3}});
    expect(near, 0, "Turning the camera did not move both loop and playing impact");
    publish_listener(sound, {{}, {0, 0, 1}, {3, 0, std::sqrt(27.f)}});
    expect(near * 0.875f, near, "Off-axis balance did not use the cubic right projection");
    publish_listener(sound, {{}, {0, 0, 1}, {0, 0, 12}});
    constexpr float far = 9.f / 64;
    expect(far, far, "Increasing listener distance did not attenuate both voices");
    publish_listener(sound, {{}, {0, 0, 1}, {}});
    expect(2, 2, "Coincident listener must center and cap each source independently");
    // The HTL reciprocal multiplied by 0.11f leaves the cubic projection
    // just below unity. Ordinary normalization hard-pans this sample.
    publish_listener(sound, {{}, {0, 0, 1}, {-0.11f, 0, 0}});
    expect(2, 2.f / 64, "Negative pan did not truncate toward center after the HTL projection");
    publish_listener(sound, {{}, {0, 0, 1}, {0.11f, 0, 0}});
    expect(2.f / 64, 2, "Positive pan rounded up at the final channel step");
    sound.reset();
    event.impact = {};
    sound.update(event);
    expect(0.5f, 0.5f, "Reset retained listener gain, pan or impact tail");
}

void moving_sources() {
    Fixture files;
    fs::create_directories(files.root / "Data/snd");
    files.au("Data/snd/beep.au", 1764, 0x90);
    files.au("shot.au", 1764, 0x90); // 80 ms at normal speed
    const Installation game(files.root);
    Monitor monitor;
    static std::uint64_t now;
    now = 0;
    DownhillSound sound(game, [] { return now; });
    monitor.attach(sound);

    // Use half the original sound speed to make duration differences large
    // enough to observe in the stereo output, even with resampler padding.
    constexpr float half = 331.45f / 2;
    RideListener view{{}, {0, 0, 1}, {0, 0, 1}, {0, 0, half}, false};
    RideAudioUpdate event{};
    event.impact = {"shot.au", 1, 1, true};
    event.edge = RideAudioEdge::landing;
    publish_listener(sound, view);
    sound.update(event);
    monitor.capture(sound, 110);
    monitor.expect(100, 1, 1, "Receding board did not stretch an 80 ms impact to 120 ms");
    sound.reset();
     view.velocity.z = -half;
     publish_listener(sound, view);
     check(sound.rider_voice({"shot.au"}), "No moving rider line");
     sound.position_rider(0, view.rider, view.velocity);
     monitor.capture(sound, 100);
    monitor.expect(28, 1, 1, "Approaching rider line ended early");
    monitor.expect(55, 0, 0, "Approaching rider line did not end at double speed");

    sound.reset();
    view.chase = true;
    publish_listener(sound, view);
    sound.update(event);
    monitor.capture(sound, 110);
    monitor.expect(65, 1, 1, "Chase observer did not share the board's velocity");
    monitor.expect(95, 0, 0, "Chase observer stretched a co-moving impact");
    now += 2000;
    check(sound.collision({"shot.au", 1, 1, 7, {0, 0, -1}}), "No stationary collision");
    monitor.capture(sound, 90);
    monitor.expect(40, 1, 1, "Collision lost stationary source velocity");
    monitor.expect(67, 0, 0, "Moving observer did not raise collision pitch");

    sound.reset();
    now += 2000;
    view.velocity = {};
    publish_listener(sound, view, false);
    LiveFrame frame;
    frame.tick = 1;
    std::array<CourseGate, 1> gates{};
    gates[0].center = {6, 0, 0};
    check(sound.update_race(frame, std::array{0}, gates) == 1, "No spatial gate cue");
    monitor.capture(sound, 13);
    monitor.expect(8, 0, 22.f / 64, "First gate update ignored the placed sound origin");
    view.forward.z = -1;
    publish_listener(sound, view);
    monitor.capture(sound, 25);
    monitor.expect(14, 1, 0, "Gate tail did not retain panning after attenuation was disabled");
}

void moving_loop_resume() {
    Fixture files;
    files.au("ride.au", 5512, 0x90, {}, 2205); // 100 ms positive, then about 150 ms negative.
    const Installation game(files.root);
    Monitor monitor;
    DownhillSound sound(game, nullptr, 0);
    monitor.attach(sound);
    sound.set_effects_gain(0);
    constexpr float half = 331.45f / 2;
    RideListener view{{}, {0, 0, 1}, {6, 0, 0}, {-half, 0, 0}, false};
    publish_listener(sound, view);
    RideAudioUpdate event{};
    event.riding = {"ride.au", 1, 1, true};
    sound.update(event);
    monitor.capture(sound, 65); // At double rate the muted loop has crossed the sign change.
    monitor.expect(20, 0, 0, "Muted loop leaked audio");
    const auto muted_frames = monitor.used.load() / 2;

    sound.pause_network(true);
    sound.set_effects_gain(1);
    view.rider.x = -6;
    view.velocity = {};
    publish_listener(sound, view);
    monitor.capture(sound, 20);
    monitor.expect(15, 0, 0, "Updating a held loop made it audible before network resume");
    sound.pause_network(false);
    monitor.capture(sound, 15);
    monitor.expect(0, -22.f / 64, 0, "Resume played stale gain or pan instead of the retuned muted loop");
    monitor.expect(10, -22.f / 64, 0, "Muted loop did not advance at its Doppler rate");
    const auto resumed_frames = monitor.used.load() / 2;
    const int wrap = 250 - static_cast<int>((2 * muted_frames + resumed_frames) * 1000 / monitor.rate);
    check(wrap > 6 && wrap + 6 < 115, "Dummy buffer size left the loop wrap outside the comparison");

    event.riding.start = false;
    event.riding.base_volume = .5f;
    sound.update(event);
    view.rider.x = 6;
    publish_listener(sound, view);
    monitor.capture(sound, 115);
    monitor.expect(0, 0, -11.f / 64, "Loop update left old gain or pan in the resumed audio");
    monitor.expect(wrap - 6, 0, -11.f / 64, "Loop wrapped early after its rate or pause state changed");
    monitor.expect(wrap + 6, 0, 11.f / 64, "Retuned loop did not wrap at the remaining phase");
}

void spatial_speech_start() {
    Fixture files;
    files.au("line.au", 2426, 0x90); // 110 ms at the file rate
    files.au("stop.au", 2426, 0xff, 0x90);
    const Installation game(files.root);
    Monitor monitor;
    DownhillSound sound(game, nullptr, 0);
    monitor.attach(sound);

    RideListener view{{}, {0, 0, 1}, {2, 0, 0}};
    publish_listener(sound, view);
    check(sound.rider_voice({"line.au", .25f}), "No control-triggered rider line");
    view.rider.x = -2;
    sound.update_listener(view, false);
    monitor.capture(sound, 35);
    monitor.expect(15, 0, 0, "Rider line used the previous pose before the next dispatch");

    sound.position_rider(0, view.rider, view.velocity);
    monitor.capture(sound, 95);
    monitor.expect(18, .625f, 0, "Dispatch did not make the line audible from the new pose");
    monitor.expect(90, 0, 0, "Dispatch restarted the line instead of exposing its remaining tail");

    view.rider = {0, 0, 2};
    publish_listener(sound, view);
    RideAudioUpdate landing{};
    landing.full_stop = {"stop.au", .125f, 1, true};
    const auto playback = sound.update_material(landing, {"line.au", .25f}, 1);
    check(playback.effects == 1 && playback.line, "Full stop did not start its effect and rider line");
    monitor.capture(sound, 30);
    monitor.expect(15, .625f, .9375f, "Landing line waited an extra dispatch instead of mixing with the stop");
}

void optional_playback() {
    Fixture files;
    files.au("bump.au", 44100, 0x90);
    files.au("line.au", 44100, 0x10);
    files.au("short.au", 1764, 0x90);
    const Installation game(files.root);
    Monitor monitor;
    static std::uint64_t now;
    now = 1000;
    DownhillSound sound(game, [] { return now; });
    monitor.attach(sound);
    const RideSoundEvent rock{"bump.au", 0.25f, 1, 23, {-6, 0, 0}};
    const RideSoundEvent tree{"bump.au", 0.5f, 1, 42, {-6, 0, 0}};
    now = 2999;
    check(!sound.collision(rock), "Object timer did not start with the race");
    now = 3000;
    check(sound.collision(rock) && !sound.collision(rock) && sound.collision(tree),
          "Placed objects shared a timer or a repeat stacked");
    check(sound.rider_voice({"line.au", 0.125f}), "Rider line did not start");
    check(!sound.rider_voice({}) && !sound.collision({}), "Empty event started a voice");
    monitor.capture(sound, 30);
    monitor.expect(15, 0.625f, 0.625f, "Empty request cut off the active line");
    {
        struct Capture {
            std::ostringstream errors;
            std::streambuf* saved = std::cerr.rdbuf(errors.rdbuf());
            ~Capture() { std::cerr.rdbuf(saved); }
        } capture;
        check(!sound.rider_voice({"missing.au"}) && !sound.collision({"missing.au", 1, 1, 99}),
              "Missing optional clip started playback");
        const auto errors = capture.errors.view();
        check(errors.contains("missing.au") && std::count(errors.begin(), errors.end(), '\n') == 1,
              "Missing optional clip must diagnose only once");
    }
    publish_listener(sound, {{}, {0, 0, 1}, {-6, 0, 0}});
    monitor.capture(sound, 30);
    monitor.expect(15, 16.f / 64, 0, "Missing replacement did not stop speech independently of scenery");
    now = 4999;
    check(!sound.collision(rock), "Repeated object played before the timeout");
    now = 5000;
    check(sound.collision(rock) && sound.rider_voice({"short.au", 0.125f, 2}),
          "Suppressed hit extended cooldown or line failed to retrigger");
    publish_listener(sound, {{}, {0, 0, 1}, {6, 0, 0}});
    monitor.capture(sound, 80);
    monitor.expect(15, 16.f / 64, 2.f / 64, "Placed sounds followed the moving rider or stacked");
    monitor.expect(65, 16.f / 64, 0, "Line rate ignored or line playback looped");
    check(sound.rider_voice({"line.au"}), "Replacement line did not start");
    sound.stop_rider();
    monitor.capture(sound, 30);
    monitor.expect(15, 0, 0, "Stopping rider retained scenery or rider lines");
    check(!sound.collision(rock), "Stopping rider reset a placement's timer");
    check(sound.rider_voice({"line.au", 0.25f}), "Rider line did not recover after stop");
    monitor.capture(sound, 30);
    monitor.expect(15, -0.25f, -0.25f, "Stopping rider retained listener gains");
    sound.reset();
    check(!sound.collision(tree), "Restart failed to rearm placement timers");
    monitor.capture(sound, 30);
    monitor.expect(15, 0, 0, "Restart retained rider line");
    now += 2000;
    check(sound.collision(tree), "Placement failed to rearm two seconds after restart");
}

void placement_selection() {
    Fixture files;
    files.au("impact.au", 44100, 0x90);
    const Installation game(files.root);
    Monitor monitor;
    static std::uint64_t now;
    now = 0;
    DownhillSound sound(game, [] { return now; });
    monitor.attach(sound);
    const RideSoundEvent hit{"impact.au", 1, 1, 7, {.125f, 0, 0}};
    constexpr float left_eye = -1.875f, right_eye = 2.125f; // Exactly two units from the source.
    auto listen = [&](float x, bool dispatch) {
        publish_listener(sound, {{x, 0, 0}, {0, 0, 1}, {}}, dispatch);
    };
    auto expect = [&](float left, float right, const char* reason) {
        monitor.capture(sound, 30);
        monitor.expect(15, left, right, reason);
    };

    // The placement is indexed before the first impact. The query at
    // x=-100 ends at the root split, just short of the placement's leaf.
    listen(left_eye, true);
    now = 2000;
    check(sound.collision(hit), "First selected hit did not start");
    listen(-100, false);
    expect(0, 1, "Non-dispatch camera movement dropped the impact");
    listen(-100, true);
    listen(left_eye, true);
    expect(0, 0, "Leaving range retained a tail or re-entry replayed the impact");
    now = 3999;
    check(!sound.collision(hit), "Observer loss rearmed the collision timer");

    // A trigger doesn't add a placement to the observer's previous list.
    // Two misses must neither release the new voice nor update its mix.
    listen(-100, true);
    listen(left_eye, false);
    now = 4000;
    check(sound.collision(hit), "Out-of-list hit did not start at the timeout");
    listen(-100, true);
    listen(-100, true);
    expect(0, 1, "Missed placement was treated as previously selected");
    listen(right_eye, true);
    expect(1, 0, "Entry did not refresh the playing placement");
    listen(-100, true);
    listen(right_eye, true);
    expect(0, 0, "Placement survived loss after entry");

    sound.stop_rider();
    now = 6000;
    check(sound.collision(hit), "Hit after observer shutdown did not start");
    listen(-100, true);
    expect(1, 1, "Observer shutdown retained placement membership");
}

void gate_selection() {
    Fixture files;
    files.au("Data/snd/beep.au", 44100, 0x90);
    const Installation game(files.root);
    Monitor monitor;
    static std::uint64_t now;
    now = 0;
    DownhillSound sound(game, [] { return now; });
    monitor.attach(sound);
    constexpr glm::vec3 origin{.125f, 0, 0};

    auto listen = [&](float x, bool dispatch = true) {
        publish_listener(sound, {{x, 0, 0}, {0, 0, 1}, {}}, dispatch);
    };
    auto expect = [&](float left, float right, const char* reason) {
        monitor.capture(sound, 30);
        monitor.expect(15, left, right, reason);
    };

    listen(-100); // The eye box touches X=0 without entering the gate's leaf.
    listen(-1.875f, false);
    now = 2000;
    check(sound.gate(0, origin), "A crossing outside the selected list did not start a beep");
    listen(-100);
    listen(-100);
    expect(0, 1, "A never-selected gate was dropped or spatially updated");

    listen(20.125f);
    expect(1, 0, "Gate entry did not update stereo at full unattenuated volume");
    listen(-100, false);
    expect(1, 0, "Non-dispatch camera movement stopped the beep");
    listen(-100);
    listen(-1.875f);
    expect(0, 0, "Gate departure left a tail or re-entry restarted it");

    now = 3999;
    check(!sound.gate(0, origin), "Gate departure rearmed its trigger");
    now = 4000;
    check(sound.gate(0, origin), "Gate did not rearm at two seconds");
    sound.stop_rider();
    expect(0, 0, "Observer shutdown retained the selected gate tail");
}

void departing_placement_arbitration() {
    Fixture files;
    fs::create_directories(files.root / "Data");
    std::ofstream(files.root / "Data/Sound_Config.txt") << "sample_channel_num = 2;\n";
    files.au("left.au", 44100, 0x90, 0xff);
    files.au("right.au", 44100, 0xff, 0x90);
    files.au("Data/snd/beep.au", 44100, 0x90, 0xff);
    const Installation game(files.root);
    Monitor monitor;
    static std::uint64_t now;
    now = 0;
    DownhillSound sound(game, [] { return now; }, 0, 2);
    monitor.attach(sound);
    const glm::vec3 new_eye{-100, 0, 0};

    auto cross_split = [&](bool gate) {
        publish_listener(sound, {{-90, 0, 0}, {0, 0, 1}, {}});
        now += 2000;
        // New eye shares the first placement's leaf, but stops at X=0
        // before entering the second placement's leaf.
        check(sound.collision({"left.au", 1, 1, 1, {-102, 0, 0}}), "No surviving placement");
        check(gate ? sound.gate(2, {.125f, 0, 0})
                   : sound.collision({"left.au", 1, 1, 2, {.125f, 0, 0}}), "No departing placement");
         sound.update_listener({new_eye, {0, 0, 1}, new_eye}, true);
         check(sound.rider_voice({"right.au", 1}), "No incoming rider voice");
         sound.position_rider(0, new_eye, {});
         sound.finish_spatial_dispatch();
        monitor.capture(sound, 30);
        monitor.expect(15, 0, 1, "Early departure freed a slot before the new line could steal the oldest sound");

         check(sound.rider_voice({"left.au", 1}, 1, 1), "No next rider voice");
         sound.position_rider(1, new_eye, {});
         monitor.capture(sound, 30);
        monitor.expect(15, 1, 1, "Departure still occupied the slot after the selected voices were updated");
    };

    cross_split(false);
    sound.reset();
    cross_split(true);
}

void paused_replacement() {
    Fixture files;
    files.au("impact.au", 2205, 0x90, 0xff); // 100 ms on the left
    files.au("line.au", 44100, 0xff, 0x10);
    files.au("next.au", 1764, 0xff, 0x90); // 40 ms at double rate
    const Installation game(files.root);
    Monitor monitor;
    static std::uint64_t now;
    now = 0;
    DownhillSound sound(game, [] { return now; });
    monitor.attach(sound);
    now = 2000;
    check(sound.collision({"impact.au", 1, 1, 7}) && sound.rider_voice({"line.au"}),
          "Simultaneous impact and speech did not start");
    monitor.capture(sound, 15);
    monitor.expect(8, 1, -1, "Initial rider line and impact did not overlap");
    // The callback can overshoot the requested duration by a device buffer.
    // Only mixed frames, not time spent paused, count against the impact.
    const auto played = static_cast<int>(monitor.used.load() / 2);
    now += 2000;
    check(sound.rider_voice({"next.au", 1, 2}), "Paused replacement did not start");
    monitor.capture(sound, 110);
    for (int ms = 1; ms < 110; ++ms) {
        const int frame = played + monitor.rate * ms / 1000;
        if (ms == 40 || std::abs(frame - monitor.rate / 10) < monitor.rate / 1000) continue;
        monitor.expect(ms, frame < monitor.rate / 10 ? 1 : 0, ms < 40 ? 1 : 0,
                       "Speech replacement leaked the old line or changed the paused impact's playback position");
    }
}

void unavailable_material_cues() {
    Fixture files;
    files.au("ride.au", 441, 0x90, 0xff);
    files.au("turn.au", 441, 0xff, 0x90);
    files.au("stop.au", 1764, 0x10, 0xff);
    std::ofstream(files.root / "broken.au") << "invalid";
    const Installation game(files.root);
    Monitor monitor;
    DownhillSound sound(game);
    monitor.attach(sound);
    RideAudioUpdate event{};
    event.riding = {"ride.au", 1, 1, true};
    event.canting = {"turn.au", 1, 1, true};
    check(sound.update(event) == 0, "Loops counted as one-shots");
    event.riding = {"<not set>", 1, 1, true};
    event.canting.start = false;
    event.impact = {"broken.au", 1, 1, true};
    event.edge = RideAudioEdge::landing;
    event.full_stop = {"stop.au", 0.25f, 1, true};
    check(sound.update(event) == 1, "Unplayable landing counted or valid simultaneous stop skipped");
    monitor.capture(sound, 110);
    monitor.expect(20, -0.25f, 1, "Unresolved material left the old loop or silenced another cue");
    monitor.expect(95, 0, 1, "Material failure interrupted canting");
    event.riding = {"ride.au", 0.8f, 1, true};
    event.impact = event.full_stop = {};
    sound.update(event);
    monitor.capture(sound, 30);
    monitor.expect(15, 51.f / 64, 1, "Restored material did not rebind at the truncated volume");
    event.riding.base_rate = 0;
    sound.update(event);
    monitor.capture(sound, 110);
    monitor.expect(95, 51.f / 64, 1, "Zero base frequency did not play at the source rate floor");
}

void independent_riders() {
    Fixture files;
    files.au("ride.au", 441, 0x90);
    files.au("line.au", 44100, 0x10);
    files.au("bump.au", 44100, 0x90);
    const Installation game(files.root);
    Monitor monitor;
    static std::uint64_t now;
    now = 0;
    DownhillSound sound(game, [] { return now; }, 0, 2);
    monitor.attach(sound);
    now = 2000;
    publish_listener(sound, {{}, {0, 0, 1}, {-2, 0, 0}});
    sound.position_rider(1, {2, 0, 0}, {});
    RideAudioUpdate ride{};
    ride.riding = {"ride.au", 0.25f, 1, true};
    sound.update(ride);
     sound.update(ride, 1);
     check(sound.rider_voice({"line.au", 0.125f}, 1, 1), "Rival speech did not start");
     sound.position_rider(1, {2, 0, 0}, {});
     monitor.capture(sound, 30);
    monitor.expect(15, 40.f / 64, 20.f / 64, "Rider voices shared a channel or listener position");
    check(sound.collision({"bump.au", 0.125f, 1, 8, {2, 0, 0}}), "Shared scenery sample did not start");
    sound.deactivate_rider(1);
    monitor.capture(sound, 30);
    monitor.expect(15, 40.f / 64, 20.f / 64, "Leaving rider cut off scenery or retained its own sounds");
    sound.position_rider(1, {-2, 0, 0}, {});
    ride.riding.base_volume = 0.125f;
    sound.update(ride, 1);
    monitor.capture(sound, 30);
    monitor.expect(15, 60.f / 64, 20.f / 64, "Rider re-entry affected another source");
    sound.reset();
    monitor.capture(sound, 30);
    monitor.expect(15, 0, 0, "Restart retained a rival or shared sound");
}

void encounter_order_arbitrates_samples() {
    Fixture files;
    files.au("left.au", 441, 0x90, 0xff);
    files.au("right.au", 441, 0xff, 0x90);
    fs::create_directories(files.root / "Data");
    std::ofstream(files.root / "Data/Sound_Config.txt") << "sample_channel_num=1;";
    const Installation game(files.root);
    Monitor monitor;
    DownhillSound sound(game, nullptr, 0, 3);
    monitor.attach(sound);

    SoundResidents residents(3);
    residents.refresh(1, {8, 14, 8});
    residents.refresh(2, {24, 14, 8});
    const auto observe = [&](float x, float left, float right, const char* message) {
        sound.reset();
        for (const auto slot : residents.select({x, 14, 8})) {
            RideAudioUpdate update{};
            update.riding = {slot == 1 ? "left.au" : "right.au", 1, 1, true};
            sound.update(update, slot);
        }
        monitor.capture(sound, 30);
        monitor.expect(15, left, right, message);
    };
    // Both eyes see both actors. The first encloses their parent cell;
    // the second clips that cell and visits immediate children in ascending order.
    observe(16, 0, 1, "Covered subtree did not leave the high-X rider's loop playing");
    observe(104, 1, 0, "Partial subtree did not leave the low-X rider's loop playing");
}

void installed_initial_rider_order(const Installation& game) {
    constexpr auto course = "data/levels/village/tracks/easy/resource_config.txt";
    constexpr auto directory = "data/levels/village/tracks/easy/";
    constexpr auto player = "data/characters/akiko/plrcnf.txt";
    constexpr auto board = "data/boards/board_1/boardcnf.txt";
    auto race = arcade_race(game, course, player, board, 17);
    check(race.opponents.size() >= 2, "Observer fixture needs two equal-priority rivals");
    race.opponents.erase(race.opponents.begin() + 2, race.opponents.end());
    LiveRide local(game, course, player, board, "night");
    RaceField field(game, race, local);
    const auto sliding = [&](unsigned lane) {
        const auto& ride = field.rider(lane);
        const auto v = ride.published_velocity();
        return !ride.frame().airborne && (v.x * v.x + v.y * v.y + v.z * v.z) > .01f;
    };
    for (unsigned tick = 0; tick < 500 && !(sliding(1) && sliding(2)); ++tick)
        field.step({}, false);
    check(sliding(1) && sliding(2), "Observer fixture rivals did not reach a grounded slide");

    Fixture files;
    files.sliding_snow();
    files.au("finish.au", 1764, 0xff, 0x90);
    files.au("Data/snd/beep.au", 1764, 0x90);
    std::ofstream(files.root / "Data/Sound_Config.txt") << "sample_channel_num=1;";
    const Installation sounds(files.root);
    LiveCamera camera(game, local, directory);
    camera.pose.eye = {};
    camera.pose.forward = {0, 0, 1};
    Monitor monitor;
    static std::uint64_t now;
    now = 0;
    LiveAudio audio(sounds, "course.txt", local, player, &field, nullptr, 1, 0, true, [] { return now; });
    monitor.attach(audio.sound);

    // Prime the HUD rider's binding separately, so its higher-priority
    // loop doesn't decide the contest. No movement refreshes the origin
    // boxes before the first dispatch of both rivals.
    constexpr unsigned rival_lanes = (1u << 1) | (1u << 2);
    for (unsigned i = 0; i < RideAudioClock::calls_per_dispatch; ++i) audio.observe(camera, false, rival_lanes);
    audio.sound.stop_board();

    const auto gate_index = [&](RaceGate stage) {
        const auto gates = local.gates();
        const auto gate = std::ranges::find(gates, std::size_t(stage), &CourseGate::stage);
        check(gate != gates.end(), "Missing stock Arcade gate");
        return std::size_t(gate - gates.begin());
    };
    const auto checkpoint = gate_index(RaceGate::checkpoint_one);
    const auto finish = gate_index(RaceGate::finish);
    // Center the cues in the one-channel mix to isolate priority from pan.
    // In the finish wait, a rival loop can still deny a priority-zero cue.
    for (unsigned i = 0; i < RideAudioClock::calls_per_dispatch; ++i) audio.observe(camera, true);
    audio.step(true);
    now = 2000;
    check(!audio.sound.gate(finish, {}), "Finish wait freed the rivals' channel for a gate beep");
    monitor.capture(audio.sound, 30);
    const auto frame = 2 * (monitor.rate * 15 / 1000);
    check(std::max(monitor.data[frame], monitor.data[frame + 1]) > .25f, "No surviving rival loop");

    audio.sound.deactivate_rider(2);
    monitor.capture(audio.sound, 30);
    monitor.expect(15, 0, 0, "Reverse mixer-slot order let the earlier registered rival keep the only channel");

    now = 4000;
    check(audio.sound.gate(finish, {}), "First finisher did not get a gate cue");
    ++now;
    check(audio.sound.rider_voice({"finish.au"}), "Victory voice could not take the earlier beep's channel");
    audio.sound.position_rider(0, {}, {});
    check(!audio.sound.gate(finish, {}), "Second finisher restarted the same gate before its cooldown");
    monitor.capture(audio.sound, 30);
    monitor.expect(15, 0, 1, "Overlapping finish beep displaced the later victory voice");

    now += 30;
    check(audio.sound.gate(checkpoint, {}), "Distinct checkpoint could not take the priority-zero voice slot");
    const Trajectory path;
    const ReviewFrame frame_at_gate{.path = path};
    const std::array replay{&frame_at_gate, &frame_at_gate, &frame_at_gate};
    audio.begin_review(camera, replay);
    monitor.capture(audio.sound, 30);
    monitor.expect(15, 1, 1, "Entering replay cut the surviving course gate cue");

    field.restart();
    audio.reset();
    now += 2000;
    check(audio.sound.gate(finish, {}), "Retry did not restore the finish cue");
}

void installed_network_start_feedback(const char* route, const Installation& sounds) {
    const std::string directory = "data/levels/village/tracks/easy/";
    const auto course = directory + "resource_config.txt";
    constexpr auto player = "data/characters/akiko/plrcnf.txt";
    constexpr auto board = "data/boards/board_1/boardcnf.txt";
    Fixture overlay;
    fs::create_directories(overlay.root / directory);
    std::ofstream(overlay.root / directory / "object_data.txt") <<
        "Player_Start_Location { loc={727,0,224}; }; Player_Start_Location { loc={731,0,225}; };"
        "Start_Point { loc={731,0,225.1}; }; Finish_Point { loc={731,0,260}; };";
    const Installation game(route, {overlay.root});
    for (unsigned lane : {0u, 1u}) {
        LobbyState lobby{{"Boarder Zone", course, "night", 2, 1, 500}, {}, lane};
        for (const auto* name : {"Host", "Guest"}) lobby.seats.push_back({{name, player, board}, true});
        LiveRide local(game, course, player, board, "night");
        NetworkField network(game, lobby, local);
        const LiveCamera camera(game, local, directory);
        static std::uint64_t now;
        now = 0;
        LiveAudio audio(sounds, "course.txt", local, player, nullptr, &network, 1, 0, true, [] { return now; });
        now = 2000;

        auto previous = local.frame().position;
        auto older = previous;
        bool start_before_crossing = false, crossed = false;
        while (!network.finished() && !crossed) {
            audio.observe(camera);
            network.step({network.tick()});
            audio.step();
            const auto current = local.frame().position;
            crossed = crosses_race_gate(local.gates().front(), older, current);
            start_before_crossing |= local.frame().phase != RacePhase::awaiting_start && !crossed;
            check(audio.gate_beeps == unsigned(crossed), "Network start beep did not follow the local sweep");
            older = previous;
            previous = current;
        }
        check(crossed && start_before_crossing == (lane == 0),
              "Network start fixture did not put the guest's crossing before the host's");
    }
}

void installed_finish_gate_feedback(const char* route) {
    const std::string directory = "data/levels/village/tracks/easy/";
    const auto course = directory + "resource_config.txt";
    constexpr auto player = "data/characters/akiko/plrcnf.txt";
    constexpr auto board = "data/boards/board_1/boardcnf.txt";
    Fixture overlay;
    fs::create_directories(overlay.root / directory);
    std::ofstream(overlay.root / directory / "object_data.txt") <<
        "Player_Start_Location { loc={731,0,225}; }; Start_Point { loc={731,0,225.1}; };"
        "Finish_Point { loc={731,0,226.3}; }; Check_Point_1 { loc={731,0,226.65}; };";
    const Installation game(route, {overlay.root});
    LiveRide local(game, course, player, board, "night", true);
    const LiveCamera camera(game, local, directory);

    Fixture files;
    files.au("Data/snd/beep.au", 1764, 0x90);
    fs::create_directories(files.root / "Data/Characters");
    std::ofstream(files.root / "Data/Sound_Config.txt") << "sample_channel_num=4;";
    std::ofstream(files.root / "Data/Characters/PlrSndCnf.txt") << "a=0;";
    std::ofstream(files.root / "Course.txt") << R"(materials_file="Layers.txt";)";
    std::ofstream(files.root / "Layers.txt") << R"(Material_Entry { Config_Entry { material_file="Snow.txt"; }; };)";
    std::ofstream(files.root / "Snow.txt") << R"(material_name="snow";)";
    const Installation sounds(files.root);
    static std::uint64_t now;
    now = 0;
    LiveAudio audio(sounds, "course.txt", local, player, nullptr, nullptr, 1, 0, false, [] { return now; });
    const auto step = [&] {
        audio.observe(camera);
        local.step({});
        audio.step();
    };
    now = 2000;
    for (unsigned tick = 0; tick < 500 && !local.frame().terminal(); ++tick) step();
    const auto crossing = local.frame();
    const auto scored = local.scored_times();
    check(crossing.phase == RacePhase::missed_checkpoint && audio.gate_beeps == 2 && local.gate_ticks()[2] == -1,
          "Late-checkpoint fixture did not first beep at start and at the failed finish");

    // Make the finish cooldown expire too: a repeated finish callback must
    // still be suppressed after the two-position sweep crosses it again.
    now += 2000;
    audio.observe(camera, true);
    local.step({});
    audio.step(true);
    check(audio.gate_beeps == 2 && local.frame().position == crossing.position,
          "A frozen rider moved or replayed a gate cue");

    for (unsigned tick = 0; tick < 100 && local.frame().position.z <= 226.65f; ++tick) {
        audio.observe(camera, true);
        local.ride_out({});
        audio.step(true);
    }
    check(local.frame().position.z > 226.65f && audio.gate_beeps == 3,
          "Active runout lost the late checkpoint beep or repeated the finish");
    check(local.frame().tick == crossing.tick && local.frame().elapsed == crossing.elapsed &&
          local.frame().phase == crossing.phase && local.frame().results == crossing.results &&
          local.scored_times() == scored && local.gate_ticks()[2] == -1,
          "A runout beep late-posted a split, moved a recording marker or repaired the failed result");

    local.restart();
    audio.reset();
    now += 2000;
    glm::vec3 before_start = local.frame().position;
    for (unsigned tick = 0; tick < 500 && local.gate_ticks().front() < 0; ++tick) {
        check(!audio.gate_beeps, "Retry beeped before reaching the start plane");
        before_start = local.frame().position;
        step();
    }
    check(local.gate_ticks().front() >= 0 && audio.gate_beeps == 1,
          "Retry did not beep once on the first start-plane crossing");

    // The next two-position sweep still straddles the start plane. Make
    // the sample cooldown expire so it cannot mask a duplicate request.
    now += 2000;
    step();
    check(crosses_race_gate(local.gates().front(), before_start, local.frame().position),
          "Retry fixture did not sweep through the start plane twice");
    check(audio.gate_beeps == 1, "Retry replayed the shared start beep on an overlapping sweep");

    installed_network_start_feedback(route, sounds);
}

void installed_timed_ghost_audio(const Installation& game) {
    constexpr auto course = "data/levels/village/tracks/easy/resource_config.txt";
    constexpr auto directory = "data/levels/village/tracks/easy/";
    constexpr auto player = "data/characters/akiko/plrcnf.txt";
    constexpr auto board = "data/boards/board_1/boardcnf.txt";
    LiveRide local(game, course, player, board, "night");
    LiveCamera camera(game, local, directory);
    std::vector<ReplayAnimation> animations;
    const auto path = read_replay_motion(game.require("data/levels/village/tracks/easy/replays/replay_0.dat"),
                                         true, &animations);
    const PoseSampler sampler(game, player, std::move(animations));
    const auto count = path.points.size();
    std::size_t tick = 0;
    for (; tick + 1 < count; tick += 2) {
        const auto v = replay_velocity(path.points, tick);
        if (!path.no_contact[tick] && glm::dot(v, v) > .01f) break;
    }
    check(tick + 1 < count, "Timed recording has no moving grounded segment");
    const auto& point = path.points[tick];
    camera.pose.eye = {point.x - 2, point.y, point.z};
    camera.pose.forward = {0, 0, 1};

    Fixture files;
    files.sliding_snow();
    const Installation sounds(files.root);
    for (const bool spatial : {false, true}) {
        // Two opponents at the same recorded pose must own independent loops.
        // Advance their borrowed pose after binding, leaving the player idle.
        ReplayPair pair = replay_pair(count, 0);
        RecordedRig rig;
        const std::array ghosts{TimedSoundSource{path, sampler, pair, rig}, TimedSoundSource{path, sampler, pair, rig}};
        Monitor monitor;
        LiveAudio audio(sounds, "course.txt", local, player, nullptr, nullptr, 1, 0, spatial, nullptr, ghosts);
        monitor.attach(audio.sound);
        pair = replay_pair(count, double(tick));
        rig = RecordedRig::after(count, tick);
        const ReviewFrame home{.path = path, .origin = local.frame().position, .airborne = true};
        const std::array review{&home};
        const auto expect = [&](unsigned rivals, const char* message, bool reviewing = false) {
            for (unsigned i = 0; i < RideAudioClock::calls_per_dispatch; ++i) {
                if (reviewing) {
                    audio.observe_review(camera, review);
                    audio.step_review(camera, review);
                } else {
                    audio.observe(camera);
                    audio.step();
                }
            }
            check(audio.rival_dispatches == rivals, message);
            monitor.capture(audio.sound, 30);
            monitor.expect(15, 0, float(rivals), message);
        };
        expect(spatial ? 2 : 0, "Timed boards must play to the right only in a spatial mix");
        if (!spatial) continue;
        audio.begin_review(camera, review);
        expect(2, "Cold local-only review lost the timed boards", true);
        audio.reset(std::span{ghosts}.first(1));
        expect(1, "Restart did not reduce the timed field to one audible board");
        audio.reset();
        expect(0, "Restart without opponents retained a timed board");
    }
}

void installed_replay_audio(const Installation& game) {
    constexpr auto course = "data/levels/village/tracks/easy/resource_config.txt";
    constexpr auto directory = "data/levels/village/tracks/easy/";
    constexpr auto player = "data/characters/akiko/plrcnf.txt";
    constexpr auto board = "data/boards/board_1/boardcnf.txt";
    LiveRide local(game, course, player, board, "night");
    LiveCamera camera(game, local, directory);
    camera.pose.eye = {};
    camera.pose.forward = {0, 0, 1};

    Fixture files;
    files.au("Data/snd/beep.au", 1764, 0x90); // 80 ms at the file rate
    files.au("landing.au", 1764, 0x90);
    fs::create_directories(files.root / "Data/Characters");
    std::ofstream(files.root / "Data/Characters/PlrSndCnf.txt") <<
        "a=0; d=1; e=.0625; g=1; player_attenuation_floor=0;";
    std::ofstream(files.root / "Course.txt") << R"(materials_file="Layers.txt";)";
    {
        std::ofstream layers(files.root / "Layers.txt");
        for (unsigned i = 0; i < 16; ++i)
            layers << R"(Material_Entry { Config_Entry { material_file="Snow.txt"; }; };)";
    }
    std::ofstream(files.root / "Snow.txt") << R"(material_name="snow"; sound_landing="landing.au";)";
    const Installation sounds(files.root);
    Monitor monitor;
    LiveAudio audio(sounds, "course.txt", local, player, nullptr, nullptr, 1, 0, true);
    monitor.attach(audio.sound);

    Trajectory track;
    track.points = {{0, 0, 0}, {0, 0, 1.65625f}};
    ReviewFrame frame{.path = track, .helpers_before = {}};
    const std::array<const ReviewFrame*, 1> review{&frame};
    camera.shot.reset(); // Test chase, not the course's initial countdown shot.
    audio.begin_review(camera, review);
     const auto play = [&](float tail, const char* message) {
         check(audio.sound.rider_voice({"data/snd/beep.au"}), "Listener fixture sample did not start");
         audio.sound.position_rider(0, {0, 0, 1}, {});
         monitor.capture(audio.sound, 90);
        monitor.expect(38, 1, 1, "Listener fixture sample ended before either expected duration");
        monitor.expect(67, tail, tail, message);
    };
    frame.velocity = replay_velocity(track.points, 0);
    audio.observe_review(camera, review);
    play(1, "The pre-update source scan replaced the last published listener");
    audio.step_review(camera, review);
    play(0, "Replay chase did not shorten the sample to about 53 ms");
    camera.shot = CourseShot::Spectator;
    audio.step_review(camera, review);
    play(1, "A trackside replay shot inherited the moving listener velocity");
    camera.shot.reset();
    audio.reset();
    audio.observe(camera);
    play(1, "A live rider view retained the replay listener velocity");

    camera.shot = CourseShot::Spectator;
    // At four metres the landing doesn't saturate the positional mixer.
    frame.origin = {0, 0, 4};
    frame.velocity = {0, 12, 0};
    frame.airborne = true;
    audio.begin_review(camera, review);
    const auto dispatch = [&] {
        for (unsigned i = 0; i < RideAudioClock::calls_per_dispatch; ++i) {
            audio.observe_review(camera, review);
            audio.step_review(camera, review);
        }
    };
    dispatch();
    frame.velocity = {};
    frame.airborne = false;
    dispatch();
    monitor.capture(audio.sound, 90);
    // Previous vertical speed 12 times .0625, divided by .1 + .075 * 4²,
    // then truncated to 36 of 64 channel steps.
    monitor.expect(38, 36.f/64, 36.f/64, "Playback ignored the ghost's landing or its previous recorded vertical speed");
}

void installed_simulated_solo_voice(const Installation& game) {
    constexpr auto directory = "data/levels/village/tracks/easy/";
    constexpr auto course = "data/levels/village/tracks/easy/resource_config.txt";
    constexpr auto player = "data/characters/akiko/plrcnf.txt";
    constexpr auto board = "data/boards/board_1/boardcnf.txt";
    Fixture files;
    files.au("line.au", 1764, 0x90, 0xff);
    fs::create_directories(files.root / "Data/Characters/Akiko");
    std::ofstream(files.root / "Data/Sound_Config.txt") << "sample_channel_num=1;";
    std::ofstream(files.root / "Data/Characters/PlrSndCnf.txt") << "a=0;";
    std::ofstream(files.root / "Data/Characters/Akiko/Speech_Cfg.txt") <<
        R"(hard_landing_1_file="line.au"; hard_landing_2_file="line.au"; hard_landing_3_file="line.au";)";
    std::ofstream(files.root / "Course.txt") << R"(materials_file="Layers.txt";)";
    {
        std::ofstream layers(files.root / "Layers.txt");
        for (unsigned i = 0; i < 16; ++i)
            layers << R"(Material_Entry { Config_Entry { material_file="Snow.txt"; }; };)";
    }
    std::ofstream(files.root / "Snow.txt") << R"(material_name="snow";)";
    const Installation sounds(files.root);
    RideAudioUpdate landing{};
    landing.hard_landing_speech = true;

    const auto run = [&](bool spatial, float gain) {
        LiveRide local(game, course, player, board, "night");
        std::uint32_t seed = 1;
        local.begin_field_voice(sounds, player, seed);
        // Reach an eligible simulated voice time with no mixer attached;
        // phase five makes the next observer call a dispatch.
        for (unsigned i = 0; i < 203; ++i) local.step({});
        LiveCamera camera(game, local, directory);
        camera.pose.eye = local.geometry_position();
        Monitor monitor;
        LiveAudio audio(sounds, "course.txt", local, player, nullptr, nullptr, 0, gain, spatial);
        monitor.attach(audio.sound);
        audio.set_sound_phase(local.scene_tick() % RideAudioClock::calls_per_dispatch);

        const auto before = seed;
        audio.observe(camera);
        check(seed == before && audio.dispatches == 1, "Audio attachment changed the seed or the next dispatch");
        auto expected = before;
        career_random(expected);
        local.field_material_voice(landing);
        audio.step();
        check(seed == expected && audio.rider_lines == unsigned(gain > 0),
              "The mixer replaced or repeated the simulated solo voice decision");
        monitor.capture(audio.sound, 30);
        monitor.expect(15, gain, 0, "Wrong sample output for a captured solo line");

        for (unsigned i = 1; i < RideAudioClock::calls_per_dispatch; ++i) {
            audio.observe(camera);
            audio.step();
        }
        audio.reset();
        audio.observe(camera);
        local.field_material_voice(landing);
        audio.step();
        check(seed == expected && audio.rider_lines == 0 && audio.dispatches == 1,
              "Audio reset changed the simulation cooldown or lost the observer phase");
        monitor.capture(audio.sound, 30);
        monitor.expect(15, 0, 0, "Audio reset left the simulated solo line playing");
    };
    run(true, 1);
    run(false, 1);
    run(false, 0);
}

void installed_field(const Installation& game) {
    constexpr auto course = "data/levels/village/tracks/easy/resource_config.txt";
    constexpr auto directory = "data/levels/village/tracks/easy/";
    constexpr auto player = "data/characters/akiko/plrcnf.txt";
    constexpr auto board = "data/boards/board_1/boardcnf.txt";
    {
        const auto race = arcade_race(game, course, player, board, 17);
        LiveRide local(game, course, player, board, "night");
        RaceField field(game, race, local);
        LiveCamera camera(game, local, directory);
        LiveAudio audio(game, course, local, player, &field, nullptr, .5f, .5f, true);
        audio.sound.pause(true);
        auto advance = [&](int ticks) {
            for (int i = 0; i < ticks; ++i) {
                audio.observe(camera);
                field.step({}, false);
                audio.step();
            }
        };
        camera.pose.eye = local.frame().position;
        advance(5);
        check(!audio.rival_dispatches, "Field dispatched early");
        advance(1);
        const auto opponents = field.size() - 1;
        check(opponents && audio.rival_dispatches == opponents, "Starting field missing from sound observer");
        camera.pose.eye.x += 500;
        advance(6);
        check(audio.rival_dispatches == opponents, "Distant observer still selected opponents");
        camera.pose.eye = local.frame().position;
        advance(7);
        check(audio.rival_dispatches == 2 * opponents, "Rivals did not re-enter the observer");
        field.restart();
        audio.reset();
        camera.pose.eye = local.frame().position;
        advance(4);
        check(audio.dispatches == 0, "Restart dispatched before the saved clock phase");
        // Phase-one lanes first refresh on movement five. Before that
        // movement their boxes are still at the constructor's origin.
        unsigned previous_index_count = 0, refreshed_index_count = 0;
        for (unsigned lane = 0; lane < field.size(); ++lane) {
            if (lane == field.human_lane() || !field.active(lane)) continue;
            const auto position = field.rider(lane).frame().position;
            previous_index_count += rider_in_sound_range(camera.pose.eye, (lane & 3) == 1 ? glm::vec3{0} : position);
            refreshed_index_count += rider_in_sound_range(camera.pose.eye, position);
        }
        check(previous_index_count < refreshed_index_count && refreshed_index_count == opponents,
              "Restart fixture does not distinguish unrefreshed boxes from the starting field");
        advance(1);
        check(audio.dispatches == 1, "Restart lost the observer clock phase");
        check(audio.rival_dispatches == previous_index_count, "Observer used the fifth movement's future index");
        advance(6);
        check(audio.dispatches == 2 && audio.rival_dispatches == previous_index_count + refreshed_index_count,
              "The refreshed lanes did not join the next observer query");
    }
    LobbyState lobby{{"Boarder Zone", course, "night", 2, 1, 600}, {}, 1};
    for (const auto* name : {"First", "Local"}) lobby.seats.push_back({{name, player, board}, true});
    LiveRide local(game, course, player, board, "night");
    NetworkField network(game, lobby, local);
    LiveCamera camera(game, local, directory);
    camera.pose.eye = local.frame().position;
    auto run = [&](bool spatial) {
        LiveAudio audio(game, course, local, player, nullptr, &network, .5f, .5f, spatial);
        audio.sound.pause(true);
        auto advance = [&](const FieldTick& tick) {
            audio.observe(camera, false, tick.disconnected);
            network.step(tick);
            audio.step();
        };
        // Keep the observer phase across restart so a dispatch coincides
        // with delivery of the second snapshot, then with disconnection.
        while (network.tick() < 3) advance(FieldTick{network.tick()});
        network.restart();
        audio.reset();
        while (network.tick() < 420) {
            FieldTick tick{network.tick()};
            if (tick.tick >= 410) tick.disconnected = 1;
            tick.inputs[0].keys.cant = true;
            advance(tick);
            if (network.tick() == 9)
                check(network.snapshot(0).ready() && !audio.rival_dispatches,
                      "Observer used a remote pose delivered after this dispatch");
            if (network.tick() == 15)
                check(audio.rival_dispatches == unsigned(spatial), "Remote was not selected after the first pair");
            if (network.tick() == 408) {
                const auto& remote = network.snapshot(0);
                const auto input = network.rider(0).remote_audio_input(remote, 1);
                check(input.cant == 0 && input.velocity == remote.estimated_velocity() &&
                          input.position == remote.body().position,
                      "Network sound needs the sample estimate, not filtered collision velocity or live controls");
            }
        }
        check(audio.rival_dispatches == (spatial ? 66u : 0u), "Disconnected rider still receiving dispatches");
        return network.checksum();
    };
    const auto audible = run(true);
    network.restart();
    check(run(false) == audible, "Rider sound selection changed lockstep state");
}

void sample_priorities() {
    Fixture files;
    fs::create_directories(files.root / "Data");
    std::ofstream(files.root / "Data/Sound_Config.txt") << "sample_channel_num = 2;\nstream_channel_num = 8;\n";
    files.au("left.au", 44100, 0x90, 0xff);
    files.au("right.au", 44100, 0xff, 0x90);
    files.au("short.au", 1764, 0x10, 0xff);
    files.au("Data/snd/beep.au", 44100, 0x90);
    const Installation game(files.root);
    Monitor monitor;
    static std::uint64_t now;
    now = 0;
    DownhillSound sound(game, [] { return now; });
    monitor.attach(sound);
    now = 2000;
    check(sound.collision({"left.au", 1, 1, 1}) && sound.collision({"right.au", 1, 1, 2}),
          "Two free sample channels did not accept two impacts");
    check(sound.collision({"short.au", 0.5f, 0, 3}), "Equal-priority replacement was refused");
    monitor.capture(sound, 110);
    monitor.expect(15, -0.5f, 1, "Equal priorities did not steal the first channel");
    monitor.expect(100, 0, 1, "Zero stationary rate did not select the AU rate");
    check(sound.rider_voice({"left.au", 0.25f}), "Finished channel was not reusable");
    RideAudioUpdate event{};
    event.riding = {"left.au", 0.5f, 1, true};
    sound.update(event);
    monitor.capture(sound, 30);
    monitor.expect(15, 0.5f, 1, "Loop did not steal the earliest low-priority voice");
    event.riding.start = false;
    event.canting = {"right.au", 0.25f, 1, true};
    sound.update(event);
    check(!sound.rider_voice({"right.au"}), "Speech displaced a board loop");
    monitor.capture(sound, 30);
    monitor.expect(15, 0.5f, 0.25f, "Second board loop did not displace the remaining impact");
    LiveFrame frame;
    frame.tick = 1;
    auto gate = [&] { return sound.update_race(frame, std::array{0}, {}); };
    check(!gate() && !sound.collision({"left.au", 1, 1, 4}), "Protected loops admitted a priority-zero shot");
    sound.stop_board();
    check(!gate() && !sound.collision({"left.au", 1, 1, 4}), "Refused sample did not consume the trigger timer");
    now += 2000;
    check(gate() && sound.collision({"left.au", 1, 1, 4}), "Refused samples did not rearm after two seconds");
}

void material_retrigger_order() {
    Fixture files;
    fs::create_directories(files.root / "Data");
    std::ofstream(files.root / "Data/Sound_Config.txt") << "sample_channel_num = 2;\n";
    files.au("left.au", 44100, 0x90, 0xff);
    files.au("right.au", 44100, 0xff, 0x90);
    const Installation game(files.root);
    Monitor monitor;
    static std::uint64_t now;
    now = 0;
    DownhillSound sound(game, [] { return now; });
    monitor.attach(sound);

    auto retrigger = [&](RideAudioEdge edge) {
        sound.reset();
        now += 2000;
        check(sound.collision({"left.au", 1, 1, 7}), "No prior scenery voice");
        RideAudioUpdate shot{};
        shot.edge = edge;
        shot.impact = {"right.au", 1, 1, true};
        check(sound.update(shot) == 1, "No first shot");
        shot.impact.base_volume = 0.5f;
        check(sound.update(shot) == 1, "Shot did not retrigger");
        monitor.capture(sound, 30);
    };
    retrigger(RideAudioEdge::landing);
    monitor.expect(15, 0, 0.5f, "Landing freed its old channel before arbitration or left its old shot playing");
    retrigger(RideAudioEdge::jump);
    monitor.expect(15, 0, 0.5f, "Takeoff freed its old channel before arbitration or left its old shot playing");
    retrigger(RideAudioEdge::crunch);
    monitor.expect(15, 1, 0.5f, "Direct crunch did not free its old channel before arbitration");

    sound.stop_board();
    RideAudioUpdate event{};
    event.riding = {"right.au", 1, 1, true};
    event.canting = {"left.au", 1, 1, true};
    event.edge = RideAudioEdge::landing;
    event.impact = {"right.au", 0.5f, 1, true};
    check(sound.update(event) == 0, "Material shot displaced a protected loop");
    monitor.capture(sound, 30);
    monitor.expect(15, 1, 1, "Failed shot damaged the loop mix");
    event.riding = {};
    event.canting.start = false;
    check(sound.update(event) == 1, "Failed shot prevented the next landing after a channel freed");
    monitor.capture(sound, 30);
    monitor.expect(15, 1, 0.5f, "Landing recovery damaged the remaining loop");
}

void hud_loop_priority() {
    Fixture files;
    fs::create_directories(files.root / "Data");
    std::ofstream(files.root / "Data/Sound_Config.txt") << "sample_channel_num = 1;\n";
    files.au("hud.au", 1764, 0x90, 0xff);
    files.au("rival.au", 1764, 0xff, 0x90);
    const Installation game(files.root);
    Monitor monitor;
    DownhillSound sound(game, nullptr, .04f, 2);
    monitor.attach(sound);

    for (const bool canting : {false, true}) {
        RideAudioUpdate hud{}, rival{};
        auto& loop = canting ? hud.canting : hud.riding;
        loop = {"hud.au", 1, 1, true};
        (canting ? rival.canting : rival.riding) = {"rival.au", 1, 1, true};

        sound.reset();
        sound.update(hud, 0);
        sound.update(rival, 1);
        loop.start = false;
        loop.base_volume = .5f;
        sound.update(hud, 0);
        monitor.capture(sound, 30);
        monitor.expect(15, .5f, 0, "Rival material change stole the HUD rider's loop");

        sound.reset();
        sound.update(rival, 1);
        monitor.capture(sound, 30);
        monitor.expect(15, 0, 1, "Rival material loop did not get the free channel");
        loop.start = true;
        sound.update(hud, 0);
        monitor.capture(sound, 30);
        monitor.expect(15, .5f, 0, "HUD material change did not displace the rival's loop");
    }
}

void material_reaction_order() {
    Fixture files;
    fs::create_directories(files.root / "Data");
    std::ofstream(files.root / "Data/Sound_Config.txt") << "sample_channel_num = 1;\n";
    files.au("effect.au", 1764, 0x90, 0xff);
    files.au("line.au", 1764, 0xff, 0x90);
    const Installation game(files.root);
    Monitor monitor;
    DownhillSound sound(game);
    monitor.attach(sound);

    for (const auto edge : {RideAudioEdge::jump, RideAudioEdge::landing}) {
        RideAudioUpdate event{};
        event.edge = edge;
        event.impact = {"effect.au", 1, 1, true};
        if (edge == RideAudioEdge::landing) event.full_stop = {"effect.au", 1, 1, true};

        sound.reset();
        sound.update_material(event, {}, 1);
        monitor.capture(sound, 30);
        monitor.expect(15, 1, 0, "Material effect did not play without a rider line");

        sound.reset();
        sound.update_material(event, {"line.au", .5f}, 1);
        monitor.capture(sound, 30);
        monitor.expect(15, 0, .5f, "Material effect took the channel after the rider line");
    }
}

void field_material_reaction_order() {
    Fixture files;
    fs::create_directories(files.root / "Data");
    std::ofstream(files.root / "Data/Sound_Config.txt") << "sample_channel_num = 1;\n";
    files.au("landing.au", 1764, 0xff, 0x90);
    files.au("crunch.au", 1764, 0x90, 0xff);
    files.au("hard_stop.au", 1764, 0x90, 0xff);
    files.au("line.au", 1764, 0x90, 0xff);
    const Installation game(files.root);
    Monitor monitor;
    DownhillSound sound(game, nullptr, 0, 2);
    monitor.attach(sound);

    CapturedMaterialMix field(2);
    RideAudioUpdate sideways{}, landing{};
    sideways.edge = RideAudioEdge::crunch;
    sideways.impact = {"crunch.au", 1, 1, true};
    sideways.full_stop = {"hard_stop.au", 1, 1, true};
    sideways.hard_landing_speech = true;
    landing.edge = RideAudioEdge::landing;
    landing.impact = {"landing.au", 1, 1, true};

    const auto line = RideSoundCapture::Cue{RideSoundCapture::Kind::material_speech, 0, {"line.au", .5f}};
    std::array cues{line};
    field.queue(0, sideways);
    field.queue(1, landing);
    field.play(sound, cues, 1);
    monitor.capture(sound, 30);
    monitor.expect(15, 0, 1, "First rider's hard-landing line displaced a later rider's landing");

    sound.reset();
    cues[0] = line;
    field.queue(1, landing);
    field.queue(0, sideways);
    field.play(sound, cues, 1);
    monitor.capture(sound, 30);
    monitor.expect(15, .5f, 0, "Last rider's hard-landing line did not follow its own board effect");
}

void single_sample_channel() {
    Fixture files;
    fs::create_directories(files.root / "Data");
    std::ofstream(files.root / "Data/Sound_Config.txt") << "sample_channel_num = 1;\n";
    files.au("left.au", 44100, 0x90, 0xff);
    files.au("right.au", 44100, 0xff, 0x90);
    const Installation game(files.root);
    Monitor monitor;
    DownhillSound sound(game);
    monitor.attach(sound);
    RideAudioUpdate event{};
    event.edge = RideAudioEdge::landing;
    event.impact = {"left.au", 1, 1, true};
    event.full_stop = {"right.au", 1, 1, true};
    check(sound.update(event) == 1, "Stolen simultaneous shot counted as a start");
    monitor.capture(sound, 30);
    monitor.expect(15, 0, 1, "Same-dispatch replacement kept a stolen shot");
    event = {};
    event.riding = {"left.au", 1, 1, true};
    event.canting = {"right.au", 0.5f, 1, true};
    sound.update(event);
    event.riding = {};
    event.canting.start = false;
    sound.update(event);
    check(!sound.rider_voice({"left.au"}), "Stopping the old owner cleared the replacement channel");
    monitor.capture(sound, 30);
    monitor.expect(15, 0, 0.5f, "Later loop did not win the equal-priority channel");
}

void category_gains() {
    Fixture files;
    files.wind();
    files.au("Data/snd/beep.au", 1764, 0x90, 0xff);
    files.au("ride.au", 441, 0x90, 0xff);
    files.au("bump.au", 1764, 0xff, 0x90);
    files.au("line.au", 1764, 0x10, 0xff);
    const Installation game(files.root);
    Monitor monitor;
    static std::uint64_t now;
    now = 0;
    DownhillSound sound(game, [] { return now; });
    sound.set_effects_gain(0.25f);
    monitor.attach(sound);
    now = 2000;
    LiveFrame frame;
    frame.tick = 1;
    publish_listener(sound, {{}, {0, 0, 1}, {0, 0, 2}});
    RideAudioUpdate event{};
    event.riding = {"ride.au", 0.75f, 1, true};
    sound.update(event);
     check(sound.update_race(frame, std::array{0}, std::array<CourseGate, 1>{}) && sound.collision({"bump.au", 0.75f}) &&
               sound.rider_voice({"line.au", 0.1f}),
           "Category mix did not start all effects");
     sound.position_rider(0, {0, 0, 2}, {});
     monitor.capture(sound, 30);
    // Left: two capped effects at 25%, minus an independent line at 0.1 * 2.5.
    monitor.expect(15, 0.25f, 0.25f, "Effects gain scaled speech or was applied before source clipping");
    sound.reset();
    publish_listener(sound, {{}, {0, 0, 1}, {0, 0, 2}});
    sound.update(event);
     sound.stop_board();
     check(sound.rider_voice({"line.au", 0.1f}), "No finish line");
     sound.stop_motion();
     sound.position_rider(0, {0, 0, 2}, {});
     monitor.capture(sound, 30);
    monitor.expect(15, -0.25f, 0, "Motion stop cut the spatial rider line or kept the board");
    sound.reset();
    for (int i = 0; i < 100; ++i) sound.update_wind({0, 4, 0}, 24);
    monitor.capture(sound, 30);
    constexpr float whistle = -(2.f / 64) * 16384 / 15996;
    monitor.expect(15, whistle, whistle, "Wind bypassed effects gain or quantized before master");
    sound.reset();
     publish_listener(sound, {{}, {0, 0, 1}, {0, 0, 2}});
     check(sound.rider_voice({"line.au", 0.75f}, 0.3f), "No independent speech master");
     sound.position_rider(0, {0, 0, 2}, {});
     monitor.capture(sound, 30);
    monitor.expect(15, -19.f / 64, 0, "Speech master must follow source clipping and precede quantization");
}

void race_playback() {
    Fixture files;
    files.wind();
    files.au("Data/snd/Beep.AU", 1764, 0x90, 0xff); // 80 ms, left only
    files.au("ride.au", 441, 0xff, 0x90);
    const Installation game(files.root);
    Monitor monitor;
    static std::uint64_t now;
    now = 5000;
    const auto outputs = audio_outputs();
    check(!outputs.empty(), "Cannot enumerate dummy ride output");
    set_audio_output(outputs.front());
    DownhillSound sound(game, [] { return now; });
    monitor.attach(sound);
    const auto* device = SDL_GetAudioDeviceName(sound.device());
    check(device && outputs.front() == device && sound.output_warning().empty(),
          "Ride events not routed to the selected audio output");
    LiveFrame frame;
    // Two separate second-checkpoint objects, as on Village Easy.
    std::array<int, 5> gates{-1, -1, -1, -1, -1};
    auto dispatch = [&](unsigned tick, unsigned elapsed_ms) {
        now = 5000 + elapsed_ms;
        frame.tick = tick;
        return sound.update_race(frame, gates, std::array<CourseGate, 5>{});
    };
    frame.ready = true;
    check(!dispatch(12, 110), "Ready prompt played a gate cue");
    frame.ready = false;
    frame.go = true;
    check(!dispatch(202, 2010), "Go prompt played a gate cue");
    frame.go = false;
    frame.released = true;
    check(!dispatch(302, 3010), "Movement release played a gate cue");
    frame.phase = RacePhase::running;
    gates[0] = 399;
    publish_listener(sound, {{}, {0, 0, 1}, {10, 0, 0}});
    check(dispatch(400, 4000) == 1, "Shared start did not play on the crossing step");
    check(!dispatch(401, 4010), "Stale crossing played on the following step");
    SDL_Event removed{};
    removed.type = SDL_EVENT_AUDIO_DEVICE_REMOVED;
    removed.adevice.which = sound.device();
    check(SDL_PushEvent(&removed), "Cannot signal ride output removal");
    sound.update_output();
    check(sound.device() != removed.adevice.which && SDL_AudioDevicePaused(sound.device()) &&
              sound.output_warning().contains("system default") && audio_output() == outputs.front(),
          "Ride output disconnect lost the pause state or replaced the saved device");
    monitor.attach(sound);
    monitor.capture(sound, 110);
    monitor.expect(20, 1, 0, "Wrong gate sample, base volume or channel");
    monitor.expect(65, 1, 0, "Gate sample did not retain the file rate");
    monitor.expect(100, 0, 0, "Gate sample looped");

    // No corresponding timer result: an out-of-order or repeated split
    // still reaches its sound source. The second plane hit is too soon.
    gates[2] = 700;
    check(dispatch(701, 7000) == 1, "Split sound depended on an accepted result");
    gates[2] = 701;
    gates[3] = 701;
    check(dispatch(702, 7010) == 1, "Repeated hit stacked or distinct gate was suppressed");
    monitor.capture(sound, 30);
    monitor.expect(15, 2, 0, "Gate instances did not retain independent voices");
    gates[2] = 900;
    check(!dispatch(901, 8999), "Gate retriggered inside two real seconds");
    gates[2] = 901;
    check(dispatch(902, 9000) == 1, "Suppressed crossing postponed the gate deadline");

    sound.reset();
    gates[1] = 100;
    check(!dispatch(101, 10999), "Restart did not arm a new gate timer");
    monitor.capture(sound, 30);
    monitor.expect(15, 0, 0, "Restart left a previous gate voice playing");
    RideAudioUpdate ride{};
    ride.riding = {"ride.au", 1, 1, true};
    sound.update(ride);
    sound.update_wind({0, 4, 0}, 24);
    frame.phase = RacePhase::missed_checkpoint;
    gates[4] = 200;
    check(dispatch(201, 11000) == 1, "Missed checkpoint muted the finish crossing");
    sound.stop_motion();
    monitor.capture(sound, 30);
    monitor.expect(15, 1, 0, "Terminal motion stop cut off the finish or retained a rider");
}

void wind_channel_start() {
    Fixture files;
    files.wind(true);
    std::ofstream(files.root / "Data/Sound_Config.txt") << "sample_channel_num = 1;\n";
    files.au("ride.au", 441, 0x90, 0xff);
    const Installation game(files.root);
    Monitor monitor;
    DownhillSound sound(game);
    monitor.attach(sound);
    check(!sound.rider_voice({"ride.au"}), "Wind did not reserve its channel before the first camera update");
    monitor.capture(sound, 20);
    monitor.expect(15, 0, 0, "Wind started at audible gain");

    sound.reset(); // Restart at the first sample while the device is paused.
    auto raise_wind = [&] {
        for (int i = 0; i < 100; ++i) sound.update_wind({0, 4, 0}, 24);
    };
    raise_wind();
    monitor.capture(sound, 45);
    // Both loops wanted the only channel. The later whistle won and
    // alternates every half of its 121-frame period at the file's 11,025 Hz.
    constexpr float amplitude = (11.f / 64) * 16384 / 15996;
    for (const int period : {0, 11, 22, 33}) {
        monitor.expect(period + 2, amplitude, amplitude, "Whistle sample rate or loop start");
        monitor.expect(period + 8, -amplitude, -amplitude, "Whistle loop length or final unpadded frame");
    }

    RideAudioUpdate event{};
    event.riding = {"ride.au", 1, 1, true};
    sound.update(event);
    monitor.capture(sound, 20);
    monitor.expect(15, 1, 0, "Board loop did not displace wind");
    sound.stop_board();
    raise_wind();
    monitor.capture(sound, 20);
    monitor.expect(15, 0, 0, "Camera updates restarted a stolen wind voice");

    sound.reset();
    raise_wind();
    monitor.capture(sound, 20);
    monitor.expect(2, amplitude, amplitude, "Round reset did not restart wind");
    sound.stop_motion();
    raise_wind();
    monitor.capture(sound, 20);
    monitor.expect(15, 0, 0, "Camera updates restarted stopped wind");
}

void wind_playback() {
    Fixture files;
    files.wind();
    files.au("ride.au", 441, 0xff, 0x90);
    const Installation game(files.root);
    Monitor monitor;
    set_audio_output({});
    DownhillSound sound(game);
    monitor.attach(sound);
    check(sound.has_wind(), "Wind resources not recognized");
    auto expect = [](WindGains gains, float hum, float whistle, const char* message) {
        check(std::abs(gains.hum - hum) < 1e-8f && std::abs(gains.whistle - whistle) < 1e-8f, message);
    };
    auto seed = [&] {
        sound.reset();
        expect(sound.update_wind({0, 4, 0}, 3), 0, 0, "Wind seed, negative height or reset");
    };
    seed();
    expect(sound.update_wind({0.125f, 4, 0}, 6), 0.00075f, 0.0008f, "Ordinary wind factors");
    expect(sound.update_wind({0.125f, 4, 0}, 6), 0.000735f, 0.001584f, "Wind inertia");
    seed();
    expect(sound.update_wind({0, 4, 0.125f}, 6, true), 0.0025f, 0.00035f, "Observer wind factors");
    seed();
    expect(sound.update_wind({0, 5, 0}, 7), 0.0012f, 0.0008f, "Exactly one unit should not teleport");
    seed();
    expect(sound.update_wind({1.25f, 4, 0}, 6), 0, 0.0008f, "Teleport must discard speed only");
    expect(sound.update_wind({1.375f, 4, 0}, 6), 0.00075f, 0.001584f, "Eye not saved on teleport");

    RideAudioUpdate event{};
    event.riding = {"ride.au", 0.25f, 1, true};
    sound.update(event);
    for (int i = 0; i < 100; ++i) sound.update_wind({i * 0.5f, 4, 0}, 24, true);
    auto expect_mix = [&](float rider, int hum, int whistle) {
        monitor.capture(sound, 70);
        constexpr float step = 16384.f / 15996 / 64;
        monitor.expect(55, step * (hum - whistle), rider - step * whistle,
                       "Wind and rider loops did not mix independently");
    };
    expect_mix(0.25f, 22, 5);
    publish_listener(sound, {{}, {0, 0, 1}, {-10, 0, 0}});
    expect_mix(0, 22, 5);
    sound.stop_rider();
    expect_mix(0, 22, 5);
    for (int i = 0; i < 100; ++i) sound.update_wind({49.5f, 4, 0}, 24);
    sound.update({});
    expect_mix(0, 2, 11);
    sound.reset();
    monitor.capture(sound, 30);
    monitor.expect(15, 0, 0, "Reset left wind playing");
}

void wind_round_continuity() {
    Fixture files;
    files.wind(true, 4411); // Positive for the first 60 frames, negative for the rest of the loop.
    const Installation game(files.root);
    Monitor monitor;
    DownhillSound sound(game);
    monitor.attach(sound);

    WindGains before;
    for (int i = 0; i < 400; ++i) before = sound.update_wind({i * 0.5f, 4, 0}, 24);
    constexpr float step = 16384.f / 15996 / 64;
    monitor.capture(sound, 25);
    monitor.expect(2, 15 * step, 12 * step, "Wind phase fixture did not start positive");

    sound.stop_board(); // Same-course finish, then rewind into spectator playback.
    sound.restart_round();
    auto gains = sound.update_wind({0, 4, 0}, 4, true);
    check(std::abs(gains.hum - before.hum * 0.98f) < 1e-7f &&
          std::abs(gains.whistle - before.whistle * 0.98f) < 1e-7f,
          "Replay rewind cleared wind inertia instead of suppressing displacement");
    monitor.capture(sound, 20);
    monitor.expect(2, -9 * step, -12 * step, "Replay rewind restarted the playing whistle");

    // A same-course retry with a near eye must preserve the last displacement baseline too.
    sound.restart_round();
    sound.update_wind({0.5f, 4, 0}, 4, true);
    monitor.capture(sound, 20);
    monitor.expect(2, -8 * step, -12 * step, "Retry lost the eye or missed the next hum gain step");

    sound.reset();
    sound.update_wind({0.5f, 4, 0}, 4, true);
    monitor.capture(sound, 20);
    monitor.expect(2, 0, 0, "A true reset must clear the previous eye and both gains");
}

void network_pause_wind() {
    Fixture files;
    files.wind(true, 4411);
    files.au("ride.au", 441, 0x90, 0xff);
    const Installation game(files.root);
    Monitor monitor;
    DownhillSound sound(game);
    monitor.attach(sound);
    WindGains before;
    for (int i = 0; i < 100; ++i) before = sound.update_wind({0, 4, 0}, 24);
    RideAudioUpdate event{};
    event.riding = {"ride.au", 1, 1, true};
    sound.update(event);

    sound.pause_network(true);
    const auto held = sound.update_wind({1, 4, 0}, 4, true);
    check(held.hum == before.hum && held.whistle == before.whistle, "Network pause changed the wind observer");
    constexpr float whistle = (11.f / 64) * 16384 / 15996;
    monitor.capture(sound, 25);
    monitor.expect(2, whistle, whistle, "Network pause silenced wind or left the board playing");
    monitor.expect(15, -whistle, -whistle, "Whistle clock did not advance during network pause");

    sound.pause_network(false);
    monitor.capture(sound, 20);
    monitor.expect(2, 1 - whistle, -whistle, "Network resume restarted wind or failed to resume the board");
}

void wind_precision() {
    Fixture files;
    files.wind();
    std::ofstream(files.root / "Data/GENERAL/Object_Classes.txt")
        << "Wind_Sound { sound_inertia = 1; "
           "humm_vol_max = 2; humm_h_vol_fact = 1.5; humm_v_vol_fact = 0.01; "
           "whistle_vol_max = 2; whistle_h_vol_fact = 1.5; };\n";
    const Installation game(files.root);
    DownhillSound sound(game);

    sound.update_wind({}, 0);
    const auto jump = sound.update_wind({1, 0x1p-12f, 0x1p-12f}, 0x1p-12);
    check(jump.hum == 0, "Rounded component sums made an over-unit wind jump look exactly one unit");

    const glm::vec3 eye(0, 128, 0);
    const auto thin_gap = sound.update_wind(eye, 128 + 0x1p-18);
    check(thin_gap.hum == 0x1.8p-18f && thin_gap.whistle == 0x1.8p-18f,
          "Rounding the terrain height erased the wind's altitude term");

    const auto midpoint_gap = sound.update_wind(eye, 129 + 0x1p-24);
    check(midpoint_gap.hum == 0x1.800002p0f && midpoint_gap.whistle == 1.5f,
          "Hum and whistle used the same rounding point for the wind's altitude term");
}

void sparse_wind_gain() {
    Fixture files;
    files.wind();
    std::ofstream(files.root / "Data/GENERAL/Object_Classes.txt")
        << "Wind_Sound { sound_inertia = 1; whistle_vol_max = 1.5; whistle_h_vol_fact = 1; };\n";
    const Installation game(files.root);
    Monitor monitor;
    DownhillSound sound(game);
    monitor.attach(sound);
    sound.set_effects_gain(0.5f);
    sound.update_wind({0, 4, 0}, 6);
    monitor.capture(sound, 20);
    constexpr float whistle = -(48.f / 64) * 16384 / 15996;
    monitor.expect(15, whistle, whistle, "Sparse wind settings or master order lost a valid whistle gain");
}

} // namespace

int main(int argc, char** argv) {
    try {
        check(SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "dummy", SDL_HINT_OVERRIDE),
              "Cannot select dummy audio driver");
        playback();
         spatial_playback();
         moving_sources();
         moving_loop_resume();
         spatial_speech_start();
         optional_playback();
        placement_selection();
        gate_selection();
        departing_placement_arbitration();
        paused_replacement();
        unavailable_material_cues();
        independent_riders();
        encounter_order_arbitrates_samples();
        sample_priorities();
        material_retrigger_order();
        hud_loop_priority();
        material_reaction_order();
        field_material_reaction_order();
        single_sample_channel();
        category_gains();
        race_playback();
        wind_channel_start();
        wind_playback();
        wind_round_continuity();
        network_pause_wind();
        wind_precision();
        sparse_wind_gain();
        for (int i = 1; i < argc; ++i) {
            const Installation game(argv[i]);
            installed_field(game);
            installed_simulated_solo_voice(game);
            installed_initial_rider_order(game);
            installed_timed_ghost_audio(game);
            installed_replay_audio(game);
            installed_finish_gate_feedback(argv[i]);
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
