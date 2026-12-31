#pragma once

#include "core/mission.hpp"
#include "core/player.hpp"
#include "gpu/sprite_batch.hpp"
#include "netclient/view_state.hpp"

#include <SDL3/SDL.h>

#include <array>
#include <cstdint>

namespace td {

// Mission shop, shown between stages (and before the first one, as a briefing):
// items to buy with prices and availability, the player's loadout, the next
// stage's enemies (sprite, count, bounty) and START STAGE. Purchases are only
// requests; the server applies them and the Player in the next snapshot shows
// the result. With several players START STAGE is a ready toggle, and a list
// shows who is ready (the stage starts once everyone is). Owned guns sell back
// for half price (right click, or Delete).
// Event-driven; draws on the UI layer in virtual pixels.
class Shop {
public:
    enum class Action : std::uint8_t { None, Buy, Sell, Start };
    struct Result {
        Action action = Action::None;
        ShopItem item = ShopItem::Count;
    };

    void reset() noexcept { *this = Shop{}; }
    void update(float dt) noexcept;
    // A purchase went through (Purchased event): flash its row.
    void onPurchased(ShopItem item) noexcept;
    // A gun was sold back (Sold event): flash its row.
    void onSold(ShopItem item) noexcept;
    Result handleEvent(const SDL_Event& event, Vec2 mouseVirtual, Vec2 view, const Player& p);
    void draw(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, Vec2 view, Vec2 mouseVirtual,
              const netclient::ViewState& v, const MissionDef& mission) const;

private:
    struct Rect {
        Vec2 pos;
        Vec2 size;
        bool contains(Vec2 q) const noexcept {
            return q.x >= pos.x && q.y >= pos.y && q.x < pos.x + size.x && q.y < pos.y + size.y;
        }
    };
    // Rows 0..kShopItemCount-1 are the items, the last one is START STAGE.
    static constexpr std::size_t kRows = kShopItemCount + 1;
    static constexpr std::size_t kStartRow = kShopItemCount;
    static std::array<Rect, kRows> layout(Vec2 view) noexcept;
    static int hit(Vec2 mouse, Vec2 view) noexcept;
    static void drawReadyList(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, Vec2 view, const Rect& button,
                              const netclient::ViewState& v);
    Result activate(std::size_t row, const Player& p) noexcept;
    Result sell(std::size_t row, const Player& p) noexcept;

    std::size_t focus_ = kStartRow;
    std::array<float, kShopItemCount> bought_{}; // flash after a purchase, seconds left
    std::array<float, kShopItemCount> sold_{};   // flash after a sale, seconds left
    float denied_ = 0.0f;                         // shake of the money display, seconds left
    float time_ = 0.0f;
};

} // namespace td
