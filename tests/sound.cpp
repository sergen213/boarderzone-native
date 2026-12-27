#include "music.hpp"
#include "ride_music.hpp"
#include "sound.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>

namespace {
using namespace boarder;
using namespace std::string_literals;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template<class Action>
void reject(Action action, std::string_view reason) {
    try {
        action();
    } catch (const std::runtime_error& error) {
        if (std::string_view(error.what()).contains(reason)) return;
        throw;
    }
    throw std::runtime_error("Accepted invalid audio: " + std::string(reason));
}

void pcm() {
    // AU's fields are big endian. The first mono example has an exact 24-byte
    // header and a rate different from the original game's usual 22050 Hz.
    auto mono = ".snd\0\0\0\x18\0\0\0\x08\0\0\0\x01\0\0\x2b\x11\0\0\0\x01"
                "\xff\x7f\xfe\x7e\xd5\x55\x90\x10"s;
    auto sound = read_au(mono);
    check(sound.rate == 11025 && sound.channels == 1, "AU header byte order");
    std::array<std::int16_t, 8> data;
    const auto decoded = sound.decode(data);
    check(std::ranges::equal(decoded, std::array{0, 0, 8, -8, 716, -716, 15996, -15996}),
          "G.711 sign, bias or exponent");
    check(sound.decode(data).empty(), "AU restarted at EOF");

    const auto header = ".snd\0\0\0\x1d\0\0\0\x03\0\0\0\x01\0\0\x56\x22\0\0\0"s;
    const auto stereo = header + "\x02none\0\x80\x00\x7e\xfe"s;
    auto pairs = read_au(stereo);
    check(pairs.channels == 2 && pairs.rate == 22050, "stereo header");
    check(pairs.decode(std::span(data).first(1)).empty(), "consumed half a frame");
    check(std::ranges::equal(pairs.decode(std::span(data).first(3)), std::array{32124, -32124}),
          "wrong interleave or odd output length");
    check(std::ranges::equal(pairs.decode(data), std::array{-8, 8}), "missing final exported stereo pair");
    const auto padded = header + "\x01none\0\xff\x80\x00\x7e"s;
    check(std::ranges::equal(read_au(padded).decode(data), std::array{0, 32124, -32124}),
          "played a mono trailer as PCM");
    reject([&] { read_au(stereo + "x"); }, "trailing data");
    mono[23] = 3;
    reject([&] { read_au(mono); }, "invalid AU header");
    mono[23] = 1;
    mono[4] = '\x7f';
    reject([&] { read_au(mono); }, "truncated");
}

struct Fixture {
    fs::path root = fs::temp_directory_path() / ("boarderzone-sounds-" + std::to_string(std::random_device{}()));
    Fixture() { check(fs::create_directory(root), "Cannot create sound fixture"); }
    ~Fixture() {
        std::error_code error;
        fs::remove_all(root, error);
    }
    void write(const fs::path& file, const std::string& bytes) const {
        const auto path = root / file;
        fs::create_directories(path.parent_path());
        std::ofstream output(path, std::ios::binary);
        output.exceptions(std::ios::badbit | std::ios::failbit);
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
};

const auto song = "\x17\x42\x00\x04\x62\x06\x9c\xff\x00\x64\x00\x00\x79\x4b"s;

void custom_music(const Fixture& fixture) {
    // One stereo frame at 48 kHz, with an odd, padded metadata chunk.
    const auto wave = "RIFF\x32\0\0\0WAVE"
                      "fmt \x10\0\0\0\x01\0\x02\0\x80\xbb\0\0\0\xee\x02\0\x04\0\x10\0"
                      "JUNK\x01\0\0\0x\0"
                      "data\x04\0\0\0\xff\x7f\0\x80"s;
    const auto root = fixture.root;
    reject([&] { MusicDirectory missing(root / "absent"); }, "existing music folder");
    reject([&] { MusicDirectory relative("."); }, "existing music folder");
    reject([&] { MusicDirectory empty(root); }, "No playable");
    fixture.write("nested/outside.adp", song);
    fixture.write("cover.png", wave);
    fs::create_symlink(root / "nested/outside.adp", root / "link.adp");
    fs::create_directory_symlink(root / "nested", root / "alias");
    reject([&] { MusicDirectory alias(root / "alias"); }, "existing music folder");
    reject([&] { MusicDirectory file(root / "cover.png"); }, "existing music folder");
    reject([&] { MusicDirectory no_direct_songs(root); }, "No playable");

    fixture.write("broken.adp", std::string(song.size(), 'x'));
    fixture.write("empty.wav", "");
    fixture.write("short.wav", wave.substr(0, wave.size() - 1));
    auto bad = wave;
    bad[20] = 3; // Not integer PCM.
    fixture.write("float.wav", bad);
    bad = wave;
    bad[32] = 2;
    fixture.write("alignment.wav", bad);
    bad = wave;
    bad[50] = '\xff'; // Payload extends beyond RIFF.
    fixture.write("length.wav", bad);
    bad = wave;
    bad[50] = 3; // A trailing padding byte is not part of a stereo frame.
    fixture.write("partial.wav", bad);
    fixture.write("huge.wav", wave);
    fs::resize_file(root / "huge.wav", 128 * 1024 * 1024 + 1);
    reject([&] { MusicDirectory invalid(root); }, "No playable");
    reject([&] { SoundPlayback oversized(root / "huge.wav", SoundGroup::music); }, "oversized WAV");
    reject([&] { SoundPlayback truncated(root / "length.wav", SoundGroup::music); }, "Truncated WAV chunk");

    fixture.write("z.adP", song);
    fixture.write("A.WaV", wave);
    fixture.write("a.WaV", wave);
    const MusicDirectory folder(root);
    const auto songs = folder.playlist();
    check(songs.size() == 3 && songs[0].key == "A.WaV" && songs[1].key == "a.WaV" &&
          songs[2].key == "z.adP" && folder.skipped() == 9, "Custom song order, filtering or spelling");
    check(std::ranges::all_of(songs, [](const SoundEntry& entry) {
        return entry.group == SoundGroup::music && entry.tracks && entry.halfpipe && entry.volume == .3f;
    }), "Custom playlist bypasses music mix or excludes a ride type");
    reject([&] { folder.require("../outside.adp"); }, "missing");
    reject([&] { folder.require("nested/outside.adp"); }, "missing");
    reject([&] { folder.require("link.adp"); }, "missing");
    reject([&] { folder.require((root / "z.adP").native()); }, "missing");
    const auto outputs = audio_outputs();
    check(!outputs.empty() && !outputs.front().empty(), "No named dummy playback output");
    set_audio_output(outputs.front());
    {
        SoundPlayback pcm(folder.require(songs[0].key), songs[0].group);
        check(pcm.output_warning().empty(), "Named dummy output fell back to the default");
        check(pcm.rate() == 48000 && pcm.channels() == 2 && pcm.update(.3f, true),
              "Custom WAV ignored source format or failed to loop");
    }
    {
        const auto missing = outputs.front() + " (disconnected)";
        set_audio_output(missing);
        SoundPlayback adp(folder.require(songs[2].key), songs[2].group);
        check(adp.rate() == 44100 && adp.channels() == 2, "Custom ADP lost default rate");
        check(adp.output_warning().contains(missing) && adp.output_warning().contains("system default") &&
              adp.update(.3f, false) && audio_output() == missing,
              "Missing device lost the preference, skipped the warning or blocked music playback");
    }
    {
        set_audio_output({});
        SoundPlayback pcm(folder.require(songs[0].key), songs[0].group);
        check(pcm.output_warning().empty() && pcm.update(.3f, false), "Cannot return to system playback");
    }
    fs::remove(root / "z.adP");
    fs::create_symlink(root / "nested/outside.adp", root / "z.adP");
    reject([&] { folder.require(songs[2].key); }, "replaced");
}

void library(const Fixture& fixture) {
    fixture.write("data/Music/first.adp", song);
    fixture.write("data/Music/last.adp", song);
    fixture.write("data/Music/Menu.ADP", song);
    const auto music = "data/Music/music_config.txt";
    fixture.write(music, R"(
        Music { filename = "DATA\music\last.ADP"; track = "Last"; author = "Two";
                tracks = 0; halfpipe = 1; rate = 22050; volume = 0.3; };
        Music { filename = "data/music/absent.adp"; };
        Music { filename = "data/music/first.adp"; tracks = 1; halfpipe = 0; };
    )");
    fixture.write("data/Main_Menu/Sounds/Focus.au", "");
    fixture.write("data/Main_Menu/Sounds/Sound_Config.txt", R"(
        focused_sound = "Data/Main_Menu/Sounds/Focus.au"; focused_volume = 0.5;
    )");
    fixture.write("data/snd/announcer/Clip.au", "");
    fixture.write("data/snd/announcer/lines.txt", R"(
        // stock speech uses alternatives and literal clips, not assignments
        first { 2 OTHER "CLIP.au" }; };
        second { "Clip.au" }; // none { "clip.au" };
        alias { first };
    )");
    fixture.write("data/snd/akiko/test.au", "");
    fixture.write("data/snd/BOARD_SOUNDS/ice.au", "");
    const Installation game(fixture.root);
    const auto entries = sound_catalog(game);
    const auto playlist = music_playlist(game, PlaylistUse::race);
    check(playlist.size() == 3 && playlist[0].key == "data/music/last.adp" &&
          playlist[1].key.empty() && playlist[1].halfpipe && playlist[1].tracks &&
          playlist[2].key == "data/music/first.adp" && playlist[2].volume == .065f,
          "Race shuffle lost a missing slot or the default volume");
    const auto find = [&](std::string_view key) -> const SoundEntry& {
        const auto it = std::ranges::find(entries, key, &SoundEntry::key);
        if (it == entries.end()) throw std::runtime_error("Missing sound: " + std::string(key));
        return *it;
    };
    check(entries.size() == 7 && entries[0].key == "data/music/last.adp" &&
          entries[1].key == "data/music/first.adp", "playlist included missing songs or lost source order");
    const auto& last = entries.front();
    check(last.group == SoundGroup::music && last.label == "Last — Two" && last.volume == 0.3f &&
          last.halfpipe && !last.tracks && entries[1].tracks && !entries[1].halfpipe,
          "wrong playlist membership, label or gain");
    const auto& menu = find("data/music/menu.adp");
    check(!menu.halfpipe && !menu.tracks, "unlisted menu music added to races");
    const auto& focus = find("data/main_menu/sounds/focus.au");
    check(focus.label == "focused" && focus.volume == 0.5f, "missing menu action");
    const auto& clip = find("data/snd/announcer/clip.au");
    check(clip.group == SoundGroup::voices && clip.label == "first, second", "incorrect literal speech labels");
    check(find("data/snd/akiko/test.au").group == SoundGroup::voices &&
          find("data/snd/board_sounds/ice.au").group == SoundGroup::effects, "wrong volume group");

