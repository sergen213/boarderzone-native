#include "ride_announcer.hpp"
#include <iostream>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <utility>

namespace boarder {
RideAnnouncer::RideAnnouncer(const Installation& game, std::string_view phrases, std::string_view samples,
                             std::string character, std::string_view discipline, float volume)
    : game_(game), rules_(game, phrases, samples), discipline_(discipline),
      gain_(.8f * volume) { // G 1010c9d7: 0.8 per clip, independent of board effects.
    rules_.bind("CHARACTER_NAME", {&character, 1});
    rules_.bind("EVENT_NAME", {&discipline_, 1});
}

void RideAnnouncer::queue(std::string_view rule, unsigned tick) {
    try {
        auto clips = rules_.expand(rule, seed_);
        if (pending_.size() + clips.size() > 512) throw std::runtime_error("Speech queue full");
        for (auto& key : clips) pending_.push_back(std::move(key));
        last_tick_ = tick;
        last_rule_ = rule;
    } catch (const std::runtime_error& error) {
        ++skipped_;
        std::cerr << "Cannot announce " << rule << ": " << error.what() << '\n';
    }
}

void RideAnnouncer::introduce() {
    // G 101419b8 clears speech before a mode change's two introductions
    // (10141aed / 10141d7c, then 10141e38).
    stop();
    queue("welcome_to", 0);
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
