#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string_view>

namespace ferrite {

// Cache line size used for padding hot atomics. Apple Silicon uses 128-byte
// lines; std::hardware_destructive_interference_size is ABI-unstable, so we
// pin the value explicitly.
#if defined(__APPLE__) && defined(__aarch64__)
inline constexpr std::size_t kCacheLineSize = 128;
#else
inline constexpr std::size_t kCacheLineSize = 64;
#endif

// Zero-cost strong typedef. Prevents accidentally passing a quantity where a
// price is expected. Arithmetic is opt-in per tag.
template <typename Tag, typename Rep, bool Arithmetic = false>
class StrongType {
public:
    using rep_type = Rep;

    constexpr StrongType() noexcept = default;
    constexpr explicit StrongType(Rep value) noexcept : value_(value) {}

    [[nodiscard]] constexpr Rep value() const noexcept { return value_; }

    constexpr auto operator<=>(const StrongType&) const noexcept = default;

    constexpr StrongType& operator+=(StrongType rhs) noexcept
        requires Arithmetic
    {
        value_ += rhs.value_;
        return *this;
    }

    constexpr StrongType& operator-=(StrongType rhs) noexcept
        requires Arithmetic
    {
        value_ -= rhs.value_;
        return *this;
    }

    [[nodiscard]] friend constexpr StrongType operator+(StrongType lhs, StrongType rhs) noexcept
        requires Arithmetic
    {
        return lhs += rhs;
    }

    [[nodiscard]] friend constexpr StrongType operator-(StrongType lhs, StrongType rhs) noexcept
        requires Arithmetic
    {
        return lhs -= rhs;
    }

private:
    Rep value_{};
};

struct PriceTag {};
struct QuantityTag {};
struct OrderIdTag {};

/// Price expressed in integer ticks. Floating point is never used for prices.
using Price = StrongType<PriceTag, std::int64_t>;
using Quantity = StrongType<QuantityTag, std::uint64_t, true>;
using OrderId = StrongType<OrderIdTag, std::uint64_t>;

enum class Side : std::uint8_t { Buy, Sell };
enum class OrderType : std::uint8_t { Limit, Market };
enum class TimeInForce : std::uint8_t {
    GoodTillCancel,     ///< Rest any unfilled quantity on the book.
    ImmediateOrCancel,  ///< Fill what is possible, cancel the remainder.
    FillOrKill,         ///< Fill completely and immediately or do nothing.
};

enum class RejectReason : std::uint8_t {
    DuplicateOrderId,
    InvalidQuantity,
    InvalidPrice,
    UnknownOrder,
    CapacityExhausted,
    FillOrKillUnfillable,
};

enum class CancelReason : std::uint8_t {
    UserRequested,
    ImmediateOrCancelRemainder,
    MarketOrderNoLiquidity,
};

[[nodiscard]] constexpr Side opposite(Side side) noexcept {
    return side == Side::Buy ? Side::Sell : Side::Buy;
}

[[nodiscard]] constexpr std::string_view to_string(Side side) noexcept {
    return side == Side::Buy ? "BUY" : "SELL";
}

[[nodiscard]] constexpr std::string_view to_string(TimeInForce tif) noexcept {
    switch (tif) {
        case TimeInForce::GoodTillCancel: return "GTC";
        case TimeInForce::ImmediateOrCancel: return "IOC";
        case TimeInForce::FillOrKill: return "FOK";
    }
    return "?";
}

[[nodiscard]] constexpr std::string_view to_string(RejectReason reason) noexcept {
    switch (reason) {
        case RejectReason::DuplicateOrderId: return "duplicate order id";
        case RejectReason::InvalidQuantity: return "invalid quantity";
        case RejectReason::InvalidPrice: return "invalid price";
        case RejectReason::UnknownOrder: return "unknown order";
        case RejectReason::CapacityExhausted: return "capacity exhausted";
        case RejectReason::FillOrKillUnfillable: return "fill-or-kill unfillable";
    }
    return "?";
}

[[nodiscard]] constexpr std::string_view to_string(CancelReason reason) noexcept {
    switch (reason) {
        case CancelReason::UserRequested: return "user requested";
        case CancelReason::ImmediateOrCancelRemainder: return "IOC remainder";
        case CancelReason::MarketOrderNoLiquidity: return "no liquidity";
    }
    return "?";
}

}  // namespace ferrite

template <>
struct std::hash<ferrite::OrderId> {
    [[nodiscard]] std::size_t operator()(ferrite::OrderId id) const noexcept {
        // SplitMix64 finalizer: sequential ids are common, so spread the bits.
        std::uint64_t x = id.value();
        x ^= x >> 30U;
        x *= 0xbf58476d1ce4e5b9ULL;
        x ^= x >> 27U;
        x *= 0x94d049bb133111ebULL;
        x ^= x >> 31U;
        return static_cast<std::size_t>(x);
    }
};
