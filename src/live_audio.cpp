#include "live_audio.hpp"
#include "network_field.hpp"
#include "race_field.hpp"
#include "ride_surface.hpp"
#include "sound_bounds.hpp"

#include <iostream>
#include <stdexcept>

namespace boarder {
std::vector<LiveAudio::Actor> LiveAudio::grid(LiveRide& local, const RaceField* field, const NetworkField* network) {
    const unsigned count = field ? field->size() : network ? network->size() : 1;
    const unsigned home = field ? field->human_lane() : network ? network->lobby().local_lane : 0;
    std::vector<Actor> actors;
    actors.reserve(count);
    actors.push_back({local, home, std::nullopt});
    for (unsigned lane = 0; lane < count; ++lane) {
        if (lane == home || (field && !field->active(lane))) continue;
        actors.push_back({field ? field->rider(lane) : network->rider(lane), lane, std::nullopt});
    }
    return actors;
}

LiveAudio::LiveAudio(const Installation& game, std::string_view config, LiveRide& local,
                     std::string_view character, const RaceField* field, const NetworkField* network,
                     float effects_gain, float voices_gain, bool spatial_audio)
    : network_(network), bank_(game, config),
      actors_(grid(local, spatial_audio ? field : nullptr, spatial_audio ? network : nullptr)),
      voices_level_(voices_gain), sound(game, nullptr, bank_.tuning.attenuation_floor, actors_.size()),
      effects_level(effects_gain), spatial(spatial_audio) {
    sound.set_effects_gain(effects_level);
    // G 10092901, 10092bdc and 10092d1b supply the same sound file to
    // local, network and AI constructors. Each attaches its own speech.
    if (voices_level_ > 0) {
        for (auto& actor : actors_) {
            try {
                if (&actor.ride == &local) local.enable_rider_voice(game, character);
                else if (field) actor.ride.enable_rider_voice(game, career_character(field->player(actor.lane)));
                else actor.ride.enable_rider_voice(game, network->lobby().seats[actor.lane].rider.player, true);
            } catch (const std::runtime_error& error) {
                std::cerr << "Rider voice unavailable in lane " << actor.lane << ": " << error.what() << '\n';
            }
        }
    }
    reset_actors();
}

void LiveAudio::reset_actors() {
    for (auto& actor : actors_) {
        actor.material.emplace(bank_);
        actor.selected = false;
        actor.indexed_position = {};
        // G 100a0ec2 staggers refreshes using two allocation address bits.
        // Use stable lanes in native play, never process addresses.
        actor.refresh_phase = actor.lane & 3;
    }
}

void LiveAudio::reset() {
    sound.reset();
    reset_actors();
    // G 10109d68..db4: the shared observer cadence survives restarts.
    dispatches = effects = wind_ticks = gate_beeps = collisions = rider_lines = rival_dispatches = 0;
    last_collision = last_voice = {};
    wind = {};
}

void LiveAudio::speak(std::size_t slot, const RideSoundEvent& line) {
    if (sound.rider_voice(line, voices_level_, slot)) {
        last_voice = line.file;
        ++rider_lines;
    }
}

void LiveAudio::deselect(std::size_t slot) {
    auto& actor = actors_[slot];
    if (!actor.selected) return;
    sound.deactivate_rider(slot);
    actor.material->deactivate();
    actor.selected = false;
}

void LiveAudio::step(const LiveCamera& camera, bool runout) {
    auto& local = actors_.front().ride;
    const auto eye = camera.pose.eye;
    if (sound.has_wind()) {
        wind = sound.update_wind(eye, float(ride_surface_height(local.terrain(), eye.x, eye.z)),
                                 camera.shot == CourseShot::Spectator);
        ++wind_ticks;
    }
    const bool dispatch = clock_.advance(true);
    if (spatial)
        sound.update_listener({eye, camera.pose.forward, local.frame().display_position(),
                               local.published_velocity(), !camera.shot}, dispatch);
    if (!runout) gate_beeps += sound.update_race(local.frame(), local.gate_ticks(), local.gates());
    if (local.frame().terminal() && !runout) {
        sound.stop_board();
        if (actors_.front().selected) speak(0, local.rider_voice());
        return;
    }
    if (dispatch) ++dispatches;
    // AI moves in reverse insertion order, then the human. Do not replay
    // the projected CPU finish grace period during the human's runout.
    for (std::size_t slot = actors_.size(); slot-- > 0;) {
        auto& actor = actors_[slot];
        auto& ride = actor.ride;
        const auto* remote = network_ && slot ? &network_->snapshot(actor.lane) : nullptr;
        if ((slot && runout) || (remote && (network_->disconnected(actor.lane) || !remote->ready() ||
                                            ride.frame().tick != network_->tick()))) {
            deselect(slot);
            continue;
        }
        // G 100a1570 refreshes the sound box every fifth call. The
        // emitter itself uses the current display pose, not this box.
        if (actor.refresh_phase == 0)
            actor.indexed_position = remote ? remote->body().position : ride.frame().position;
        if (++actor.refresh_phase == 5) actor.refresh_phase = 0;
        if (!remote) {
            const auto hit = ride.collision_sound();
            if (!hit.file.empty() && sound.collision(hit)) {
                last_collision = hit.file;
                ++collisions;
            }
            if (actor.selected) speak(slot, ride.rider_voice());
        }
        if (!dispatch) continue;
        if (spatial && !rider_in_sound_range(eye, actor.indexed_position)) {
            deselect(slot);
            continue;
        }
        actor.selected = true;
        const auto input = remote ? ride.remote_audio_input(*remote, actors_.front().lane) : ride.audio_input();
        if (slot) {
            sound.position_rider(slot, input.position, input.velocity);
            ++rival_dispatches;
        }
        const auto voices = actor.material->update(input, &ride.terrain());
        speak(slot, ride.material_voice(voices));
        effects += sound.update(voices, slot);
    }
}
} // namespace boarder
