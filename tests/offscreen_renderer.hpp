// A renderer on a hidden window for tests run under tests/mesa-display.sh.
#pragma once

#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>

#include <SDL3/SDL.h>

#include "render/renderer.h"

// Null when Mesa has no driver for the backend (the test then exits 77). `side` is the square window's size.
// The window stays until the process exits: it must outlive the renderer.
inline std::unique_ptr<hr::render::IRenderer> offscreen_renderer(hr::render::Backend backend, int side = 64,
                                                                 hr::render::InitOptions options = {
                                                                     .validation = true}) {
    static const bool video = [] {
        if (!SDL_Init(SDL_INIT_VIDEO)) return false;
        std::atexit(SDL_Quit);
        return true;
    }();
    std::string error = video ? std::string() : SDL_GetError();
    if (video) {
        options.vsync = false;
        hr::render::prepareWindowHints(backend, options);
        if (auto* window = SDL_CreateWindow("test", side, side,
                                            hr::render::requiredWindowFlags(backend) | SDL_WINDOW_HIDDEN)) {
            if (auto renderer = hr::render::createRenderer(backend, window, options, error)) return renderer;
            SDL_DestroyWindow(window);
        } else {
            error = SDL_GetError();
        }
    }
    std::cerr << hr::render::backendName(backend) << ": " << error << '\n';
    return nullptr;
}
