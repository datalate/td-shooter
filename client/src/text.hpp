#pragma once

#include "core/math.hpp"
#include "gpu/sprite_batch.hpp"

#include <string_view>

namespace td::ui {

// Pixel width of `text` in the 3x5 font at an integer scale.
constexpr float textWidth(std::string_view text, int scale = 1) noexcept {
    if (text.empty()) return 0.0f;
    return static_cast<float>((static_cast<int>(text.size()) * (sprites::kGlyphW + 1) - 1) * scale);
}
constexpr float textHeight(int scale = 1) noexcept { return static_cast<float>(sprites::kGlyphH * scale); }

// Draws text on the UI layer with its top-left at `pos` (snapped to whole pixels).
// A 1-pixel dark drop shadow keeps it readable over any background.
void drawText(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, std::string_view text, Vec2 pos,
              gpu::Color color = gpu::kWhite, int scale = 1, bool shadow = true);

// Same, horizontally centred on `centerX`.
void drawTextCentered(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, std::string_view text, float centerX,
                      float y, gpu::Color color = gpu::kWhite, int scale = 1, bool shadow = true);

} // namespace td::ui
