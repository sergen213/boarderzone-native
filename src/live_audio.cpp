#include "live_audio.hpp"
#include "network_field.hpp"
#include "path_report.hpp"
#include "pose.hpp"
#include "race_field.hpp"
#include "review_actor.hpp"
#include "ride_objects.hpp"
#include "ride_surface.hpp"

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
                     float effects_gain, float voices_gain, bool spatial_audio,
                     DownhillSound::Milliseconds milliseconds)
    : field_(field), network_(network), bank_(game, config),
      actors_(grid(local, spatial_audio ? field : nullptr, spatial_audio ? network : nullptr)),
      residents_(spatial_audio ? actors_.size() : 0),
      voices_level_(voices_gain),
      inverse_terrain_extent_(1.f / (local.terrain().columns * local.terrain().spacing),
                              1.f / (local.terrain().rows * local.terrain().spacing)),
      sound(game, milliseconds, bank_.tuning.attenuation_floor, actors_.size()),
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
    if (spatial) previous_selection_.reserve(actors_.size());
    reset_actors();
    const std::size_t entrants = field ? field->size() : network ? network->size() : 1;
    const std::size_t audible = network ? 1 : actors_.size();
    // Each audible rider can request every authored gate, control/impact/
    // finish cues, and one contact line per other racer. The others report
    // only an actual start crossing. Reserve once, outside the simulation.
    capture_.cues.reserve(audible * (local.gates().size() + entrants + 2) + entrants - audible);
    bind_capture(&capture_);
}

LiveAudio::~LiveAudio() { bind_capture(nullptr); }

void LiveAudio::bind_capture(RideSoundCapture* capture) {
    actors_.front().ride.capture_sound(capture, 0);
    if (field_) {
        std::size_t slot = 1;
        for (std::size_t lane = 0; lane < field_->size(); ++lane) {
            if (lane == field_->human_lane() || !field_->active(lane)) continue;
            field_->rider(lane).capture_sound(capture, spatial ? std::optional{slot++} : std::nullopt);
        }
    } else if (network_) {
        for (unsigned lane = 0; lane < network_->size(); ++lane) {
            if (lane != network_->lobby().local_lane)
                network_->rider(lane).capture_sound(capture, std::nullopt);
        }
    }
}

void LiveAudio::reset_actors() {
    // G 10109d68..db4: the shared observer cadence survives restarts.
    dispatches = effects = wind_ticks = gate_beeps = collisions = rider_lines = rival_dispatches = 0;
    last_collision = last_voice = {};
    for (auto& actor : actors_) {
        actor.material.emplace(bank_);
        actor.selection = Selection::outside;
        // G 100a0ec2 staggers refreshes using two allocation address bits.
        // Use stable lanes in native play, never process addresses.
        actor.index_phase = actor.lane & 3;
    }
    if (!spatial) return;

    previous_selection_.clear();
    residents_.clear();
    // G 100a0f0f registers each rider at the origin as the roster is built
    // (downhill 1007a0c0). Keep the roster order even if the HUD rider is
    // not listed first. Its mixer slot is still zero.
    const auto local_lane = actors_.front().lane;
    std::size_t slot = 1;
    for (; slot < actors_.size() && actors_[slot].lane < local_lane; ++slot)
        residents_.refresh(slot, {});
    residents_.refresh(0, {});
    for (; slot < actors_.size(); ++slot)
        residents_.refresh(slot, {});
}

void LiveAudio::reset() {
    sound.restart_round();
    reset_actors();
}

void LiveAudio::review_listener(const LiveCamera& camera, const ReviewFrame& local) {
    // G 10013ace reads the target's current segment at 100 Hz. A fixed
    // course shot instead publishes zero listener velocity.
    if (spatial)
        sound.update_listener({camera.pose.eye, camera.pose.forward, local.origin, local.velocity, !camera.shot}, false);
}

