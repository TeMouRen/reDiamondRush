#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace dr {

inline constexpr std::array<std::uint16_t, 4> kShopPrices{
    150, 400, 1000, 3000};
inline constexpr std::uint8_t kShopBaseHealth = 4;
inline constexpr std::uint64_t kShopPurchaseNoticeDurationMs = 5000;

enum class ShopAvailability : std::int8_t {
    InsufficientDiamonds = -1,
    Owned = 0,
    Purchasable = 1,
};

[[nodiscard]] constexpr std::uint8_t shop_item_max_health(
    std::size_t item) noexcept {
    return static_cast<std::uint8_t>(kShopBaseHealth + item + 1);
}

[[nodiscard]] constexpr ShopAvailability shop_availability(
    std::uint16_t diamonds,
    std::uint8_t max_health,
    std::size_t item) noexcept {
    if (max_health >= shop_item_max_health(item)) {
        return ShopAvailability::Owned;
    }
    return diamonds < kShopPrices[item]
        ? ShopAvailability::InsufficientDiamonds
        : ShopAvailability::Purchasable;
}

}  // namespace dr
