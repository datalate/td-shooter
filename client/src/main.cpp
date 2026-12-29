// Our own main loop rather than SDL's main callbacks (SDL_MAIN_USE_CALLBACKS).
// Why: SDL's callback driver pumps events before every SDL_AppIterate and only
// dispatches them to SDL_AppEvent there, so the events App::iterate() pumped
// after its frame wait reached the game a whole frame late, and macOS ran its
// event loop twice per frame. App::iterate() now pumps once and handles every
// event itself (see docs/mac-frame-pacing.md).
// Cost: no frames while macOS/Windows hold the main thread in a window resize
// drag; the picture catches up when the mouse is released.
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h> // platform entry point glue (WinMain etc.)

#include "app.hpp"

int main(int argc, char* argv[]) {
    int rc = 1;
    {
        td::App app;
        if (app.init(argc, argv)) {
            SDL_AppResult r = SDL_APP_CONTINUE;
            while ((r = app.iterate()) == SDL_APP_CONTINUE) {}
            rc = r == SDL_APP_SUCCESS ? 0 : 1;
        }
    } // the App (window, GPU device, audio, server thread) goes before SDL
    SDL_Quit();
    return rc;
}