void LiveAudio::begin_review(const LiveCamera& camera, std::span<const ReviewFrame* const> frames) {
    capture_.enabled = false;
    capture_.cues.clear();
    // G 100877a4 makes new material sources for the clones. Wind and any
    // already-playing course cues still belong to the same scene.
    for (std::size_t slot = 0; slot < actors_.size(); ++slot) sound.deactivate_rider(slot);
    reset_actors();
    review_listener(camera, *frames.front());
}

RideAudioInput LiveAudio::review_input(const Actor& actor, const ReviewFrame& frame) const {
    const auto& map = actor.ride.material_map();
    const auto tile = map.sample(material_index(frame.origin.x, inverse_terrain_extent_.x, map.columns()),
                                 material_index(frame.origin.z, inverse_terrain_extent_.y, map.rows()));
    RideAudioInput input{tile, frame.origin, frame.velocity, frame.cant, frame.airborne, {}};
    if (actor.material->entering_contact(frame.airborne)) {
        // G 100a1a78 calls the ghost's cached board axis, not its
        // interpolated Geometry basis or the render-only model.
        const auto board = actor.ride.sampler().published_board(frame.path, frame.rig);
        input.board_axis.emplace(board.rotation[2], board.rotation[5], board.rotation[8]);
    }
    return input;
}

const RemoteRider* LiveAudio::ready_remote(const Actor& actor) const {
    const auto& remote = network_->snapshot(actor.lane);
    return !network_->disconnected(actor.lane) && remote.ready() ? &remote : nullptr;
}

void LiveAudio::speak(std::size_t slot, const RideSoundEvent& line) {
    if (sound.rider_voice(line, voices_level_, slot)) {
        last_voice = line.file;
        ++rider_lines;
    }
}

void LiveAudio::deselect(std::size_t slot) {
    auto& actor = actors_[slot];
    if (actor.selection == Selection::outside) return;
    sound.deactivate_rider(slot);
    actor.material->deactivate();
    actor.selection = Selection::outside;
}

void LiveAudio::observe(const LiveCamera& camera, bool runout, unsigned disconnected) {
    capture_.cues.clear();
    capture_.enabled = true;
    observe_actors(camera, runout, disconnected, {});
}

void LiveAudio::observe_review(const LiveCamera& camera, std::span<const ReviewFrame* const> frames) {
    observe_actors(camera, false, 0, frames);
}

void LiveAudio::observe_actors(const LiveCamera& camera, bool runout, unsigned disconnected,
                               std::span<const ReviewFrame* const> review) {
    auto& local = actors_.front().ride;
    const auto eye = camera.pose.eye;
    if (sound.has_wind()) {
        wind = sound.update_wind(eye, float(ride_surface_height(local.terrain(), eye.x, eye.z)),
                                 camera.shot == CourseShot::Spectator);
        ++wind_ticks;
    }
    const bool dispatch = clock_.advance(true);
    // Review already published the listener after the previous camera
    // update. This scan reads it before any actor advances (G 10004bea).
    if (spatial && review.empty()) {
        const auto& frame = local.frame();
        const auto rider = frame.tick == 0 ? frame.position : frame.display_position();
        const auto velocity = local.published_velocity();
        sound.update_listener({eye, camera.pose.forward, rider, velocity, !camera.shot}, false);
        if (dispatch) sound.position_rider(0, rider, velocity);
    }
    if (!dispatch) return;

    ++dispatches;
    const auto update = [&](std::size_t slot) {
        auto& actor = actors_[slot];
        if ((slot && runout) || (disconnected & (1u << actor.lane))) return;
        const bool remote_slot = network_ && slot;
        const auto* remote = remote_slot ? ready_remote(actor) : nullptr;
        if (remote_slot && !remote) return;

        actor.selection = Selection::selected;
        auto& ride = actor.ride;
        const auto input = !review.empty() ? review_input(actor, *review[slot])
                         : remote ? ride.remote_audio_input(*remote, actors_.front().lane) : ride.audio_input();
        if (spatial && (slot || !review.empty())) sound.position_rider(slot, input.position, input.velocity);
        if (slot) ++rival_dispatches;
        const auto voices = actor.material->update(input, &ride.terrain());
        if (!review.empty()) {
            // The clone has material loops and edges, but its default
            // speaker is silent (G 100a3b60). No live events are consumed.
            effects += sound.update(voices, slot);
            return;
        }
        const auto line = ride.material_voice(voices);
        const auto playback = sound.update_material(voices, line, voices_level_, slot);
        effects += playback.effects;
        if (playback.line) {
            last_voice = line.file;
            ++rider_lines;
        }
    };
    if (!spatial) {
        update(0);
        return;
    }

    for (const auto slot : previous_selection_)
        if (actors_[slot].selection == Selection::selected) actors_[slot].selection = Selection::departing;
    // G 10004be0 queries the previous index around the published listener,
    // before running Player_Handler. Do not query a new camera pose yet.
    const auto candidates = residents_.select(sound.listener_eye());
    for (const auto slot : candidates) update(slot);

    // US 1010a109/1010a134, EU 1010a069/1010a094: selected updates take
    // their samples while departing sources still own their channels.
    sound.finish_spatial_dispatch();
    for (const auto slot : previous_selection_)
        if (actors_[slot].selection == Selection::departing) deselect(slot);

    previous_selection_.clear();
    for (const auto slot : candidates)
        if (actors_[slot].selection == Selection::selected) previous_selection_.push_back(slot);
}

