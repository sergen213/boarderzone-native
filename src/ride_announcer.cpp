#include "ride_announcer.hpp"
#include <cmath>
#include <iostream>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <utility>

namespace boarder {
RideAnnouncer::RideAnnouncer(const Installation& game, std::string_view phrases, std::string_view samples,
                             std::string_view player_config, std::string_view discipline, float volume,
                             std::uint32_t& random_state)
    : game_(game), rules_(game, phrases, samples), discipline_(discipline),
      // G US 1010c9d7 / EU 1010c937 supplies .8f; both HMG_Sound builds
      // multiply by the sample master and truncate to 1/64 (10001aa8..10001abe).
      gain_(static_cast<float>(std::trunc(double(.8f) * volume * 64) / 64)), random_state_(random_state) {
    // In both editions, 10093c40 takes the config file's parent directory
    // and 10092a92 binds that token, not the player's display name.
    std::string character;
    if (const auto leaf = player_config.rfind('/'); leaf != player_config.npos) {
        const auto parent = player_config.substr(0, leaf);
        const auto slash = parent.rfind('/');
        character = parent.substr(slash == parent.npos ? 0 : slash + 1);
    }
    rules_.bind("CHARACTER_NAME", {&character, 1});
    rules_.bind("EVENT_NAME", {&discipline_, 1});
}

void RideAnnouncer::queue(std::string_view rule, unsigned tick) {
    try {
        // G US 1010c87c / EU 1010c7dc and the rider variants at 100a3900 share a draw stream.
        auto clips = rules_.expand(rule, random_state_);
        if (pending_.size() + clips.size() > 512) throw std::runtime_error("Speech queue full");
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
    if (opening == Introduction::event_and_rider) queue("welcome_to", 0);
    queue("next_up", 0);
}

void RideAnnouncer::stop() {
    if (current_ || !pending_.empty()) ++interruptions_;
    current_.reset();
    pending_.clear();
}

void RideAnnouncer::submit(std::span<const TrickSpeech> requests, unsigned tick) {
    for (const auto& request : requests) {
        if (request.idle_only) {
            // G 1010ca20..1010ca44 checks the queue first, then Still_Playing.
            // The last word can finish between frame updates and this request.
            if (!pending_.empty()) continue;
            if (current_ && !paused_) update();
            if (current_) continue;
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
        if (current_ && current_->update(gain_, false)) return;
        current_.reset();
        if (pending_.empty()) return;
        auto key = std::move(pending_.front());
        pending_.pop_front();
        current_.emplace(game_.require(key), SoundGroup::voices);
        current_->update(gain_, false);
        last_clip_ = std::move(key);
        ++starts_;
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
            {"last_clip", last_clip_}, {"queued", pending_.size()}, {"playing", bool(current_) && !paused_}};
}
} // namespace boarder
