#include "ride_announcer.hpp"
#include "review_actor.hpp"
#include "ride_audio.hpp"
#include "rider_sounds.hpp"
#include "rival_pilot.hpp"
#include "simulation_clock.hpp"
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <random>
#include <stdexcept>
#include <thread>

namespace {
using namespace boarder;
using namespace std::string_literals;

constexpr auto akiko_config = "data/characters/akiko/plrcnf.txt";
constexpr auto ulrika_config = "data/characters/ulrika/plrcnf.txt";

void check(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}

struct SpeechData {
    fs::path root = fs::temp_directory_path() / ("boarderzone-speech-" + std::to_string(std::random_device{}()));
    SpeechData() {
        check(fs::create_directory(root), "Cannot create speech directory");
        const auto folder = root / "data/snd/arena";
        fs::create_directories(folder);
        std::ofstream(folder / "rules.txt") << R"(
welcome_to { "intro.au" EVENT_NAME };
next_up { "next.au" CHARACTER_NAME };
big_air { "air.au" };
half_pipe { "next.au" };
akiko { "rider.au" };
ulrika { "ulrika.au" };
landing { "absent.au" TRICK_NAME };
method { "grab.au" };
EVENT_NAME { big_air };
CHARACTER_NAME { akiko };
TRICK_NAME { "intro.au" };
jumping { TRICK_NAME };
falling { TRICK_NAME };
fall_variant { 2 "grab.au"
               6 "air.au"
               1 "air.au" CHARACTER_NAME };
echo { "air.au" };
extended { "stereo.au" };
silent { 1 };
verdict { 1 "next.au"
          1 "air.au"
          1 "rider.au" };
big_air_success { "next.au" "air.au" "air.au" CHARACTER_NAME };
pipe_success { "grab.au" CHARACTER_NAME };
row { "air.au" "air.au" "air.au" "air.au" "air.au" "air.au" "air.au" "air.au" "air.au" "air.au" "air.au" "air.au" "air.au" "air.au" "air.au" "air.au" };
rally { row row row row row row row row row row row row row row row row "grab.au" verdict };
encore { rally rally verdict };
)";
        const auto sample = ".snd\0\0\0\x18\0\0\0\x08\0\0\0\x01\0\0\x56\x22\0\0\0\x01"
                            "\xff\x7f\xfe\x7e\xd5\x55\x90\x10"s;
        for (const char* name : {"intro", "next", "air", "rider", "ulrika", "grab"})
            std::ofstream(folder / (name + ".au"s), std::ios::binary) << sample;
        // 161 stereo frames at 8 kHz: just over two simulation ticks.
        std::ofstream(folder / "stereo.au", std::ios::binary)
            << ".snd\0\0\0\x18\0\0\x01\x42\0\0\0\x01\0\0\x1f\x40\0\0\0\x02"s
            << std::string(322, '\xff');
    }
    ~SpeechData() { std::error_code error; fs::remove_all(root, error); }
};

