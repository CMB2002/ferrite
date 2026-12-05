#pragma once

#include <atomic>
#include <bit>
#include <concepts>
#include <cstddef>
#include <memory>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include "ferrite/types.hpp"

namespace ferrite {

/// Bounded, wait-free single-producer / single-consumer ring buffer.
///
/// * Exactly one thread may call try_push and exactly one may call try_pop.
/// * Indices grow monotonically and are masked, so a full ring uses every slot.
/// * Producer and consumer indices live on separate cache lines, and each side
///   keeps a cached copy of the other's index to avoid cross-core traffic on
///   the fast path.
template <typename T>
    requires std::is_nothrow_default_constructible_v<T> && std::is_nothrow_move_assignable_v<T>
class SpscQueue {
public:
    explicit SpscQueue(std::size_t capacity)
        : buffer_(validate(capacity) ? std::make_unique<T[]>(capacity) : nullptr),
          capacity_(capacity),
          mask_(capacity - 1) {}

    SpscQueue(const SpscQueue&) = delete;
    SpscQueue& operator=(const SpscQueue&) = delete;
    SpscQueue(SpscQueue&&) = delete;
    SpscQueue& operator=(SpscQueue&&) = delete;
    ~SpscQueue() = default;

    /// Producer side. Returns false if the queue is full.
    template <typename U>
        requires std::assignable_from<T&, U&&>
    [[nodiscard]] bool try_push(U&& value) noexcept(std::is_nothrow_assignable_v<T&, U&&>) {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        if (tail - producer_cached_head_ == capacity_) {
            producer_cached_head_ = head_.load(std::memory_order_acquire);
            if (tail - producer_cached_head_ == capacity_) {
                return false;
            }
        }
        buffer_[tail & mask_] = std::forward<U>(value);
        tail_.store(tail + 1, std::memory_order_release);
        return true;
    }

    /// Consumer side. Returns std::nullopt if the queue is empty.
    [[nodiscard]] std::optional<T> try_pop() noexcept(std::is_nothrow_move_constructible_v<T>) {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        if (head == consumer_cached_tail_) {
            consumer_cached_tail_ = tail_.load(std::memory_order_acquire);
            if (head == consumer_cached_tail_) {
                return std::nullopt;
            }
        }
        std::optional<T> value{std::move(buffer_[head & mask_])};
        head_.store(head + 1, std::memory_order_release);
        return value;
    }

    /// Approximate size; exact only when called from a quiescent state.
    [[nodiscard]] std::size_t size_approx() const noexcept {
        const std::size_t tail = tail_.load(std::memory_order_acquire);
        const std::size_t head = head_.load(std::memory_order_acquire);
        return tail - head;
    }

    [[nodiscard]] bool empty_approx() const noexcept { return size_approx() == 0; }
    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }

private:
    static bool validate(std::size_t capacity) {
        if (capacity < 2 || !std::has_single_bit(capacity)) {
            throw std::invalid_argument("SpscQueue capacity must be a power of two >= 2");
        }
        return true;
    }

    std::unique_ptr<T[]> buffer_;
    std::size_t capacity_;
    std::size_t mask_;

    alignas(kCacheLineSize) std::atomic<std::size_t> head_{0};
    std::size_t consumer_cached_tail_{0};

    alignas(kCacheLineSize) std::atomic<std::size_t> tail_{0};
    std::size_t producer_cached_head_{0};
};

}  // namespace ferrite
