#include "shop.hpp"

#include "core/enemy_types.hpp"
#include "core/weapons.hpp"
#include "sprites.hpp"
#include "text.hpp"
#include "ui_style.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <string_view>

namespace td {

namespace {

constexpr float kMargin = 24.0f;
constexpr float kPanelTop = 50.0f;
constexpr float kRowsTop = 62.0f;
constexpr float kRowH = 16.0f;
constexpr float kLeftW = 212.0f;
constexpr float kButtonW = 140.0f;
constexpr float kButtonH = 18.0f;
constexpr gpu::Color kBackdrop{10, 6, 14, 200};
constexpr gpu::Color kPanel{0, 0, 0, 110};
constexpr gpu::Color kHighlight{226, 190, 96, 36};
constexpr gpu::Color kDisabled{96, 94, 88, 255};
constexpr gpu::Color kMoney{150, 210, 120, 255};

static_assert(sprites::kEnemyByType.size() == kEnemyTypeCount);

template <std::size_t N, class... Args>
std::string_view fmt(std::array<char, N>& buf, std::format_string<Args...> f, Args&&... args) {
    const auto res = std::format_to_n(buf.data(), N, f, std::forward<Args>(args)...);
    return {buf.data(), static_cast<std::size_t>(std::min<std::ptrdiff_t>(res.size, N))};
}

std::string_view statusText(ShopStatus s) noexcept {
    switch (s) {
    case ShopStatus::AlreadyOwned: return "OWNED";
    case ShopStatus::NotOwned: return "NO GUN";
    case ShopStatus::Full: return "FULL";
    case ShopStatus::Maxed: return "MAXED";
    case ShopStatus::Ok:
    case ShopStatus::TooExpensive: break;
    }
    return {};
}

} // namespace

void Shop::update(float dt) noexcept {
    time_ += dt;
    for (float& b : bought_) b = std::max(0.0f, b - dt);
    for (float& b : sold_) b = std::max(0.0f, b - dt);
    denied_ = std::max(0.0f, denied_ - dt);
}

void Shop::onPurchased(ShopItem item) noexcept {
    if (item < ShopItem::Count) bought_[static_cast<std::size_t>(item)] = 0.4f;
}

void Shop::onSold(ShopItem item) noexcept {
    if (item < ShopItem::Count) sold_[static_cast<std::size_t>(item)] = 0.4f;
}

std::array<Shop::Rect, Shop::kRows> Shop::layout(Vec2 view) noexcept {
    std::array<Rect, kRows> r{};
    for (std::size_t i = 0; i < kShopItemCount; ++i)
        r[i] = {{kMargin, kRowsTop + static_cast<float>(i) * kRowH}, {kLeftW, kRowH - 2.0f}};
    r[kStartRow] = {{std::floor(view.x * 0.5f - kButtonW * 0.5f), view.y - 48.0f}, {kButtonW, kButtonH}};
    return r;
}

int Shop::hit(Vec2 mouse, Vec2 view) noexcept {
    const auto rects = layout(view);
    for (std::size_t i = 0; i < kRows; ++i)
        if (rects[i].contains(mouse)) return static_cast<int>(i);
    return -1;
}

Shop::Result Shop::activate(std::size_t row, const Player& p) noexcept {
    if (row == kStartRow) return {Action::Start, ShopItem::Count};
    const auto item = static_cast<ShopItem>(row);
    if (shopCheck(p, item) != ShopStatus::Ok) {
        denied_ = 0.3f;
        return {};
    }
    return {Action::Buy, item};
}

Shop::Result Shop::sell(std::size_t row, const Player& p) noexcept {
    if (row >= kShopItemCount) return {};
    const auto item = static_cast<ShopItem>(row);
    if (sellCheck(p, item) != SellStatus::Ok) {
        if (shopItem(item).kind == ShopKind::Weapon) denied_ = 0.3f;
        return {};
    }
    return {Action::Sell, item};
}

Shop::Result Shop::handleEvent(const SDL_Event& event, Vec2 mouseVirtual, Vec2 view, const Player& p) {
    switch (event.type) {
    case SDL_EVENT_MOUSE_MOTION:
        if (const int h = hit(mouseVirtual, view); h >= 0) focus_ = static_cast<std::size_t>(h);
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (event.button.button == SDL_BUTTON_LEFT) {
            if (const int h = hit(mouseVirtual, view); h >= 0) return activate(static_cast<std::size_t>(h), p);
        } else if (event.button.button == SDL_BUTTON_RIGHT) {
            if (const int h = hit(mouseVirtual, view); h >= 0) return sell(static_cast<std::size_t>(h), p);
        }
        break;
    case SDL_EVENT_KEY_DOWN:
        switch (event.key.key) {
        case SDLK_UP:
        case SDLK_W:
            focus_ = (focus_ + kRows - 1) % kRows;
            break;
        case SDLK_DOWN:
        case SDLK_S:
            focus_ = (focus_ + 1) % kRows;
            break;
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
        case SDLK_SPACE:
            return activate(focus_, p); // key repeat buys ammo packs in a row
        case SDLK_DELETE:
        case SDLK_BACKSPACE:
            if (event.key.repeat) break; // one gun per press
            return sell(focus_, p);
        default:
            break;
        }
        break;
    default:
        break;
    }
    return {};
}

// Everyone's name with a filled (ready) or hollow box, in the space left and
// right of the button.
void Shop::drawReadyList(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, Vec2 view, const Rect& button,
                         const netclient::ViewState& v) {
    constexpr std::size_t kPerSide = 4;
    constexpr float kRow = 8.0f;
    const std::array<float, 2> columns{kMargin, button.pos.x + button.size.x + 12.0f};
    const std::array<float, 2> ends{button.pos.x - 12.0f, view.x - kMargin};
    const auto total = static_cast<std::size_t>(std::ranges::count_if(v.players, &Player::active));
    std::size_t shown = 0;
    std::array<char, 24> buf{};
    for (std::size_t slot = 0; slot < v.players.size(); ++slot) {
        const Player& p = v.players[slot];
        if (!p.active) continue;
        const std::size_t side = shown / kPerSide;
        const float x = columns[side];
        const float y = button.pos.y - 8.0f + kRow * static_cast<float>(shown % kPerSide);
        // The last cell sums up the rest of a big group.
        if (shown == 2 * kPerSide - 1 && total > 2 * kPerSide) {
            ui::drawText(batch, atlas, fmt(buf, "+{} MORE", total - shown), {x, y}, ui::kTextDim);
            break;
        }
        const gpu::Color tint = ui::kSlotTints[slot];
        batch.drawRect(gpu::Layer::Ui, atlas, {x, y}, {5.0f, 5.0f}, p.ready ? kMoney : kDisabled);
        if (!p.ready) batch.drawRect(gpu::Layer::Ui, atlas, {x + 1.0f, y + 1.0f}, {3.0f, 3.0f}, {10, 6, 14, 255});
        ui::drawText(batch, atlas, v.names[slot].view(), {x + 9.0f, y}, tint);
        const std::string_view state = p.ready ? "READY" : "SHOPPING";
        ui::drawText(batch, atlas, state, {ends[side] - ui::textWidth(state), y}, p.ready ? kMoney : kDisabled);
        ++shown;
    }
}

void Shop::draw(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, Vec2 view, Vec2 mouseVirtual,
                const netclient::ViewState& v, const MissionDef& mission) const {
    if (v.local() == nullptr) return;
    const Player& p = *v.local();
    const std::uint32_t stage = v.stage;
    const bool coop = std::ranges::count_if(v.players, &Player::active) > 1;
    std::array<char, 64> buf{};
    const float right = view.x - kMargin;
    const float cx = std::floor(view.x * 0.5f);
    batch.drawRect(gpu::Layer::Ui, atlas, {0, 0}, view, kBackdrop);

    // Header: mission, stage, money.
    ui::drawText(batch, atlas, mission.name, {kMargin, 12.0f}, ui::kText, 2);
    const std::size_t stageCount = mission.stages.size();
    const StageDef* st = stage < stageCount ? &mission.stages[stage] : nullptr;
    ui::drawText(batch, atlas, fmt(buf, "STAGE {}/{}  {}", stage + 1, stageCount, st ? std::string_view{st->name} : ""),
                 {kMargin, 28.0f}, ui::kAccent);
    {
        const std::string_view money = fmt(buf, "${}", p.money);
        const float shake = denied_ > 0.0f ? std::round(std::sin(time_ * 70.0f) * 2.0f) : 0.0f;
        ui::drawText(batch, atlas, money, {right - ui::textWidth(money, 2) + shake, 12.0f},
                     denied_ > 0.0f ? ui::kDanger : kMoney, 2);
    }

    const auto rects = layout(view);
    const int hovered = hit(mouseVirtual, view);
    const std::size_t highlighted = hovered >= 0 ? static_cast<std::size_t>(hovered) : focus_;

    // Left: items.
    batch.drawRect(gpu::Layer::Ui, atlas, {kMargin - 4.0f, kPanelTop - 4.0f},
                   {kLeftW + 8.0f, kRowsTop - kPanelTop + kRowH * static_cast<float>(kShopItemCount) + 4.0f}, kPanel);
    ui::drawText(batch, atlas, "SHOP", {kMargin, kPanelTop}, ui::kTextDim);
    for (std::size_t i = 0; i < kShopItemCount; ++i) {
        const auto item = static_cast<ShopItem>(i);
        const Rect& r = rects[i];
        const ShopStatus status = shopCheck(p, item);
        const bool ok = status == ShopStatus::Ok;
        if (bought_[i] > 0.0f)
            batch.drawRect(gpu::Layer::Ui, atlas, r.pos, r.size,
                           {150, 210, 120, static_cast<std::uint8_t>(bought_[i] / 0.4f * 90.0f)});
        if (sold_[i] > 0.0f)
            batch.drawRect(gpu::Layer::Ui, atlas, r.pos, r.size,
                           {226, 190, 96, static_cast<std::uint8_t>(sold_[i] / 0.4f * 90.0f)});
        if (highlighted == i) batch.drawRect(gpu::Layer::Ui, atlas, r.pos, r.size, kHighlight);
        const float ty = r.pos.y + 4.0f;
        // An owned gun shows its sell-back price while highlighted.
        if (highlighted == i && sellCheck(p, item) == SellStatus::Ok) {
            ui::drawText(batch, atlas, shopItem(item).label, {r.pos.x + 4.0f, ty}, ui::kAccent);
            const std::string_view tag = fmt(buf, "SELL ${}", sellPrice(item));
            ui::drawText(batch, atlas, tag, {r.pos.x + r.size.x - 4.0f - ui::textWidth(tag), ty}, kMoney);
            continue;
        }
        const gpu::Color labelColor = ok ? (highlighted == i ? ui::kAccent : ui::kText) : kDisabled;
        ui::drawText(batch, atlas, shopItem(item).label, {r.pos.x + 4.0f, ty}, labelColor);
        const std::string_view status_ = statusText(status);
        const std::string_view tag = status_.empty() ? fmt(buf, "${}", shopPrice(p, item)) : status_;
        const gpu::Color tagColor = ok ? kMoney : status == ShopStatus::TooExpensive ? ui::kDanger : kDisabled;
        ui::drawText(batch, atlas, tag, {r.pos.x + r.size.x - 4.0f - ui::textWidth(tag), ty}, tagColor);
    }

    // Right: loadout and the stage's enemies.
    const float rx = kMargin + kLeftW + 20.0f;
    const float rw = right - rx;
    batch.drawRect(gpu::Layer::Ui, atlas, {rx - 4.0f, kPanelTop - 4.0f}, {rw + 8.0f, view.y - 60.0f - kPanelTop}, kPanel);
    ui::drawText(batch, atlas, "LOADOUT", {rx, kPanelTop}, ui::kTextDim);
    float y = kRowsTop;
    for (const WeaponType wt : kWeaponSlots) {
        const auto w = static_cast<std::size_t>(wt);
        if (!p.owns(wt)) continue;
        ui::drawText(batch, atlas, kWeapons[w].name, {rx, y}, ui::kText);
        // Spare rounds are per cartridge, shared by guns that fire the same one.
        const std::int32_t spare = p.reserve[static_cast<std::size_t>(kWeapons[w].ammo)];
        const std::string_view ammo =
            spare < 0 ? fmt(buf, "{}", p.ammo[w]) : fmt(buf, "{} + {}", p.ammo[w], spare);
        ui::drawText(batch, atlas, ammo, {rx + rw - ui::textWidth(ammo), y}, ui::kText);
        y += 10.0f;
    }
    ui::drawText(batch, atlas, "MAX HEALTH", {rx, y}, ui::kText);
    {
        const std::string_view hp = fmt(buf, "{}", p.maxHp);
        ui::drawText(batch, atlas, hp, {rx + rw - ui::textWidth(hp), y}, ui::kHealth);
    }
    y += 10.0f;
    ui::drawText(batch, atlas, "ARMOR", {rx, y}, ui::kText);
    {
        const std::string_view ar = p.armor > 0 ? fmt(buf, "{}/{}", p.armor, kMaxArmor) : std::string_view{"NONE"};
        ui::drawText(batch, atlas, ar, {rx + rw - ui::textWidth(ar), y}, p.armor > 0 ? ui::kArmor : kDisabled);
    }

    y += 14.0f;
    if (st != nullptr) {
        const auto roster = st->roster();
        ui::drawText(batch, atlas, fmt(buf, "HOSTILES  {}", st->enemyCount()), {rx, y}, ui::kTextDim);
        y += 10.0f;
        // Rows squeeze together when a stage has many enemy types, so the list
        // stays inside the panel (the sprites' transparent margins overlap).
        std::size_t types = 0;
        for (const std::uint32_t n : roster) types += n > 0 ? 1u : 0u;
        const float panelBottom = view.y - 64.0f;
        const float step =
            types == 0 ? 17.0f
                       : std::clamp(std::floor((panelBottom - y) / static_cast<float>(types)), 11.0f, 17.0f);
        for (std::size_t t = 0; t < kEnemyTypeCount; ++t) {
            if (roster[t] == 0) continue;
            const EnemyTuning& et = kEnemyTuning[t];
            batch.draw(gpu::Layer::Ui, atlas, {sprites::kEnemyByType[t], {rx, y}, 0.0f, gpu::kWhite, {0.0f, 0.0f}});
            ui::drawText(batch, atlas, et.label, {rx + 20.0f, y + 6.0f}, ui::kText);
            ui::drawText(batch, atlas, fmt(buf, "X{}", roster[t]), {rx + 88.0f, y + 6.0f}, ui::kAccent);
            const std::string_view bounty = fmt(buf, "${} EACH", et.bounty);
            ui::drawText(batch, atlas, bounty, {rx + rw - ui::textWidth(bounty), y + 6.0f}, kMoney);
            y += step;
        }
    }

    // START STAGE, or READY with teammates around.
    {
        const Rect& r = rects[kStartRow];
        const bool hl = highlighted == kStartRow;
        if (hl) batch.drawRect(gpu::Layer::Ui, atlas, r.pos, r.size, kHighlight);
        const char* label = coop         ? (p.ready ? "CANCEL READY" : "READY UP")
                            : stage == 0 ? "START MISSION"
                                         : "START STAGE";
        ui::drawTextCentered(batch, atlas, label, cx, r.pos.y + 4.0f,
                             hl ? ui::kAccent : ui::kText, 2);
        if (coop) drawReadyList(batch, atlas, view, r, v);
    }
    ui::drawTextCentered(batch, atlas,
                         coop ? "CLICK/ENTER: BUY    RMB/DEL: SELL GUN    ESC: MENU"
                              : "CLICK/ENTER: BUY    RMB/DEL: SELL GUN    ESC: PAUSE",
                         cx, view.y - 14.0f, ui::kTextDim);
}

} // namespace td
