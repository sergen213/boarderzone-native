#include "live_audio.hpp"
#include "network_field.hpp"
#include "path_report.hpp"
#include "pose.hpp"
#include "race_field.hpp"
#include "replay_transform.hpp"
#include "review_actor.hpp"
#include "ride_objects.hpp"
#include "ride_surface.hpp"

#include <iostream>
#include <stdexcept>

namespace boarder {
CapturedMaterialMix::CapturedMaterialMix(std::size_t riders) : riders_(riders) {
    order_.reserve(riders);
}

void CapturedMaterialMix::queue(std::size_t slot, const RideAudioUpdate& board) {
    auto& rider = riders_[slot];
    rider.board = board;
    rider.queued = true;
    order_.push_back(slot);
}

CapturedMaterialMix::Result CapturedMaterialMix::play(DownhillSound& sound, std::span<RideSoundCapture::Cue> cues,
                                                     float voices_gain) {
    Result result{};
    if (order_.empty()) return result;

    // The canonical observer emits this tick's lines before any movement
    // cues. Keep later or separately selected lines in the normal capture.
    for (auto& cue : cues) {
        if (cue.kind != RideSoundCapture::Kind::material_speech) break;
        auto& rider = riders_[cue.slot];
        if (rider.queued && !rider.line) rider.line = &cue;
    }

    // G 100a15f0: each selected rider submits the board effect and then
    // its line (100a1ace/100a1b8e), before visiting the next rider.
    for (const auto slot : order_) {
        const auto& rider = riders_[slot];
        result.effects += sound.update(rider.board, slot);
        if (auto* line = rider.line) {
            if (sound.material_voice(line->event, voices_gain, slot, line->material_speaker_velocity)) {
                ++result.lines;
                result.last_line = line->event.file;
            }
            line->event.file = {};
        }
    }
    clear();
    return result;
}

void CapturedMaterialMix::clear() {
    for (const auto slot : order_) {
        riders_[slot].line = nullptr;
        riders_[slot].queued = false;
    }
    order_.clear();
}

std::vector<LiveAudio::Actor> LiveAudio::grid(LiveRide& local, const RaceField* field, const NetworkField* network,
                                              std::size_t timed) {
    const unsigned count = field ? field->size() : network ? network->size() : 1 + static_cast<unsigned>(timed);
    const unsigned home = field ? field->human_lane() : network ? network->lobby().local_lane : 0;
    std::vector<Actor> actors;
    actors.reserve(count);
    actors.push_back({&local, home, std::nullopt});
    for (unsigned lane = 0; lane < count; ++lane) {
        if (lane == home || (field && !field->active(lane))) continue;
        auto* ride = field ? &field->rider(lane) : network ? &network->rider(lane) : nullptr;
        actors.push_back({ride, lane, std::nullopt});
    }
    return actors;
}

LiveAudio::LiveAudio(const Installation& game, std::string_view config, LiveRide& local,
                     std::string_view character, const RaceField* field, const NetworkField* network,
                     float effects_gain, float voices_gain, bool spatial_audio,
                     DownhillSound::Milliseconds milliseconds, std::span<const TimedSoundSource> ghosts)
    : field_(field), network_(network), bank_(game, config),
      ghosts_(spatial_audio && !field && !network ? ghosts : std::span<const TimedSoundSource>{}),
      actors_(grid(local, spatial_audio ? field : nullptr, spatial_audio ? network : nullptr, ghosts_.size())),
      residents_(spatial_audio ? actors_.size() : 0),
      voices_level_(voices_gain),
      inverse_terrain_extent_(1.f / (local.terrain().columns * local.terrain().spacing),
                              1.f / (local.terrain().rows * local.terrain().spacing)),
      shared_start_(!network && local.started()),
      sound(game, milliseconds, bank_.tuning.attenuation_floor, actors_.size()),
      effects_level(effects_gain), spatial(spatial_audio) {
    sound.set_effects_gain(effects_level);
    // G 10092901, 10092bdc and 10092d1b supply the same sound file to
    // local, network and AI constructors. A simulated speaker already
    // owns its seed and cooldowns (including any preseek updates).
    const bool local_simulated_voice = local.uses_simulated_voice();
    if (!field_ && voices_level_ > 0) {
        const auto enable_voice = [&](Actor& actor, std::string_view player, bool remote) {
            try {
                actor.ride->enable_rider_voice(game, player, remote);
            } catch (const std::runtime_error& error) {
                std::cerr << "Rider voice unavailable in lane " << actor.lane << ": " << error.what() << '\n';
            }
        };
        // grid always puts the local rider first. Only a spatial network
        // mix has remote speakers to bind to lobby seats.
        if (!local_simulated_voice) enable_voice(actors_.front(), character, false);
        if (network && spatial) {
            const auto& seats = network->lobby().seats;
            for (std::size_t i = 1; i < actors_.size(); ++i)
                enable_voice(actors_[i], seats[actors_[i].lane].rider.player, true);
        }
    }
    if (spatial) previous_selection_.reserve(actors_.size());
    const bool captured_material = field_ || local_simulated_voice;
    if (captured_material && voices_level_ > 0) material_mix_.emplace(actors_.size());
    reset_actors();
    const std::size_t entrants = field ? field->size() : network ? network->size() : 1;
    const std::size_t audible = network ? 1 : actors_.size() - ghosts_.size();
    // Each audible rider can request every authored gate, control/impact/
    // finish cues, one contact line per other racer, and a captured
    // material line. In a flat offline mix, AI still share the start cue.
    const std::size_t silent_starters = field ? entrants - audible : 0;
    capture_.cues.reserve(audible * (local.gates().size() + entrants + (captured_material ? 3 : 2)) + silent_starters);
    bind_capture(&capture_);
}

LiveAudio::~LiveAudio() { bind_capture(nullptr); }

void LiveAudio::bind_capture(RideSoundCapture* capture) {
    actors_.front().ride->capture_sound(capture, 0);
    // G 100849e0 sweeps gates for live riders. Network opponents only
    // present their received pose (10082ce0), not lockstep movement cues.
    if (!field_) return;
    std::size_t slot = 1;
    for (std::size_t lane = 0; lane < field_->size(); ++lane) {
        if (lane == field_->human_lane() || !field_->active(lane)) continue;
        field_->rider(lane).capture_sound(capture, spatial ? std::optional{slot++} : std::nullopt);
    }
}

void LiveAudio::reset_actors() {
    // G 10109d68..db4: the shared observer cadence survives restarts.
    dispatches = effects = wind_ticks = gate_beeps = collisions = rider_lines = rival_dispatches = 0;
    last_collision = last_voice = {};
    if (material_mix_) material_mix_->clear();
    pending_dispatch_.reset();
    capture_.enabled = false;
    capture_.cues.clear();
    const auto* indices = field_ ? &field_->draw().sound_indices : nullptr;
    if (indices && *indices == SoundIndexPhases{}) indices = nullptr;
    for (auto& actor : actors_) {
        actor.material.emplace(bank_);
        actor.selection = Selection::outside;
        // The mixer already staggered by lane in legacy races and still
        // does for network seats. New fields share the recorded phases.
        actor.index_phase = indices ? (*indices)[actor.lane] : (actor.lane & 3);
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

void LiveAudio::set_sound_phase(unsigned phase) {
    clock_ = RideAudioClock(phase);
}

void LiveAudio::reset(std::span<const TimedSoundSource> ghosts) {
    if (spatial && !field_ && !network_) {
        ghosts_ = ghosts;
        if (actors_.size() != 1 + ghosts.size()) {
            actors_ = grid(*actors_.front().ride, nullptr, nullptr, ghosts.size());
            residents_ = SoundResidents(actors_.size());
            previous_selection_.reserve(actors_.size());
            if (material_mix_) material_mix_.emplace(actors_.size());
        }
    }
    sound.restart_round(actors_.size());
    shared_start_ = false;
    reset_actors();
}

void LiveAudio::review_listener(const LiveCamera& camera, const ReviewFrame& local) {
    // G 10013ace reads the target's current segment at 100 Hz. A fixed
    // course shot instead publishes zero listener velocity.
    if (spatial)
        sound.update_listener({camera.pose.eye, camera.pose.forward, local.origin, local.velocity, !camera.shot}, false);
}

void LiveAudio::begin_review(const LiveCamera& camera, std::span<const ReviewFrame* const> frames) {
    // G 100877a4 makes new material sources for the clones. Wind and any
    // already-playing course cues still belong to the same scene.
    for (std::size_t slot = 0; slot < actors_.size(); ++slot) sound.deactivate_rider(slot);
    reset_actors();
    review_listener(camera, *frames.front());
}

namespace {
glm::vec3 timed_origin(const TimedSoundSource& ghost) {
    const auto& pair = ghost.pair;
    return ghost_geometry_position(ghost.path.points, pair, float(double(pair.current) + pair.fraction));
}
} // namespace

RideAudioInput LiveAudio::recorded_input(const Actor& actor, const ReviewFrame* frame) const {
    // Review frames cover real racers only. Timed playback publishes its own
    // segment both during the race and when the local rider becomes a clone.
    const auto source = frame ? TimedSoundSource{frame->path, actor.ride->sampler(), frame->pair, frame->rig}
                              : ghosts_[actor.lane - 1];
    const auto& [path, sampler, pair, rig] = source;
    const auto origin = frame ? frame->origin : timed_origin(source);
    const auto& map = (actor.ride ? actor.ride : actors_.front().ride)->material_map();
    const auto tile = map.sample(material_index(origin.x, inverse_terrain_extent_.x, map.columns()),
                                 material_index(origin.z, inverse_terrain_extent_.y, map.rows()));
    // G 1009f140/1009f1b0: signed segment weight for cant, current byte
    // for contact. A held segment still has its forward 100 Hz velocity.
    const double weight = pair.fraction;
    const auto& angles = path.cant_angles;
    const float cant = frame ? frame->cant : float(angles[pair.current] * (1. - weight) + angles[pair.next] * weight);
    const bool airborne = frame ? frame->airborne : path.no_contact[pair.current] != 0;
    const auto velocity = frame ? frame->velocity : replay_velocity(path.points, pair.current);
    RideAudioInput input{tile, origin, velocity, cant, airborne, {}};
    if (actor.material->entering_contact(airborne)) {
        // G 100a1a78 calls the ghost's cached board axis, not its
        // interpolated Geometry basis or the render-only model.
        const auto board = sampler.published_board(path, rig);
        input.board_axis.emplace(board.rotation[2], board.rotation[5], board.rotation[8]);
    }
    return input;
}

const RemoteRider* LiveAudio::ready_remote(const Actor& actor) const {
    const auto& remote = network_->snapshot(actor.lane);
    return !network_->disconnected(actor.lane) && remote.ready() ? &remote : nullptr;
}

void LiveAudio::speak(std::size_t slot, const RideSoundEvent& line) {
    if (voices_level_ > 0 && sound.rider_voice(line, voices_level_, slot)) {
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
    auto& local = *actors_.front().ride;
    const auto eye = camera.pose.eye;
    if (sound.has_wind()) {
        wind = sound.update_wind(eye, ride_surface_height(local.terrain(), eye.x, eye.z),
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
        // G 10004be0 / 1007a090: the observer and the live field still
        // dispatch every racer during the finish wait, until review.
        if (actor.ride && ((slot && runout && !field_) || (disconnected & (1u << actor.lane)))) return;
        const bool remote_slot = network_ && slot;
        const auto* remote = remote_slot ? ready_remote(actor) : nullptr;
        if (remote_slot && !remote) return;

        actor.selection = Selection::selected;
        auto* ride = actor.ride;
        const auto input = !ride ? recorded_input(actor, nullptr)
                         : !review.empty() ? recorded_input(actor, review[slot])
                         : remote ? ride->remote_audio_input(*remote, actors_.front().lane) : ride->audio_input();
        if (spatial && (slot || !review.empty())) sound.position_rider(slot, input.position, input.velocity);
        if (slot) ++rival_dispatches;
        const auto voices = actor.material->update(input, &(ride ? *ride : local).terrain());
        if (material_mix_ && review.empty()) {
            material_mix_->queue(slot, voices);
            return;
        }
        if (!ride || field_ || ride->uses_simulated_voice() || !review.empty()) {
            // Review clones have no speaker (G 100a3b60).
            effects += sound.update(voices, slot);
            return;
        }
        const auto line = ride->material_voice(voices);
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
    if (material_mix_ && review.empty()) pending_dispatch_ = candidates;
    else finish_dispatch(candidates);
}

void LiveAudio::finish_dispatch(std::span<const std::size_t> candidates) {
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
    if (refresh_due(actors_[slot].index_phase)) residents_.refresh(slot, position);
}

void LiveAudio::refresh_ghosts() {
    for (std::size_t slot = ghosts_.size(); slot > 0; --slot)
        if (refresh_due(actors_[slot].index_phase)) residents_.refresh(slot, timed_origin(ghosts_[slot - 1]));
}

void LiveAudio::step_review(const LiveCamera& camera, std::span<const ReviewFrame* const> frames) {
    if (!spatial) return;
    refresh_ghosts();
    for (std::size_t slot = actors_.size() - ghosts_.size(); slot-- > 0;)
        refresh_index(slot, frames[slot]->origin);
    // The host publishes the new listener after the actor and camera update,
    // for sources visited on the next observer dispatch.
    review_listener(camera, *frames.front());
}

void LiveAudio::step(bool runout) {
    using Kind = RideSoundCapture::Kind;
    auto& local = *actors_.front().ride;
    if (capture_.enabled) {
        capture_.enabled = false;
        if (material_mix_) {
            const auto material = material_mix_->play(sound, capture_.cues, voices_level_);
            effects += material.effects;
            rider_lines += material.lines;
            if (material.lines) last_voice = material.last_line;
            if (pending_dispatch_) {
                finish_dispatch(*pending_dispatch_);
                pending_dispatch_.reset();
            }
        }
        // Canonical material requests precede control, scene hits and
        // gate/finish callbacks. Rider contacts append in actual pair order.
        for (const auto& [kind, slot, event, material_speaker_velocity] : capture_.cues) {
            switch (kind) {
            case Kind::material_speech:
                if (voices_level_ > 0 && !event.file.empty() &&
                    sound.material_voice(event, voices_level_, slot, material_speaker_velocity)) {
                    last_voice = event.file;
                    ++rider_lines;
                }
                break;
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
    // The field keeps moving after the local finish, including on the
    // crossing update itself. Only replay replaces its live sound sources.
    if (network_ ? network_->finished() : !field_ && local.frame().terminal() && !runout) {
        sound.stop_board();
        return;
    }

    if (!spatial) return;
    // G 10093fe0 prepends the rival groups ahead of the local rider.
    // Refresh in that movement order, not in the observer's query order.
    refresh_ghosts();
    for (std::size_t slot = actors_.size() - ghosts_.size(); slot-- > 0;) {
        auto& actor = actors_[slot];
        const bool remote_slot = network_ && slot;
        if (slot && ((runout && !field_) || (remote_slot && network_->disconnected(actor.lane)))) {
            residents_.remove(slot);
            deselect(slot);
            continue;
        }
        const auto* remote = remote_slot ? ready_remote(actor) : nullptr;
        if (remote_slot && !remote) {
            deselect(slot);
            continue;
        }

        refresh_index(slot, remote ? remote->body().position : actor.ride->frame().position);
    }
}
} // namespace boarder
