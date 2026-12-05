#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <unordered_map>
#include <vector>

#include "ferrite/messages.hpp"
#include "ferrite/object_pool.hpp"
#include "ferrite/types.hpp"

namespace ferrite {

struct OrderBookConfig {
    /// Maximum number of simultaneously resting orders. Memory for all of them
    /// is reserved at construction so the hot path never allocates for orders.
    std::size_t max_orders{1U << 20U};
};

struct LevelSnapshot {
    Price price;
    Quantity quantity;
    std::size_t order_count{0};

    friend constexpr bool operator==(const LevelSnapshot&, const LevelSnapshot&) = default;
};

/// Single-instrument limit order book with strict price-time priority.
///
/// Complexity:
///   * add at existing level / cancel / reduce: O(1) amortised
///   * add at new level: O(log L) where L is the number of price levels
///   * match: O(F + log L) where F is the number of fills produced
///
/// Not thread-safe. Wrap in MatchingEngine for a threaded pipeline.
class OrderBook {
public:
    explicit OrderBook(OrderBookConfig config = {});

    OrderBook(const OrderBook&) = delete;
    OrderBook& operator=(const OrderBook&) = delete;
    OrderBook(OrderBook&&) = delete;
    OrderBook& operator=(OrderBook&&) = delete;
    ~OrderBook() = default;

    /// Applies a command and appends all resulting events, in causal order.
    void apply(const Command& command, std::vector<Event>& events);

    void submit(const NewOrder& order, std::vector<Event>& events);
    void cancel(const CancelOrder& request, std::vector<Event>& events);
    void modify(const ModifyOrder& request, std::vector<Event>& events);

    [[nodiscard]] std::optional<Price> best_bid() const noexcept;
    [[nodiscard]] std::optional<Price> best_ask() const noexcept;
    [[nodiscard]] std::optional<Price> spread() const noexcept;

    /// Aggregated top-of-book levels, best first.
    [[nodiscard]] std::vector<LevelSnapshot> depth(Side side, std::size_t max_levels) const;

    [[nodiscard]] std::size_t order_count() const noexcept { return index_.size(); }
    [[nodiscard]] std::size_t level_count(Side side) const noexcept;
    [[nodiscard]] bool contains(OrderId id) const noexcept { return index_.contains(id); }
    [[nodiscard]] std::optional<Quantity> remaining(OrderId id) const noexcept;

private:
    struct Level;

    struct RestingOrder {
        OrderId id;
        Side side;
        Price price;
        Quantity remaining;
        RestingOrder* prev;
        RestingOrder* next;
        Level* level;
    };

    // Intrusive FIFO of orders at one price. Map nodes are address-stable, so
    // orders can hold a raw back-pointer to their level.
    struct Level {
        Price price;
        Quantity total;
        std::size_t count{0};
        RestingOrder* head{nullptr};
        RestingOrder* tail{nullptr};
    };

    using BidLevels = std::map<Price, Level, std::greater<>>;
    using AskLevels = std::map<Price, Level, std::less<>>;

    void execute(const NewOrder& order, std::vector<Event>& events);

    template <typename Levels>
    Quantity match(Levels& levels, const NewOrder& taker, std::vector<Event>& events);

    template <typename Levels>
    [[nodiscard]] bool can_fill(const Levels& levels, const NewOrder& taker) const noexcept;

    void rest(const NewOrder& order, Quantity remaining);
    void unlink(RestingOrder* order) noexcept;

    [[nodiscard]] static bool crosses(const NewOrder& taker, Price level_price) noexcept;

    BidLevels bids_;
    AskLevels asks_;
    std::unordered_map<OrderId, RestingOrder*> index_;
    ObjectPool<RestingOrder> pool_;
};

}  // namespace ferrite
