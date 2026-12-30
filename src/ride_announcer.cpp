#include "ride_announcer.hpp"
#include "media_reader.hpp"
#include <cmath>
#include <iostream>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <utility>

namespace boarder {
std::string_view trick_discipline(bool big_air, std::string_view directory) {
    // G US 10141be3 tests inequality: Alpine is the quarter pipe.
    if (big_air) return "big_air";
    return directory.contains("/alpine/") ? "quarter_pipe" : "half_pipe";
}

RideAnnouncer::RideAnnouncer(const Installation& game, std::string_view phrases, std::string_view samples,
                             std::string_view player_config, std::string_view discipline, float volume,
                             std::uint32_t& random_state, Clock clock)
    : game_(game), rules_(game, phrases, samples), discipline_(discipline), random_state_(random_state), clock_(clock) {
    enable_playback(volume);
    // In both editions, 10093c40 takes the config file's parent directory
    // and 10092a92 binds that token, not the player's display name.
    std::string character;
    if (const auto leaf = player_config.rfind('/'); leaf != player_config.npos) {
        const auto parent = player_config.substr(0, leaf);
        const auto slash = parent.rfind('/');
        character = parent.substr(slash == parent.npos ? 0 : slash + 1);
    }
    rules_.bind("CHARACTER_NAME", {&character, 1});
}

void RideAnnouncer::enable_playback(float volume) {
    // G US 1010c9d7 / EU 1010c937 supplies .8f; both HMG_Sound builds
    // multiply by the sample master and truncate to 1/64 (10001aa8..10001abe).
    gain_ = static_cast<float>(std::trunc(double(.8f) * volume * 64) / 64);
    if (clock_ == Clock::simulation && !gain_) current_.reset();
}

bool RideAnnouncer::busy() const {
    return clock_ == Clock::simulation ? ticks_left_ != 0 : current_.has_value();
}

unsigned RideAnnouncer::duration_ticks(const std::string& key, const fs::path& file) {
    if (const auto found = durations_.find(key); found != durations_.end()) return found->second;
    const auto bytes = media::media_bytes(file);
    const auto sample = read_au(bytes);
    const std::uint64_t frames = sample.encoded.size() / sample.channels;
    // First 100 Hz boundary at or after the end of the last complete frame.
    const auto ticks = static_cast<unsigned>((frames * 100 + sample.rate - 1) / sample.rate);
    durations_.emplace(key, ticks);
    return ticks;
}

void RideAnnouncer::queue(std::string_view rule, unsigned tick) {
    try {
        // G US 1010c87c / EU 1010c7dc and the rider variants at 100a3900 share a draw stream.
        auto clips = rules_.expand(rule, random_state_);
        if (pending_.size() + clips.size() > AnnouncerRules::max_clips) throw std::runtime_error("Speech queue full");
        for (auto& key : clips) pending_.push_back(std::move(key));
        last_tick_ = tick;
        last_rule_ = rule;
    } catch (const std::runtime_error& error) {
        ++skipped_;
        std::cerr << "Cannot announce " << rule << ": " << error.what() << '\n';
    }
}

void RideAnnouncer::introduce(Introduction opening) {
    // Set_Game_Mode clears the speaker. Only modes 9 and 10 welcome the
    // venue before the rider; other changed modes jump straight to next_up
    // (US G 10141e85 / EU 10141de5).
    stop();
    if (opening == Introduction::event_and_rider) {
        // Only modes 10 and 9 replace EVENT_NAME (US 10141ad7/10141d66,
        // EU 10141a37/10141cc6). A rider-only start leaves its binding alone.
        rules_.bind("EVENT_NAME", {&discipline_, 1});
        queue("welcome_to", 0);
    }
    queue("next_up", 0);
}

void RideAnnouncer::stop() {
    if (busy() || !pending_.empty()) ++interruptions_;
    ticks_left_ = 0;
    current_.reset();
    pending_.clear();
}

void RideAnnouncer::submit(std::span<const TrickSpeech> requests, unsigned tick) {
    for (const auto& request : requests) {
        if (request.idle_only) {
            // G 1010ca20..1010ca44 checks the queue first, then Still_Playing.
            // The last word can finish between frame updates and this request.
            if (!pending_.empty()) continue;
            if (clock_ == Clock::device && current_ && !paused_) update();
            if (busy()) continue;
        }
        if (request.clear) stop();
        // Both editions bind TRICK_NAME at landing (100aad65). Interrupting
        // speech clears playback, not the authored or last bound trick.
        if (!request.trick.empty()) rules_.bind("TRICK_NAME", request.trick);
        if (!request.rule.empty()) queue(request.rule, tick);
    }
}

void RideAnnouncer::pause(bool paused) {
    if (paused_ == paused) return;
    paused_ = paused;
    if (!current_) return;
    try {
        current_->pause(paused);
    } catch (const std::runtime_error& error) {
        discard_failed_clip(error.what());
    }
}

void RideAnnouncer::update() {
    if (paused_) return;
    try {
        // G 1010c8d0 dequeues only after the previous sample has stopped.
        const bool simulated = clock_ == Clock::simulation;
        if (simulated) {
            if (ticks_left_ && --ticks_left_) {
                if (current_ && !current_->update(gain_, false)) current_.reset();
                return;
            }
        } else if (current_ && current_->update(gain_, false)) return;
        current_.reset();
        if (pending_.empty()) return;
        auto key = std::move(pending_.front());
        pending_.pop_front();
        const auto& file = game_.require(key);
        if (simulated) {
            ticks_left_ = duration_ticks(key, file);
            last_clip_ = std::move(key);
            ++starts_;
            if (!gain_) return;
        }
        current_.emplace(file, SoundGroup::voices);
        current_->update(gain_, false);
        if (!simulated) {
            last_clip_ = std::move(key);
            ++starts_;
        }
    } catch (const std::runtime_error& error) {
        discard_failed_clip(error.what());
    }
}

void RideAnnouncer::discard_failed_clip(const char* error) {
    current_.reset();
    ++skipped_;
    std::cerr << "Announcer clip unavailable: " << error << '\n';
}

nlohmann::json RideAnnouncer::report() const {
    return {{"discipline", discipline_}, {"gain", gain_}, {"clips_started", starts_}, {"skipped", skipped_},
            {"interruptions", interruptions_}, {"last_rule", last_rule_}, {"request_tick", last_tick_},
            {"last_clip", last_clip_}, {"queued", pending_.size()}, {"playing", busy() && !paused_}};
}
} // namespace boarder
