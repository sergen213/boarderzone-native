#pragma once
#include <SDL3/SDL_events.h>
#include <algorithm>
#include <cstdint>
#include <vector>

namespace boarder {
// A review dispatch samples each action at most once. Extra taps survive for
// later dispatches, and only presses at or before the tick's deadline are due.
class ReviewControls {
public:
    struct Commands {
        bool faster = false, slower = false, camera = false;
    };

    void clear() {
        faster_.clear();
        slower_.clear();
        camera_.clear();
    }

    // The host sends only fresh key-down events. A zero pad ID denotes the keyboard.
    void enqueue(const SDL_KeyboardEvent& key, SDL_JoystickID pad = 0) {
        const Press press{key.timestamp, pad};
        switch (key.key) {
        case SDLK_EQUALS:
        case SDLK_PLUS:
        case SDLK_KP_PLUS: push(faster_, press); break;
        case SDLK_MINUS:
        case SDLK_KP_MINUS: push(slower_, press); break;
        case SDLK_C: push(camera_, press); break;
        default: break;
        }
    }

    void disconnect(SDL_JoystickID pad) {
        const auto discard = [pad](Presses& presses) {
            if (std::erase_if(presses, [pad](const Press& press) { return press.pad == pad; }))
                std::make_heap(presses.begin(), presses.end(), later);
        };
        discard(faster_);
        discard(slower_);
        discard(camera_);
    }

    Commands poll(std::uint64_t deadline) {
        return {.faster = consume(faster_, deadline), .slower = consume(slower_, deadline),
                .camera = consume(camera_, deadline)};
    }

private:
    struct Press {
        std::uint64_t time;
        SDL_JoystickID pad;
    };
    using Presses = std::vector<Press>;
    Presses faster_, slower_, camera_;

    static constexpr auto later = [](const Press& left, const Press& right) {
        return left.time > right.time;
    };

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
} // namespace boarder