void judged_requests(const Installation& game) {
    std::uint32_t seed = 1;
    RideAnnouncer speaker(game, "data/snd/arena/rules.txt", "data/snd/arena", akiko_config,
                          "half_pipe", 0, seed, RideAnnouncer::Clock::simulation);
    const TrickSpeech venue{"EVENT_NAME", {}, true};
    speaker.introduce(RideAnnouncer::Introduction::rider_only);
    speaker.submit({&venue, 1}, 1);
    speaker.update();
    check(seed == 0xcae1df84 && speaker.report().at("last_clip") == "data/snd/arena/air.au",
          "Rider-only start replaced the authored venue or drew a welcome");

    seed = 1;
    speaker.introduce(RideAnnouncer::Introduction::event_and_rider);
    const TrickSpeech jump{"jumping", {}, false, true};
    for (unsigned tick = 1; tick <= 4; ++tick) {
        speaker.update();
        speaker.submit({&jump, 1}, tick);
        check(seed == 0x3d6c1037, "Launch interruption consumed a jump draw before the last word ended");
        if (tick == 2) check(speaker.report().at("last_clip") == "data/snd/arena/next.au",
                             "Event start did not bind the selected venue before the welcome");
    }
    TrickJudge pipe{};
    pipe.halfpipe = true;
    const TrickSpeech keep[]{score_speech(pipe, {{6, 6, 6, 6}, 24}), jump};
    speaker.submit(keep, 4);
    check(seed == 0x3d6c1037, "Neutral Pipe verdict released the active word early");
    const TrickSpeech clear[]{score_speech(TrickJudge{}, {{8, 0, 0, 7}, 15}), jump};
    speaker.submit(clear, 4);
    check(seed == 0x72ae7869 && speaker.report().at("queued") == 1,
          "Neutral Air verdict did not immediately release the simulated speaker");

    // Sixteen rows of sixteen literal leaves, one more leaf, then a weighted
    // verdict. Only the named nodes draw, even if the finish interrupts them.
    seed = 1;
    const TrickSpeech rally{"rally", {}, true};
    speaker.submit({&rally, 1}, 5);
    speaker.submit({&jump, 1}, 5);
    check(seed == 0xaea69ed3 && speaker.report().at("queued") == 258,
          "A long phrase lost its weighted tail or failed to suppress a jump");
    const TrickSpeech finish{"verdict", {}, true};
    speaker.submit({&finish, 1}, 5);
    speaker.update();
    check(seed == 0x12dbce4a && speaker.report().at("last_clip") == "data/snd/arena/next.au" &&
          speaker.report().at("queued") == 0, "Finish rerolled or replayed interrupted words");

    seed = 1;
    const TrickSpeech encore{"encore", {}, true};
    speaker.submit({&encore, 1}, 6);
    check(seed == 0xe6bb16d7 && speaker.report().at("queued") == 0,
          "Overflow left a partial phrase or skipped the final weighted draw");
}

void simulation_commentary(const Installation& game) {
    std::uint32_t seed = 1;
    RideAnnouncer speaker(game, "data/snd/arena/rules.txt", "data/snd/arena", akiko_config,
                          "big_air", 0, seed, RideAnnouncer::Clock::simulation);
    const TrickSpeech long_word{"extended", {}, true};
    const TrickSpeech jump{"jumping", {}, false, true};
    speaker.submit({&long_word, 1}, 0);
    const auto after_word = seed;
    speaker.submit({&jump, 1}, 0);
    speaker.update();
    speaker.pause(true);
    for (int i = 0; i < 4; ++i) speaker.update();
    speaker.pause(false);
    for (unsigned tick = 1; tick <= 3; ++tick) {
        if (tick > 1) speaker.update();
        speaker.submit({&jump, 1}, tick);
        speaker.submit({&jump, 1}, tick);
        check(seed == after_word, "Idle offer consumed time or interrupted a muted stereo sample");
    }
    speaker.update();
    speaker.submit({&jump, 1}, 4);
    check(seed != after_word && speaker.report().at("queued") == 1,
          "Idle offer missed the first boundary after the stereo sample");
    const auto accepted = seed;
    speaker.enable_playback(.5f);
    speaker.update();
    speaker.submit({&jump, 1}, 5);
    check(seed == accepted && speaker.report().at("last_clip") == "data/snd/arena/intro.au",
          "Enabling playback dropped the queued word or changed the idle gate");
    speaker.update();
    speaker.submit({&jump, 1}, 6);
    check(seed != accepted, "Device completion delayed the simulated one-tick word");
    speaker.submit({&long_word, 1}, 7);
    speaker.update();
    speaker.stop();
    speaker.submit({&jump, 1}, 8);
    check(speaker.report().at("request_tick") == 8, "Interrupted speech retained its busy clock");
}

