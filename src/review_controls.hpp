#pragma once
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_keyboard.h>
#include <algorithm>
#include <cstdint>
#include <vector>

namespace boarder {
namespace detail {
struct ReviewTransitions {
    struct Edge {
        Uint64 time;
        bool down;
    };
    std::vector<Edge> edges;

    void enqueue(const SDL_KeyboardEvent& key) {
        // Preserve SDL order for a press and release with identical timestamps.
        const auto at = std::upper_bound(edges.begin(), edges.end(), key.timestamp,
                                        [](auto time, const Edge& edge) { return time < edge.time; });
        edges.insert(at, Edge{key.timestamp, key.down});
    }

    void drain(Uint64 deadline, auto observe) {
        auto next = edges.begin();
        for (; next != edges.end() && next->time <= deadline; ++next) observe(next->down);
        edges.erase(edges.begin(), next);
    }
};
} // namespace detail

// Track physical arrows through the ride, including the dispatch that opens results.
// Unlike review shortcuts, a tap entirely between polls has no effect.
class ReviewArrows {
public:
    struct Held {
        bool up = false, down = false;
    };

    void physical_key(const SDL_KeyboardEvent& key) {
        if (key.repeat) return;
        if (key.scancode == SDL_SCANCODE_UP) up_.enqueue(key);
        if (key.scancode == SDL_SCANCODE_DOWN) down_.enqueue(key);
    }

    Held poll(Uint64 deadline) {
        up_.drain(deadline, [&](bool down) { held_.up = down; });
        down_.drain(deadline, [&](bool down) { held_.down = down; });
        return held_;
    }

    void clear() {
        up_.edges.clear();
        down_.edges.clear();
        held_ = {};
    }

    void synchronize() {
        clear();
        const auto* keys = SDL_GetKeyboardState(nullptr);
        held_ = {keys[SDL_SCANCODE_UP], keys[SDL_SCANCODE_DOWN]};
    }

private:
    detail::ReviewTransitions up_, down_;
    Held held_;
};

// A review dispatch samples each action at most once. Queued shortcuts retain
// extra taps; original keyboard timing sees only levels at the actual poll.
class ReviewControls {
public:
    struct Commands {
        bool faster = false, slower = false, camera = false;
    };

    struct ViewSteps {
        bool nearer = false, farther = false;
    };

    struct PhysicalKeys {
        bool plus = false, minus = false, camera = false, ctrl = false;
        bool nearer = false, farther = false;

        void sample(const bool* keys, bool rider) {
            plus = keys[SDL_SCANCODE_KP_PLUS];
            minus = keys[SDL_SCANCODE_KP_MINUS];
            camera = keys[SDL_SCANCODE_C];
            ctrl = keys[SDL_SCANCODE_LCTRL] || keys[SDL_SCANCODE_RCTRL];
            if (rider) {
                nearer = keys[SDL_SCANCODE_F1];
                farther = keys[SDL_SCANCODE_F2];
            }
        }
    };

    // Set_Replay_Mode resets the camera and rates, not the physical
    // keyboard latches from the last live observer cycle.
    void use_physical_keyboard(PhysicalKeys previous) {
        physical_ = true;
        held_ = observed_ = previous;
    }

    void sample_physical(const bool* keys) { held_.sample(keys, true); }

    // Focus or menu return is not a new press. Automatic entry skips this.
    void resynchronize_physical(const bool* keys) {
        sample_physical(keys);
        observed_ = held_;
    }

    void clear() {
        // Restarting playback does not rearm a consumed physical key.
        held_ = observed_;
        faster_.clear();
        slower_.clear();
        camera_.clear();
        plus_.clear();
        minus_.clear();
        nearer_.clear();
        farther_.clear();
    }

    // Fresh keyboard transitions only, including releases.
    void physical_key(const SDL_KeyboardEvent& key) {
        if (physical_) return;
        switch (key.key) {
        case SDLK_KP_PLUS: plus_.enqueue(key); break;
        case SDLK_KP_MINUS: minus_.enqueue(key); break;
        case SDLK_F1: nearer_.enqueue(key); break;
        case SDLK_F2: farther_.enqueue(key); break;
        default: break;
        }
    }

    // Sample after C selects the dispatch's view.
    ViewSteps views(std::uint64_t deadline, bool rider) {
        if (physical_) {
            // Spectator mode observes neither presses nor releases of F1/F2.
            if (!rider) return {};
            return {.nearer = pressed(held_.nearer, observed_.nearer),
                    .farther = pressed(held_.farther, observed_.farther)};
        }
        return {.nearer = nearer_.sample(deadline, rider), .farther = farther_.sample(deadline, rider)};
    }

    // The host sends only fresh key-down events. A zero pad ID denotes the keyboard.
    void enqueue(const SDL_KeyboardEvent& key, SDL_JoystickID pad = 0) {
        const Press press{key.timestamp, pad};
        switch (key.key) {
        case SDLK_EQUALS:
        case SDLK_PLUS: push(faster_, press); break;
        case SDLK_MINUS: push(slower_, press); break;
        case SDLK_KP_PLUS: if (pad) push(faster_, press); break;
        case SDLK_KP_MINUS: if (pad) push(slower_, press); break;
        case SDLK_C: if (pad || !physical_) push(camera_, press); break;
        default: break;
        }
    }

