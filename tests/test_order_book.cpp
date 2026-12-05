#include <cstdint>
#include <initializer_list>
#include <random>
#include <variant>
#include <vector>

#include "ferrite/order_book.hpp"
#include "test_framework.hpp"

using namespace ferrite;

namespace {

NewOrder limit(std::uint64_t id, Side side, std::uint64_t qty, std::int64_t px,
               TimeInForce tif = TimeInForce::GoodTillCancel) {
    return NewOrder{.id = OrderId{id},
                    .side = side,
                    .type = OrderType::Limit,
                    .tif = tif,
                    .price = Price{px},
                    .quantity = Quantity{qty}};
}

NewOrder market(std::uint64_t id, Side side, std::uint64_t qty) {
    return NewOrder{.id = OrderId{id},
                    .side = side,
                    .type = OrderType::Market,
                    .tif = TimeInForce::ImmediateOrCancel,
                    .price = Price{0},
                    .quantity = Quantity{qty}};
}

template <typename T>
std::vector<T> only(const std::vector<Event>& events) {
    std::vector<T> out;
    for (const auto& e : events) {
        if (const auto* p = std::get_if<T>(&e)) {
            out.push_back(*p);
        }
    }
    return out;
}

struct Fixture {
    OrderBook book{OrderBookConfig{.max_orders = 1024}};
    std::vector<Event> events;

    std::vector<Event>& send(const Command& c) {
        events.clear();
        book.apply(c, events);
        return events;
    }
};

}  // namespace

TEST(book_rests_non_crossing_orders) {
    Fixture f;
    f.send(limit(1, Side::Buy, 10, 100));
    f.send(limit(2, Side::Sell, 5, 105));

    CHECK(f.book.best_bid() == Price{100});
    CHECK(f.book.best_ask() == Price{105});
    CHECK(f.book.spread() == Price{5});
    CHECK(f.book.order_count() == 2);
    CHECK(f.events.size() == 1);
    CHECK(std::holds_alternative<OrderAccepted>(f.events[0]));
}

TEST(book_matches_at_maker_price) {
    Fixture f;
    f.send(limit(1, Side::Sell, 10, 100));
    f.send(limit(2, Side::Buy, 4, 102));  // aggressive buyer gets price improvement

    const auto trades = only<Trade>(f.events);
    REQUIRE(trades.size() == 1);
    CHECK(trades[0] == Trade{OrderId{1}, OrderId{2}, Side::Buy, Price{100}, Quantity{4}});
    CHECK(f.book.remaining(OrderId{1}) == Quantity{6});
    CHECK(!f.book.contains(OrderId{2}));
}

TEST(book_enforces_price_time_priority) {
    Fixture f;
    f.send(limit(1, Side::Sell, 5, 101));
    f.send(limit(2, Side::Sell, 5, 100));  // better price
    f.send(limit(3, Side::Sell, 5, 100));  // same price, later
    f.send(limit(4, Side::Buy, 12, 101));

    const auto trades = only<Trade>(f.events);
    REQUIRE(trades.size() == 3);
    CHECK(trades[0].maker == OrderId{2});
    CHECK(trades[1].maker == OrderId{3});
    CHECK(trades[2].maker == OrderId{1});
    CHECK(trades[2].quantity == Quantity{2});
    CHECK(f.book.remaining(OrderId{1}) == Quantity{3});
}

TEST(book_sweeps_multiple_levels_and_rests_remainder) {
    Fixture f;
    f.send(limit(1, Side::Buy, 3, 99));
    f.send(limit(2, Side::Buy, 3, 98));
    f.send(limit(3, Side::Sell, 10, 98));

    CHECK(only<Trade>(f.events).size() == 2);
    CHECK(f.book.best_bid() == std::nullopt);
    CHECK(f.book.best_ask() == Price{98});
    CHECK(f.book.remaining(OrderId{3}) == Quantity{4});
}