void review_commentary(const Installation& game) {
    using namespace std::chrono_literals;
    std::uint32_t seed = 1;
    RideAnnouncer speaker(game, "data/snd/arena/rules.txt", "data/snd/arena", akiko_config, "big_air", .5f, seed);
    constexpr unsigned finish_tick = 2193;
    const auto verdict = score_speech(TrickJudge{}, {{9, 0, 0, 10}, 19});
    speaker.submit({&verdict, 1}, finish_tick);
    speaker.update();
    check(speaker.report().at("last_clip") == "data/snd/arena/next.au" &&
          speaker.report().at("queued") == 3, "Finish verdict did not start in live runout");
    const auto finish_seed = seed;

    Trajectory record;
    record.points = {{0, 0, 0}, {0, 0, 1}, {0, 0, 2}, {0, 0, 3}};
    record.orientations.resize(4, glm::mat3(1.f));
    record.cant_angles.resize(4);
    record.no_contact.resize(4);
    ReviewActor review(record);
    const RecoveryView observer{};
    review.step(2.f, observer, false, true);

    const auto cycle = [&](float rate) {
        // The level speaker runs before the ghost actors, even at replay rate zero.
        speaker.update();
        if (review.step(rate, observer, false, true) == ReviewStep::rewind) {
            review.reset();
            review.step(0.f, observer, false, true);
        }
        return speaker.report();
    };
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    const auto listen = [&](float rate, unsigned word, std::string_view clip) {
        auto state = cycle(rate);
        while (state.at("clips_started") < word && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(1ms);
            state = cycle(rate);
        }
        check(state.at("clips_started") == word && state.at("last_clip").get_ref<const std::string&>() == clip &&
              state.at("request_tick") == finish_tick && state.at("last_rule") == "big_air_success" &&
              state.at("interruptions") == 0 && seed == finish_seed,
              "Review interrupted or retriggered the live finish verdict");
    };

    listen(0.f, 2, "data/snd/arena/air.au");
    check(review.frame().cursor == 2.f, "Stopped playback did not keep its position");
    listen(-1.f, 3, "data/snd/arena/air.au");
    check(review.frame().cursor < 2.f, "The repeated word was not tested during reverse playback");
    review.reset(); // Rewind the same captured run without registering another finish.
    listen(4.f, 4, "data/snd/arena/rider.au");
    auto state = cycle(4.f);
    while (state.at("playing").get<bool>() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(1ms);
        state = cycle(4.f);
    }
    check(!state.at("playing").get<bool>() && state.at("queued") == 0 && state.at("clips_started") == 4 &&
          state.at("request_tick") == finish_tick && state.at("last_rule") == "big_air_success" &&
          state.at("interruptions") == 0 && seed == finish_seed,
          "Repeating the review registered or started another finish call");
}

void finish_interrupts(const Installation& game) {
    // Both G 100ac863 paths preserve earlier speech for a neutral Pipe score,
    // but both 100acb81 paths clear it for a neutral Big Air score.
    std::uint32_t seed = 1;
    RideAnnouncer speaker(game, "data/snd/arena/rules.txt", "data/snd/arena", ulrika_config, "half_pipe", .5f, seed);
    speaker.introduce(RideAnnouncer::Introduction::rider_only);
    speaker.update();
    auto judge = TrickJudge{};
    judge.halfpipe = true;
    const auto neutral_pipe = score_speech(judge, {{9, 4, 4, 5}, 22});
    speaker.submit({&neutral_pipe, 1}, 16);
    check(speaker.report().at("queued") == 1 && speaker.report().at("interruptions") == 0,
          "A neutral Halfpipe score removed the rider's pending name");

    const auto success = score_speech(judge, {{8, 8, 8, 8}, 32});
    speaker.submit({&success, 1}, 17);
    speaker.update();
    check(speaker.report().at("last_clip") == "data/snd/arena/grab.au" &&
          speaker.report().at("queued") == 1 && speaker.report().at("interruptions") == 1,
          "Halfpipe praise was queued behind an earlier rider introduction");

    judge.halfpipe = false;
    const auto neutral_air = score_speech(judge, {{8, 0, 0, 7}, 15});
    const auto finish_seed = seed;
    speaker.submit({&neutral_air, 1}, 18);
    speaker.update();
    check(speaker.report().at("clips_started") == 2 && speaker.report().at("queued") == 0 &&
          !speaker.report().at("playing").get<bool>() && seed == finish_seed,
          "A neutral Big Air score left a stale congratulation or drew a replacement");
}

