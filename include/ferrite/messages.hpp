#pragma once

#include <variant>

#include "ferrite/types.hpp"

namespace ferrite {

// ---------------------------------------------------------------- commands

struct NewOrder {
    OrderId id;
    Side side{Side::Buy};
    OrderType type{OrderType::Limit};
    TimeInForce tif{TimeInForce::GoodTillCancel};
    Price price;  ///< Ignored for market orders.
    Quantity quantity;

    friend constexpr bool operator==(const NewOrder&, const NewOrder&) = default;
};

struct CancelOrder {
    OrderId id;

    friend constexpr bool operator==(const CancelOrder&, const CancelOrder&) = default;
};

/// Cancel/replace. Reducing quantity at the same price keeps time priority;
/// any other change loses it (standard exchange semantics).
struct ModifyOrder {
    OrderId id;
    Price price;
    Quantity quantity;

    friend constexpr bool operator==(const ModifyOrder&, const ModifyOrder&) = default;
};

using Command = std::variant<NewOrder, CancelOrder, ModifyOrder>;

// ------------------------------------------------------------------ events

struct OrderAccepted {
    OrderId id;
    Side side;
    Price price;
    Quantity quantity;

    friend constexpr bool operator==(const OrderAccepted&, const OrderAccepted&) = default;
};

struct OrderRejected {
    OrderId id;
    RejectReason reason;

    friend constexpr bool operator==(const OrderRejected&, const OrderRejected&) = default;
};

struct OrderCancelled {
    OrderId id;
    Quantity remaining;
    CancelReason reason;

    friend constexpr bool operator==(const OrderCancelled&, const OrderCancelled&) = default;
};

struct OrderModified {
    OrderId id;
    Price price;
    Quantity quantity;

    friend constexpr bool operator==(const OrderModified&, const OrderModified&) = default;
};

struct Trade {
    OrderId maker;
    OrderId taker;
    Side taker_side;
    Price price;
    Quantity quantity;

    friend constexpr bool operator==(const Trade&, const Trade&) = default;
};

using Event = std::variant<OrderAccepted, OrderRejected, OrderCancelled, OrderModified, Trade>;

/// Helper for std::visit with lambdas.
template <typename... Fs>
struct Overloaded : Fs... {
    using Fs::operator()...;
};

}  // namespace ferrite
