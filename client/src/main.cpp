// SDL3 callback entry points: the platform drives the loop, which works the
// same on desktop, mobile and web.
#define SDL_MAIN_USE_CALLBACKS 1
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "app.hpp"

SDL_AppResult SDL_AppInit(void** appstate, int argc, char* argv[]) {
    auto* app = new td::App();
    *appstate = app;
    return app->init(argc, argv) ? SDL_APP_CONTINUE : SDL_APP_FAILURE;
}

SDL_AppResult SDL_AppEvent(void* appstate, SDL_Event* event) {
    return static_cast<td::App*>(appstate)->handleEvent(*event);
}

SDL_AppResult SDL_AppIterate(void* appstate) {
    return static_cast<td::App*>(appstate)->iterate();
}

void SDL_AppQuit(void* appstate, SDL_AppResult /*result*/) {
    delete static_cast<td::App*>(appstate);
}