void installed_speech(const fs::path& root) {
    const Installation game(root);
    constexpr auto phrases = "data/snd/announcer/lines.txt";
    constexpr auto samples = "data/snd/announcer";
    struct RiderCue { const char* config; const char* clip; };
    // Both editions bind the parent of player_config_file (G 10093c40 /
    // 10092a92), including riders whose player_name has an uppercase initial.
    constexpr RiderCue riders[]{
        {"data/characters/vincent/plrcnf.txt", "data/snd/announcer/05cn01a.au"},
        {ulrika_config, "data/snd/announcer/05cn02a.au"},
        {"data/characters/keith/plrcnf.txt", "data/snd/announcer/05cn03a.au"},
        {"data/characters/karl/plrcnf.txt", "data/snd/announcer/05cn04a.au"},
        {akiko_config, "data/snd/announcer/05cn05a.au"},
        {"data/characters/mike/plrcnf.txt", "data/snd/announcer/05cn06a.au"},
    };
    for (const auto& [config, clip] : riders) {
        game.require(config);
        std::uint32_t seed = 5;
        RideAnnouncer speaker(game, phrases, samples, config, "big_air", .5f, seed);
        // Seed 5 chooses CHARACTER_NAME judgement_verb_praise. This checks
        // that the actual name clip starts before the second word.
        const auto success = score_speech(TrickJudge{}, {{9, 0, 0, 10}, 19});
        speaker.submit({&success, 1}, 1);
        speaker.update();
        const auto report = speaker.report();
        if (report.at("last_clip") != clip || report.at("clips_started") != 1 || report.at("queued") != 1)
            throw std::runtime_error("Wrong installed Big Air congratulation for "s + config);
    }
}
} // namespace