    MusicTrack track(game.require(last.key), last.music_rate);
    const std::array expected{-89, 99, -71, 95};
    check(track.rate == 22050 && std::ranges::equal(track.next(), expected) && track.next().empty(),
          "configured rate or final ADP frame");
    track.rewind();
    check(std::ranges::equal(track.next(), expected), "ADP loop lost its initial predictor");
    fixture.write(music, R"(
        Music { filename = "data/music/first.adp"; tracks = 0; };
        Music { };
        Music { filename = "data/music/menu.adp"; is_16_bit = 0; };
        Music { filename = "data/music/absent.adp"; };
        Music { filename = "data/music/last.adp"; halfpipe = 0; };
        Music { filename = "data/music/first.adp"; halfpipe = 0; rate = 16000; };
    )");
    const auto race = music_playlist(game, PlaylistUse::race);
    const auto browser = music_playlist(game, PlaylistUse::browser);
    check(race.size() == 6 && race[1].key.empty() && race[3].key.empty() &&
          race[2].key == "data/music/menu.adp" && race[2].music_rate == 44100 &&
          browser.size() == 4 && browser[1].key == race[2].key && browser[1].volume == .065f &&
          browser[1].music_rate == 44100 && browser[3].music_rate == 16000,
          "Configured menu song, missing slots, repeated file or stream defaults lost");
    const RideMusicOrder pipe(race, true, 1), slope(race, false, 1);
    check(std::ranges::equal(pipe.pipes, std::array{&race[1], &race[3], &race[0], &race[2]}) &&
          std::ranges::equal(pipe.tracks, std::array{&race[5], &race[1], &race[2], &race[3], &race[4]}) &&
          slope.tracks == pipe.tracks, "Ride shuffle changed membership, draw order or stable removal");