void LiveAudio::refresh_index(std::size_t slot, glm::vec3 position) {
    auto& phase = actors_[slot].index_phase;
    // G 100a1570 reindexes only at phase zero, even in the same cells.
    if (phase == 0) residents_.refresh(slot, position);
    if (++phase == 5) phase = 0;
}

void LiveAudio::step_review(const LiveCamera& camera, std::span<const ReviewFrame* const> frames) {
    if (!spatial) return;
    for (std::size_t slot = actors_.size(); slot-- > 0;)
        refresh_index(slot, frames[slot]->origin);
    // The host publishes the new listener after the actor and camera update,
    // for sources visited on the next observer dispatch.
    review_listener(camera, *frames.front());
}

void LiveAudio::step(bool runout) {
    using Kind = RideSoundCapture::Kind;
    auto& local = actors_.front().ride;
    if (capture_.enabled) {
        capture_.enabled = false;
        // Control, scene hit, and gate/finish callbacks come from movement.
        // Rider contacts append later, in actual pair order, not lane order.
        for (const auto& [kind, slot, event] : capture_.cues) {
            switch (kind) {
            case Kind::speech:
                if (actors_[slot].selection == Selection::selected) speak(slot, event);
                break;
            case Kind::impact:
                if (sound.collision(event)) {
                    last_collision = event.file;
                    ++collisions;
                }
                break;
            case Kind::gate: {
                const auto& gate = local.gates()[event.source];
                if (gate.stage == 0) {
                    if (shared_start_) break;
                    shared_start_ = true;
                }
                gate_beeps += sound.gate(event.source, glm::vec3(gate.center));
                break;
            }
            }
        }
        capture_.cues.clear();
    }
    if (network_ && network_->disconnected(actors_.front().lane)) deselect(0);
    if (network_ ? network_->finished() : local.frame().terminal() && !runout) {
        sound.stop_board();
        return;
    }

    if (!spatial) return;
    // G 10093fe0 prepends the rival groups ahead of the local rider.
    // Refresh in that movement order, not in the observer's query order.
    for (std::size_t slot = actors_.size(); slot-- > 0;) {
        auto& actor = actors_[slot];
        const bool remote_slot = network_ && slot;
        if (slot && (runout || (remote_slot && network_->disconnected(actor.lane)))) {
            residents_.remove(slot);
            deselect(slot);
            continue;
        }
        const auto* remote = remote_slot ? ready_remote(actor) : nullptr;
        if (remote_slot && !remote) {
            deselect(slot);
            continue;
        }

        refresh_index(slot, remote ? remote->body().position : actor.ride.frame().position);
    }
}
} // namespace boarder