TEST(book_market_order_cancels_unfilled_remainder) {
    Fixture f;
    f.send(limit(1, Side::Sell, 5, 100));
    f.send(market(2, Side::Buy, 8));

    CHECK(only<Trade>(f.events).size() == 1);
    const auto cancels = only<OrderCancelled>(f.events);
    REQUIRE(cancels.size() == 1);
    CHECK(cancels[0].remaining == Quantity{3});
    CHECK(cancels[0].reason == CancelReason::MarketOrderNoLiquidity);
    CHECK(f.book.order_count() == 0);
}

TEST(book_ioc_never_rests) {
    Fixture f;
    f.send(limit(1, Side::Sell, 5, 100));
    f.send(limit(2, Side::Buy, 8, 100, TimeInForce::ImmediateOrCancel));

    CHECK(only<Trade>(f.events).size() == 1);
    CHECK(only<OrderCancelled>(f.events).at(0).reason == CancelReason::ImmediateOrCancelRemainder);
    CHECK(!f.book.contains(OrderId{2}));
}

TEST(book_fok_is_all_or_nothing) {
    Fixture f;
    f.send(limit(1, Side::Sell, 5, 100));
    f.send(limit(2, Side::Sell, 5, 101));

    f.send(limit(3, Side::Buy, 11, 101, TimeInForce::FillOrKill));
    CHECK(only<OrderRejected>(f.events).at(0).reason == RejectReason::FillOrKillUnfillable);
    CHECK(f.book.order_count() == 2);  // untouched

    f.send(limit(4, Side::Buy, 10, 101, TimeInForce::FillOrKill));
    CHECK(only<Trade>(f.events).size() == 2);
    CHECK(f.book.order_count() == 0);
}

TEST(book_cancel_removes_order_and_empty_level) {
    Fixture f;
    f.send(limit(1, Side::Buy, 10, 100));
    f.send(CancelOrder{OrderId{1}});

    const auto cancels = only<OrderCancelled>(f.events);
    REQUIRE(cancels.size() == 1);
    CHECK(cancels[0].remaining == Quantity{10});
    CHECK(f.book.level_count(Side::Buy) == 0);

    f.send(CancelOrder{OrderId{1}});
    CHECK(only<OrderRejected>(f.events).at(0).reason == RejectReason::UnknownOrder);
}

TEST(book_cancel_from_middle_of_queue) {
    Fixture f;
    f.send(limit(1, Side::Sell, 1, 100));
    f.send(limit(2, Side::Sell, 1, 100));
    f.send(limit(3, Side::Sell, 1, 100));
    f.send(CancelOrder{OrderId{2}});

    const auto lvl = f.book.depth(Side::Sell, 1);
    REQUIRE(lvl.size() == 1);
    CHECK(lvl[0] == LevelSnapshot{Price{100}, Quantity{2}, 2});

    f.send(limit(4, Side::Buy, 2, 100));
    const auto trades = only<Trade>(f.events);
    REQUIRE(trades.size() == 2);
    CHECK(trades[0].maker == OrderId{1});
    CHECK(trades[1].maker == OrderId{3});
}

TEST(book_modify_reduce_keeps_priority) {
    Fixture f;
    f.send(limit(1, Side::Sell, 10, 100));
    f.send(limit(2, Side::Sell, 10, 100));
    f.send(ModifyOrder{OrderId{1}, Price{100}, Quantity{4}});
    f.send(limit(3, Side::Buy, 4, 100));

    const auto trades = only<Trade>(f.events);
    REQUIRE(trades.size() == 1);
    CHECK(trades[0].maker == OrderId{1});
}

TEST(book_modify_increase_loses_priority) {
    Fixture f;
    f.send(limit(1, Side::Sell, 10, 100));
    f.send(limit(2, Side::Sell, 10, 100));
    f.send(ModifyOrder{OrderId{1}, Price{100}, Quantity{20}});
    f.send(limit(3, Side::Buy, 5, 100));

    CHECK(only<Trade>(f.events).at(0).maker == OrderId{2});
}

TEST(book_modify_to_crossing_price_trades) {
    Fixture f;
    f.send(limit(1, Side::Buy, 10, 99));
    f.send(limit(2, Side::Sell, 10, 101));
    f.send(ModifyOrder{OrderId{2}, Price{99}, Quantity{10}});

    CHECK(only<OrderModified>(f.events).size() == 1);
    const auto trades = only<Trade>(f.events);
    REQUIRE(trades.size() == 1);
    CHECK(trades[0].taker == OrderId{2});
    CHECK(f.book.order_count() == 0);
}