    RideMusicCounters next;
    check(ride_music_enabled(game), "Missing game sound configuration disabled ride music");
    const auto config = "data/Sound_Config.txt";
    fixture.write(config, "enable_sound_system = 1; enable_music = 0;");
    const Installation configured(fixture.root);
    const bool enabled = ride_music_enabled(configured);
    check(!enabled && !select_ride_song(pipe.pipes, next.halfpipe, 1, enabled) &&
          !select_ride_song(pipe.tracks, next.tracks, 1, enabled) && next.halfpipe == 1 && next.tracks == 1,
          "Disabled music started a song or froze the independent playlist positions");
    fixture.write(config, "enable_sound_system = 0; mix_rate = 11025;");
    check(ride_music_enabled(configured), "Mixer options replaced the omitted music switch");
    // UINT32_MAX % 5 is zero, not the last slot of the slope list.
    check(select_ride_song(slope.tracks, next.tracks, -1, true) == &race[5] && next.tracks == 0 &&
          select_ride_song(slope.tracks, next.tracks, -1, true) == &race[4] &&
          select_ride_song(slope.tracks, next.tracks, 1, true) == &race[5] && next.tracks == 0,
          "Previous song wrapped by playlist length instead of the unsigned cursor");
    check(!select_ride_song(slope.pipes, next.halfpipe, -1, true) && next.halfpipe == 1 &&
          select_ride_song(pipe.pipes, next.halfpipe, 1, true) == &race[3] && next.halfpipe == 2,
          "An empty playlist moved the cursor or an unresolved slot was skipped");
    fixture.write(config, "enable_music = 2;");
    reject([&] { ride_music_enabled(configured); }, "Invalid music flag");

    fixture.write(music, R"(Music { filename = ""; };)");
    reject([&] { music_playlist(game, PlaylistUse::race); }, "Invalid game path");
    fixture.write(music, R"(Music { is_16_bit = 2; };)");
    reject([&] { music_playlist(game, PlaylistUse::race); }, "Invalid music flag");
    fixture.write(music, R"(Music { filename = "data/music/absent.adp"; rate = 0; };)");
    reject([&] { sound_catalog(game); }, "sample rate");
    fixture.write(music, R"(Music { filename = "../outside.adp"; };)");
    reject([&] { sound_catalog(game); }, "Unsafe game path");
    fixture.write(music, R"(Music { filename = "data/music/first.adp"; rate = 0; };)");
    reject([&] { sound_catalog(game); }, "sample rate");
}
} // namespace

int main() {
    try {
        check(setenv("SDL_AUDIO_DRIVER", "dummy", 1) == 0, "Cannot select silent test device");
        pcm();
        library(Fixture{});
        custom_music(Fixture{});
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