int main(int argc, char** argv) try {
    check(setenv("SDL_AUDIO_DRIVER", "dummy", 1) == 0, "Cannot select silent device");
    SpeechData data;
    const Installation game(data.root);
    simulation_commentary(game);
    judged_requests(game);

    // A medium jump rolls before its speech cooldown. Even when it cannot
    // play a rider line, the retail fall weights can now also say the rider's name.
    {
        std::uint32_t alone_random = 1;
        std::uint32_t reaction_random = 1;
        RideAnnouncer alone(game, "data/snd/arena/rules.txt", "data/snd/arena", akiko_config, "big_air", .5f,
                            alone_random);
        RideAnnouncer after_reaction(game, "data/snd/arena/rules.txt", "data/snd/arena", akiko_config, "big_air", .5f,
                                     reaction_random);
        RiderSounds rider(game, "data/characters/akiko/player.txt", reaction_random);
        RideAudioUpdate takeoff{};
        takeoff.edge = RideAudioEdge::jump;
        check(rider.material(takeoff, 1, true).file.empty(), "A medium jump spoke during the rider cooldown");
        const TrickSpeech fall{"fall_variant", {}, true};
        alone.submit({&fall, 1}, 1);
        after_reaction.submit({&fall, 1}, 1);
        check(alone.report().at("queued") == 1 && after_reaction.report().at("queued") == 2,
              "A preceding rider variant draw did not add the rider's name to the fall line");
    }

    std::uint32_t speaker_random = 1;
    RideAnnouncer speaker(game, "data/snd/arena/rules.txt", "data/snd/arena", akiko_config, "big_air", .5f, speaker_random);
    speaker.introduce(RideAnnouncer::Introduction::event_and_rider);
    speaker.pause(true);
    speaker.update();
    check(speaker.report().at("queued") == 4 && speaker.report().at("clips_started") == 0,
          "Paused start played or skipped the rider introduction");
    speaker.pause(false);
    check(speaker.report().at("clips_started") == 0, "Resuming between ticks started a new word");
    speaker.update();
    speaker.pause(true);
    const TrickSpeech offer{.rule = "next_up", .trick = {}, .idle_only = true};
    speaker.submit({&offer, 1}, 1);
    const auto intro = speaker.report();
    check(intro.at("queued") == 3 && intro.at("last_clip") == "data/snd/arena/intro.au" &&
          !intro.at("playing").get<bool>() && intro.at("gain") == 25.f / 64,
          "Busy speaker accepted a second introduction or played out of order");
    speaker.pause(false);
    const TrickSpeech landing{.rule = "landing", .trick = {"method"}, .clear = true};
    speaker.submit({&landing, 1}, 425);
    speaker.update();
    speaker.update();
    const auto report = speaker.report();
    check(report.at("clips_started") == 2 && report.at("last_clip") == "data/snd/arena/grab.au" &&
          report.at("request_tick") == 425 && report.at("skipped") == 1 && report.at("interruptions") == 1,
          "An interrupted introduction or missing word blocked a trick call");

    // A handle alone does not imply busy. Keep offering without a frame
    // update: the first request after the final word drains must get in.
    speaker.pause(true);
    speaker.submit({&offer, 1}, 426);
    check(speaker.report().at("queued") == 0, "Paused word accepted an idle-only request");
    speaker.pause(false);
    using namespace std::chrono_literals;
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    do {
        speaker.submit({&offer, 1}, 427);
        if (speaker.report().at("queued") != 0) break;
        std::this_thread::sleep_for(1ms);
    } while (std::chrono::steady_clock::now() < deadline);
    const auto resumed = speaker.report();
    check(resumed.at("queued") == 2 && resumed.at("request_tick") == 427 && resumed.at("skipped") == 1 &&
          !resumed.at("playing").get<bool>(), "Finished word blocked an idle-only request");
    speaker.update();
    speaker.introduce(RideAnnouncer::Introduction::event_and_rider);
    const auto replaced = speaker.report();
    check(replaced.at("queued") == 4 && !replaced.at("playing").get<bool>() && replaced.at("interruptions") == 2,
          "Mode introduction did not replace the current and queued words");
    speaker.stop();
    speaker.update();
    check(speaker.report().at("queued") == 0 && !speaker.report().at("playing").get<bool>(),
          "A word survived restart");

    speaker.introduce(RideAnnouncer::Introduction::rider_only);
    speaker.update();
    const auto rider_intro = speaker.report();
    check(rider_intro.at("last_clip") == "data/snd/arena/next.au" && rider_intro.at("queued") == 1,
          "A rider-only introduction announced the venue before the rider");

    std::uint32_t calls_random = 1;
    RideAnnouncer calls(game, "data/snd/arena/rules.txt", "data/snd/arena", akiko_config, "big_air", .5f, calls_random);
    const TrickSpeech jump{"jumping", {}, false, true};
    calls.submit({&jump, 1}, 1);
    calls.submit({&jump, 1}, 2);
    calls.update();
    check(calls.report().at("last_clip") == "data/snd/arena/intro.au" && calls.report().at("request_tick") == 1,
          "A jump before the first landing lost the authored trick or accepted a second pending call");

    const TrickSpeech same_tick[]{landing, {"falling", {}, true}};
    calls.submit(same_tick, 425);
    calls.update();
    const auto fall = calls.report();
    check(fall.at("last_clip") == "data/snd/arena/grab.au" && fall.at("queued") == 0 &&
          fall.at("skipped") == 0 && fall.at("interruptions") == 2,
          "A same-tick fall played the pending landing or forgot its trick binding");

    // Two draws for jumping, three each for landing and falling. Draw nine
    // (26962 % 3) picks the middle clip despite the interrupted landing.
    const TrickSpeech finish[]{{{}, {}, true}, {"verdict", {}, false, true}};
    calls.submit(finish, 426);
    calls.update();
    check(calls.report().at("last_clip") == "data/snd/arena/air.au" && calls.report().at("request_tick") == 426,
          "Clear-only finish blocked idle speech or a rejected jump consumed a draw");

    // Silence consumes a draw but leaves no pending word. A quoted word
    // in the next binding is queued immediately, blocking the third offer.
    const TrickSpeech offers[]{{"silent", {}, true}, {"jumping", {"\"GRAB.AU\""}, false, true}, offer};
    calls.submit(offers, 427);
    calls.update();
    const auto literal = calls.report();
    check(literal.at("last_rule") == "jumping" && literal.at("last_clip") == "data/snd/arena/grab.au" &&
          literal.at("queued") == 0 && literal.at("skipped") == 0,
          "A silent line blocked speech or a bound sample failed to reserve the announcer");

    // Requests made before the speaker update append in order. The same
    // phrase may contribute a second occurrence of the very same sample.
    const TrickSpeech overlap[]{{"echo", {}, true}, {"echo", {}, false}, {"next_up", {}, false}, offer};
    calls.submit(overlap, 428);
    unsigned expected_starts = literal.at("clips_started").get<unsigned>();
    const auto drain_deadline = std::chrono::steady_clock::now() + 2s;
    for (const auto* clip : {"air.au", "air.au", "next.au", "rider.au"}) {
        ++expected_starts;
        auto word = calls.report();
        while (word.at("clips_started") != expected_starts && std::chrono::steady_clock::now() < drain_deadline) {
            calls.update();
            word = calls.report();
            if (word.at("clips_started") == expected_starts) break;
            std::this_thread::sleep_for(1ms);
        }
        check(word.at("clips_started") == expected_starts &&
              word.at("last_clip") == "data/snd/arena/"s + clip,
              "Same-tick playback lost a repeated word or changed the request order");
    }
    check(calls.report().at("queued") == 0 && calls.report().at("last_rule") == "next_up",
          "The idle-only request joined an already occupied same-tick queue");

    // A frame can run two course cycles in succession. The word requested
    // by the first cycle must start before the second cycle interrupts it.
    std::uint32_t batched_random = 1;
    RideAnnouncer batched(game, "data/snd/arena/rules.txt", "data/snd/arena", akiko_config, "big_air", .5f, batched_random);
    SimulationClock clock;
    batched.introduce(RideAnnouncer::Introduction::event_and_rider);
    for (int left = clock.advance(5ms).dispatches; left > 0; --left) batched.update();
    check(batched.report().at("clips_started") == 0, "A paint without a course cycle started commentary");
    const TrickSpeech transitions[]{{"echo", {}, true}, {"falling", {}, true}};
    const auto batch = clock.advance(15ms);
    check(batch.dispatches == 2, "Expected two course cycles in the same paint");
    for (int i = 0; i < batch.dispatches; ++i) {
        batched.update();
        batched.submit({&transitions[i], 1}, i + 1);
    }
    const auto interrupted = batched.report();
    check(interrupted.at("clips_started") == 2 && interrupted.at("last_clip") == "data/snd/arena/air.au" &&
          interrupted.at("queued") == 1 && !interrupted.at("playing").get<bool>(),
          "The second course cycle cleared the first cycle's commentary before it could start");
    review_commentary(game);
    finish_interrupts(game);
    for (int i = 1; i < argc; ++i) installed_speech(argv[i]);
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