TEST(book_rejects_invalid_input) {
    Fixture f;
    CHECK(only<OrderRejected>(f.send(limit(1, Side::Buy, 0, 100))).at(0).reason == RejectReason::InvalidQuantity);
    CHECK(only<OrderRejected>(f.send(limit(1, Side::Buy, 1, 0))).at(0).reason == RejectReason::InvalidPrice);
    f.send(limit(1, Side::Buy, 1, 100));
    CHECK(only<OrderRejected>(f.send(limit(1, Side::Buy, 1, 100))).at(0).reason ==
          RejectReason::DuplicateOrderId);
}

TEST(book_rejects_when_capacity_exhausted) {
    OrderBook book(OrderBookConfig{.max_orders = 2});
    std::vector<Event> ev;
    book.submit(limit(1, Side::Buy, 1, 100), ev);
    book.submit(limit(2, Side::Buy, 1, 100), ev);
    ev.clear();
    book.submit(limit(3, Side::Buy, 1, 100), ev);
    CHECK(only<OrderRejected>(ev).at(0).reason == RejectReason::CapacityExhausted);

    // Aggressive IOC orders never rest, so they are still allowed.
    ev.clear();
    book.submit(limit(4, Side::Sell, 1, 100, TimeInForce::ImmediateOrCancel), ev);
    CHECK(only<Trade>(ev).size() == 1);
}

// Randomised invariant check: the book must never be crossed and aggregated
// level quantities must equal the sum of their orders' remaining quantities.
TEST(book_randomised_invariants_hold) {
    OrderBook book(OrderBookConfig{.max_orders = 4096});
    std::vector<Event> ev;
    std::mt19937_64 rng(42);
    std::uniform_int_distribution<int> action(0, 9);
    std::uniform_int_distribution<std::int64_t> px(90, 110);
    std::uniform_int_distribution<std::uint64_t> qty(1, 50);
    std::uint64_t next_id = 1;
    std::uint64_t traded_buy = 0;
    std::uint64_t traded_sell = 0;

    for (int i = 0; i < 50'000; ++i) {
        ev.clear();
        const int a = action(rng);
        const Side side = (rng() & 1U) != 0 ? Side::Buy : Side::Sell;
        if (a < 6) {
            book.submit(limit(next_id++, side, qty(rng), px(rng)), ev);
        } else if (a < 8 && next_id > 1) {
            book.cancel(CancelOrder{OrderId{1 + rng() % (next_id - 1)}}, ev);
        } else if (a < 9) {
            book.submit(market(next_id++, side, qty(rng)), ev);
        } else if (next_id > 1) {
            book.modify(ModifyOrder{OrderId{1 + rng() % (next_id - 1)}, Price{px(rng)}, Quantity{qty(rng)}}, ev);
        }
        for (const auto& t : only<Trade>(ev)) {
            (t.taker_side == Side::Buy ? traded_buy : traded_sell) += t.quantity.value();
        }

        const auto bid = book.best_bid();
        const auto ask = book.best_ask();
        if (bid && ask) {
            REQUIRE(*bid < *ask);
        }

        if (i % 1000 == 0) {
            std::uint64_t level_total = 0;
            std::size_t level_orders = 0;
            for (const Side s : {Side::Buy, Side::Sell}) {
                for (const auto& lvl : book.depth(s, SIZE_MAX)) {
                    level_total += lvl.quantity.value();
                    level_orders += lvl.order_count;
                }
            }
            std::uint64_t order_total = 0;
            for (std::uint64_t id = 1; id < next_id; ++id) {
                order_total += book.remaining(OrderId{id}).value_or(Quantity{0}).value();
            }
            REQUIRE(level_total == order_total);
            REQUIRE(level_orders == book.order_count());
        }
    }
    CHECK(traded_buy + traded_sell > 0);
    CHECK(book.order_count() <= 4096);
}
