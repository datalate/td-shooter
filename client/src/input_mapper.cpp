#include "input_mapper.hpp"

#include "gpu/renderer.hpp"

#include <SDL3/SDL.h>

#include <cmath>

namespace td {

SampledInput InputMapper::sample(const gpu::Renderer& renderer, Vec2 playerWorldPos) const {
    SampledInput out{};

    const bool* keys = SDL_GetKeyboardState(nullptr);
    float mx = 0.0f, my = 0.0f;
    const SDL_MouseButtonFlags mouse = SDL_GetMouseState(&mx, &my);

    float x = 0.0f, y = 0.0f;
    if (keys[SDL_SCANCODE_A] || keys[SDL_SCANCODE_LEFT]) x -= 1.0f;
    if (keys[SDL_SCANCODE_D] || keys[SDL_SCANCODE_RIGHT]) x += 1.0f;
    if (keys[SDL_SCANCODE_W] || keys[SDL_SCANCODE_UP]) y -= 1.0f;
    if (keys[SDL_SCANCODE_S] || keys[SDL_SCANCODE_DOWN]) y += 1.0f;
    out.input.moveX = x;
    out.input.moveY = y;

    out.mouseVirtual = renderer.windowToVirtual({mx, my});
    out.mouseWorld = renderer.camera().virtualToWorld(out.mouseVirtual);
    const Vec2 aim = out.mouseWorld - playerWorldPos;
    out.input.aimAngle = std::atan2(aim.y, aim.x);

    if (mouse & SDL_BUTTON_LMASK) out.input.set(InputButton::Fire);
    if (keys[SDL_SCANCODE_R]) out.input.set(InputButton::Reload);
    if ((mouse & SDL_BUTTON_RMASK) || keys[SDL_SCANCODE_V]) out.input.set(InputButton::Melee);
    if (keys[SDL_SCANCODE_LSHIFT] || keys[SDL_SCANCODE_RSHIFT]) out.input.set(InputButton::Walk);
    return out;
}

} // namespace td
