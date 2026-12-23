#include "test_framework.h"

#include "krdbg/window.h"

#include <memory>

#define SDL_MAIN_HANDLED
#include <SDL.h>

namespace {

// Release any SDL video references left by a failed assertion so one red test
// does not cascade into the next.
void drain_sdl() {
    while (SDL_WasInit(SDL_INIT_VIDEO) != 0) {
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
}

void start_from_clean_sdl() {
    SDL_SetMainReady();
    drain_sdl();
}

} // namespace

KRDBG_TEST(sdl2_main_window_acquires_and_releases_video) {
    start_from_clean_sdl();
    std::unique_ptr<krdbg::platform::IWindow> window =
        krdbg::platform::create_window();
    const bool created =
        window != nullptr && window->create("krdbg sdl2 test", 800, 520);
    const bool acquired = SDL_WasInit(SDL_INIT_VIDEO) != 0;
    if (window != nullptr) {
        window->destroy();
    }
    const bool released = SDL_WasInit(SDL_INIT_VIDEO) == 0;
    const bool clean = SDL_WasInit(SDL_INIT_VIDEO) == 0;
    if (!clean) {
        drain_sdl();
    }
    CHECK(window != nullptr);
    CHECK(created);
    CHECK(acquired);
    CHECK(released);
}

KRDBG_TEST(sdl2_destroying_main_keeps_video_window_alive) {
    start_from_clean_sdl();
    std::unique_ptr<krdbg::platform::IWindow> main_window =
        krdbg::platform::create_window();
    std::unique_ptr<krdbg::platform::IVideoWindow> video_window =
        krdbg::platform::create_video_window();
    const bool main_created =
        main_window != nullptr &&
        main_window->create("krdbg sdl2 main", 800, 520);
    const bool video_created =
        video_window != nullptr &&
        video_window->create("krdbg sdl2 video", 320, 200);
    if (main_window != nullptr) {
        main_window->destroy();
    }
    // The video pop-out still owns an SDL reference, so the subsystem must stay
    // initialized and the window must remain usable.
    const bool subsystem_alive = SDL_WasInit(SDL_INIT_VIDEO) != 0;
    const bool video_still_valid =
        video_window != nullptr && video_window->valid();
    if (video_window != nullptr) {
        video_window->destroy();
    }
    const bool released = SDL_WasInit(SDL_INIT_VIDEO) == 0;
    const bool clean = SDL_WasInit(SDL_INIT_VIDEO) == 0;
    if (!clean) {
        drain_sdl();
    }
    CHECK(main_created);
    CHECK(video_created);
    CHECK(subsystem_alive);
    CHECK(video_still_valid);
    CHECK(released);
}

KRDBG_TEST(sdl2_video_only_window_releases_on_destruction) {
    start_from_clean_sdl();
    bool acquired = false;
    bool released = false;
    {
        std::unique_ptr<krdbg::platform::IVideoWindow> video_window =
            krdbg::platform::create_video_window();
        const bool created =
            video_window != nullptr &&
            video_window->create("krdbg sdl2 video", 320, 200);
        CHECK(created);
        acquired = SDL_WasInit(SDL_INIT_VIDEO) != 0;
        // Deliberately no explicit destroy(): the destructor must release the
        // SDL reference as well as its own window.
    }
    released = SDL_WasInit(SDL_INIT_VIDEO) == 0;
    const bool clean = SDL_WasInit(SDL_INIT_VIDEO) == 0;
    if (!clean) {
        drain_sdl();
    }
    CHECK(acquired);
    CHECK(released);
}

KRDBG_TEST(sdl2_host_owned_video_init_survives_debugger_window_teardown) {
    start_from_clean_sdl();
    // Simulate a host application that initialized SDL before creating a
    // debugger window. krdbg must release only its own reference, never quit
    // the host's subsystem.
    const bool host_initialized = SDL_Init(SDL_INIT_VIDEO) == 0;
    std::unique_ptr<krdbg::platform::IWindow> window =
        krdbg::platform::create_window();
    const bool created =
        window != nullptr && window->create("krdbg sdl2 test", 800, 520);
    if (window != nullptr) {
        window->destroy();
    }
    const bool host_still_alive = SDL_WasInit(SDL_INIT_VIDEO) != 0;
    if (host_initialized) {
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
    const bool released = SDL_WasInit(SDL_INIT_VIDEO) == 0;
    const bool clean = SDL_WasInit(SDL_INIT_VIDEO) == 0;
    if (!clean) {
        drain_sdl();
    }
    CHECK(host_initialized);
    CHECK(created);
    CHECK(host_still_alive);
    CHECK(released);
}
