#include "text.hpp"

#include <cmath>

namespace td::ui {

namespace {

void drawRun(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, std::string_view text, Vec2 pos,
             gpu::Color color, int scale, gpu::Layer layer) {
    const auto s = static_cast<float>(scale);
    const float advance = static_cast<float>(sprites::kGlyphW + 1) * s;
    for (const char c : text) {
        if (c != ' ') {
            batch.draw(layer, atlas,
                       {sprites::glyph(c), pos, 0.0f, color, {0.0f, 0.0f}, {s, s}});
        }
        pos.x += advance;
    }
}

} // namespace

void drawText(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, std::string_view text, Vec2 pos,
              gpu::Color color, int scale, bool shadow, gpu::Layer layer) {
    pos = {std::round(pos.x), std::round(pos.y)};
    if (shadow) {
        const auto s = static_cast<float>(scale);
        const gpu::Color shade{0, 0, 0, static_cast<std::uint8_t>(color.a * 3 / 4)};
        drawRun(batch, atlas, text, pos + Vec2{s, s}, shade, scale, layer);
    }
    drawRun(batch, atlas, text, pos, color, scale, layer);
}

void drawTextCentered(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, std::string_view text, float centerX,
                      float y, gpu::Color color, int scale, bool shadow, gpu::Layer layer) {
    drawText(batch, atlas, text, {std::floor(centerX - textWidth(text, scale) * 0.5f), y}, color, scale, shadow, layer);
}

} // namespace td::ui
