#include "ferrite/order_book.hpp"

#include <algorithm>
#include <cassert>
#include <type_traits>

namespace ferrite {

namespace {

constexpr Quantity kZero{0};

}  // namespace

OrderBook::OrderBook(OrderBookConfig config) : pool_(config.max_orders) {
    index_.reserve(config.max_orders);
}

void OrderBook::apply(const Command& command, std::vector<Event>& events) {
    std::visit(Overloaded{
                   [&](const NewOrder& c) { submit(c, events); },
                   [&](const CancelOrder& c) { cancel(c, events); },
                   [&](const ModifyOrder& c) { modify(c, events); },
               },
               command);
}

void OrderBook::submit(const NewOrder& order, std::vector<Event>& events) {
    const auto reject = [&](RejectReason reason) { events.emplace_back(OrderRejected{order.id, reason}); };

    if (order.quantity == kZero) {
        return reject(RejectReason::InvalidQuantity);
    }
    if (order.type == OrderType::Limit && order.price.value() <= 0) {
        return reject(RejectReason::InvalidPrice);
    }
    if (index_.contains(order.id)) {
        return reject(RejectReason::DuplicateOrderId);
    }
    const bool may_rest = order.type == OrderType::Limit && order.tif == TimeInForce::GoodTillCancel;
    if (may_rest && pool_.full()) {
        return reject(RejectReason::CapacityExhausted);
    }
    if (order.tif == TimeInForce::FillOrKill) {
        const bool fillable = order.side == Side::Buy ? can_fill(asks_, order) : can_fill(bids_, order);
        if (!fillable) {
            return reject(RejectReason::FillOrKillUnfillable);
        }
    }

    events.emplace_back(OrderAccepted{order.id, order.side, order.price, order.quantity});
    execute(order, events);
}

void OrderBook::cancel(const CancelOrder& request, std::vector<Event>& events) {
    const auto it = index_.find(request.id);
    if (it == index_.end()) {
        events.emplace_back(OrderRejected{request.id, RejectReason::UnknownOrder});
        return;
    }
    RestingOrder* order = it->second;
    events.emplace_back(OrderCancelled{order->id, order->remaining, CancelReason::UserRequested});
    unlink(order);
    pool_.release(order);
}

void OrderBook::modify(const ModifyOrder& request, std::vector<Event>& events) {
    const auto it = index_.find(request.id);
    if (it == index_.end()) {
        events.emplace_back(OrderRejected{request.id, RejectReason::UnknownOrder});
        return;
    }
    if (request.quantity == kZero) {
        events.emplace_back(OrderRejected{request.id, RejectReason::InvalidQuantity});
        return;
    }
    if (request.price.value() <= 0) {
        events.emplace_back(OrderRejected{request.id, RejectReason::InvalidPrice});
        return;
    }

    RestingOrder* order = it->second;

    // In-place reduction keeps queue position.
    if (request.price == order->price && request.quantity <= order->remaining) {
        order->level->total -= order->remaining - request.quantity;
        order->remaining = request.quantity;
        events.emplace_back(OrderModified{request.id, request.price, request.quantity});
        return;
    }

    // Otherwise cancel/replace: lose priority and re-enter as an aggressor.
    const NewOrder replacement{
        .id = order->id,
        .side = order->side,
        .type = OrderType::Limit,
        .tif = TimeInForce::GoodTillCancel,
        .price = request.price,
        .quantity = request.quantity,
    };
    unlink(order);
    pool_.release(order);
    events.emplace_back(OrderModified{request.id, request.price, request.quantity});
    execute(replacement, events);
}

void OrderBook::execute(const NewOrder& order, std::vector<Event>& events) {
    const Quantity remaining = order.side == Side::Buy ? match(asks_, order, events) : match(bids_, order, events);
    if (remaining == kZero) {
        return;
    }
    if (order.type == OrderType::Market) {
        events.emplace_back(OrderCancelled{order.id, remaining, CancelReason::MarketOrderNoLiquidity});
    } else if (order.tif == TimeInForce::GoodTillCancel) {
        rest(order, remaining);
    } else {
        events.emplace_back(OrderCancelled{order.id, remaining, CancelReason::ImmediateOrCancelRemainder});
    }
}

bool OrderBook::crosses(const NewOrder& taker, Price level_price) noexcept {
    if (taker.type == OrderType::Market) {
        return true;
    }
    return taker.side == Side::Buy ? level_price <= taker.price : level_price >= taker.price;
}

template <typename Levels>
Quantity OrderBook::match(Levels& levels, const NewOrder& taker, std::vector<Event>& events) {
    Quantity remaining = taker.quantity;

    while (remaining > kZero && !levels.empty()) {
        auto level_it = levels.begin();
        Level& level = level_it->second;
        if (!crosses(taker, level.price)) {
            break;
        }

        while (remaining > kZero && level.head != nullptr) {
            RestingOrder* maker = level.head;
            const Quantity fill = std::min(remaining, maker->remaining);

            events.emplace_back(Trade{maker->id, taker.id, taker.side, level.price, fill});
            remaining -= fill;
            maker->remaining -= fill;
            level.total -= fill;

            if (maker->remaining == kZero) {
                level.head = maker->next;
                if (level.head != nullptr) {
                    level.head->prev = nullptr;
                } else {
                    level.tail = nullptr;
                }
                --level.count;
                index_.erase(maker->id);
                pool_.release(maker);
            }
        }

        if (level.head == nullptr) {
            levels.erase(level_it);
        }
    }
    return remaining;
}

template <typename Levels>
bool OrderBook::can_fill(const Levels& levels, const NewOrder& taker) const noexcept {
    Quantity available{0};
    for (const auto& [price, level] : levels) {
        if (!crosses(taker, price)) {
            break;
        }
        available += level.total;
        if (available >= taker.quantity) {
            return true;
        }
    }
    return false;
}

void OrderBook::rest(const NewOrder& order, Quantity remaining) {
    RestingOrder* resting = pool_.acquire(RestingOrder{
        .id = order.id,
        .side = order.side,
        .price = order.price,
        .remaining = remaining,
        .prev = nullptr,
        .next = nullptr,
        .level = nullptr,
    });
    // Capacity was checked before acceptance, and modify() frees a slot first.
    assert(resting != nullptr);

    auto insert_into = [&](auto& levels) -> Level& {
        return levels.try_emplace(order.price, Level{.price = order.price}).first->second;
    };
    Level& level = order.side == Side::Buy ? insert_into(bids_) : insert_into(asks_);

    resting->level = &level;
    resting->prev = level.tail;
    if (level.tail != nullptr) {
        level.tail->next = resting;
    } else {
        level.head = resting;
    }
    level.tail = resting;
    level.total += remaining;
    ++level.count;

    index_.emplace(order.id, resting);
}

void OrderBook::unlink(RestingOrder* order) noexcept {
    Level* level = order->level;

    if (order->prev != nullptr) {
        order->prev->next = order->next;
    } else {
        level->head = order->next;
    }
    if (order->next != nullptr) {
        order->next->prev = order->prev;
    } else {
        level->tail = order->prev;
    }
    level->total -= order->remaining;
    --level->count;

    index_.erase(order->id);

    if (level->count == 0) {
        if (order->side == Side::Buy) {
            bids_.erase(level->price);
        } else {
            asks_.erase(level->price);
        }
    }
}

std::optional<Price> OrderBook::best_bid() const noexcept {
    if (bids_.empty()) {
        return std::nullopt;
    }
    return bids_.begin()->first;
}

std::optional<Price> OrderBook::best_ask() const noexcept {
    if (asks_.empty()) {
        return std::nullopt;
    }
    return asks_.begin()->first;
}

std::optional<Price> OrderBook::spread() const noexcept {
    const auto bid = best_bid();
    const auto ask = best_ask();
    if (!bid || !ask) {
        return std::nullopt;
    }
    return Price{ask->value() - bid->value()};
}

std::vector<LevelSnapshot> OrderBook::depth(Side side, std::size_t max_levels) const {
    std::vector<LevelSnapshot> out;
    auto collect = [&](const auto& levels) {
        out.reserve(std::min(max_levels, levels.size()));
        for (const auto& [price, level] : levels) {
            if (out.size() == max_levels) {
                break;
            }
            out.push_back(LevelSnapshot{price, level.total, level.count});
        }
    };
    if (side == Side::Buy) {
        collect(bids_);
    } else {
        collect(asks_);
    }
    return out;
}

std::size_t OrderBook::level_count(Side side) const noexcept {
    return side == Side::Buy ? bids_.size() : asks_.size();
}

std::optional<Quantity> OrderBook::remaining(OrderId id) const noexcept {
    const auto it = index_.find(id);
    if (it == index_.end()) {
        return std::nullopt;
    }
    return it->second->remaining;
}

}  // namespace ferrite