    void disconnect(SDL_JoystickID pad) {
        discard(faster_, pad);
        discard(slower_, pad);
        discard(camera_, pad);
    }

    Commands poll(std::uint64_t deadline) {
        // Always poll physical keys; a simultaneous shortcut stays queued for the next tick.
        const bool faster = physical_ ? pressed(held_.plus, observed_.plus) : plus_.sample(deadline);
        const bool slower = physical_ ? pressed(held_.minus, observed_.minus) : minus_.sample(deadline);
        // Ctrl suppresses the action, not the observation of C going down.
        const bool camera = physical_ && pressed(held_.camera, observed_.camera) && !held_.ctrl;
        return {.faster = faster || consume(faster_, deadline),
                .slower = slower || consume(slower_, deadline),
                .camera = camera || consume(camera_, deadline)};
    }

private:
    bool physical_ = false;
    PhysicalKeys held_, observed_;

    static bool pressed(bool down, bool& observed) {
        const bool edge = down && !observed;
        observed = down;
        return edge;
    }

    struct KeypadKey : detail::ReviewTransitions {
        bool held = false;

        void clear() {
            edges.clear();
            held = false;
        }

        bool sample(std::uint64_t deadline) {
            // Even a brief tap counts, but only a poll ending up rearms this key.
            const bool armed = !held;
            bool pressed = false;
            drain(deadline, [&](bool down) {
                pressed |= down;
                held = down;
            });
            return armed && pressed;
        }
    };
    KeypadKey plus_, minus_;

    struct ViewKey : detail::ReviewTransitions {
        std::size_t taps = 0;
        bool unread_hold = false;

        void clear() {
            edges.clear();
            taps = 0;
            unread_hold = false;
        }

        bool sample(std::uint64_t deadline, bool rider) {
            drain(deadline, [&](bool down) {
                if (rider && down) ++taps;
                // A rail press is eligible only while still held on entry to rider view.
                unread_hold = !rider && down;
            });
            if (!rider) return false;
            if (unread_hold) {
                unread_hold = false;
                ++taps;
            }
            if (!taps) return false;
            --taps;
            return true;
        }
    };
    ViewKey nearer_, farther_;

    struct Press {
        std::uint64_t time;
        SDL_JoystickID pad;
    };
    using Presses = std::vector<Press>;
    Presses faster_, slower_, camera_;

    static constexpr auto later = [](const Press& left, const Press& right) {
        return left.time > right.time;
    };

    static void discard(Presses& presses, SDL_JoystickID pad) {
        if (std::erase_if(presses, [pad](const Press& press) { return press.pad == pad; }))
            std::make_heap(presses.begin(), presses.end(), later);
    }

    static void push(Presses& presses, const Press& press) {
        presses.push_back(press);
        std::push_heap(presses.begin(), presses.end(), later);
    }

    static bool consume(Presses& presses, std::uint64_t deadline) {
        if (presses.empty() || presses.front().time > deadline) return false;
        std::pop_heap(presses.begin(), presses.end(), later);
        presses.pop_back();
        return true;
    }
};

// A single SDL batch can straddle the automatic switch from runout to review.
// Keep both meanings until the live dispatch owning each transition is known.
class ReviewHandoff {
public:
    bool stage(const SDL_KeyboardEvent& raw, SDL_Keycode live_shortcut) {
        if (raw.repeat || !review_key(raw.key)) return false;
        if (live_shortcut != SDLK_UNKNOWN && live_shortcut != SDLK_SPACE && !review_key(live_shortcut))
            return false;

        const auto at = std::upper_bound(edges_.begin(), edges_.end(), raw.timestamp,
                                         [](auto time, const Edge& edge) { return time < edge.time; });
        edges_.insert(at, Edge{raw.timestamp, raw.key, live_shortcut, raw.down,
                               raw.key == SDLK_C && (raw.mod & SDL_KMOD_CTRL)});
        return true;
    }

    void live(Uint64 deadline, auto&& dispatch) {
        auto next = edges_.begin();
        for (; next != edges_.end() && next->time <= deadline; ++next) {
            if (next->down && camera_key(next->shortcut)) dispatch(next->shortcut);
        }
        edges_.erase(edges_.begin(), next);
    }

    void transfer(ReviewControls& controls) {
        for (const auto& edge : edges_) {
            if (edge.ctrl_c) continue;
            const SDL_KeyboardEvent raw{.type = edge.down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP,
                                        .timestamp = edge.time, .key = edge.key, .down = edge.down};
            controls.physical_key(raw);
            if (edge.down) controls.enqueue(raw);
        }
        clear();
    }

    void clear() { edges_.clear(); }

private:
    struct Edge {
        Uint64 time;
        SDL_Keycode key, shortcut;
        bool down, ctrl_c;
    };
    std::vector<Edge> edges_;

    static bool camera_key(SDL_Keycode key) {
        return key == SDLK_C || key == SDLK_F1 || key == SDLK_F2;
    }

    static bool review_key(SDL_Keycode key) {
        return camera_key(key) || key == SDLK_KP_PLUS || key == SDLK_KP_MINUS ||
               key == SDLK_PLUS || key == SDLK_EQUALS || key == SDLK_MINUS;
    }
};
} // namespace boarder
