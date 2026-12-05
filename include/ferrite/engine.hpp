#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stop_token>
#include <thread>
#include <vector>

#include "ferrite/messages.hpp"
#include "ferrite/order_book.hpp"
#include "ferrite/spsc_queue.hpp"

namespace ferrite {

struct EngineConfig {
    std::size_t command_queue_capacity{1U << 16U};  ///< Must be a power of two.
    std::size_t event_queue_capacity{1U << 18U};    ///< Must be a power of two.
    OrderBookConfig book{};
};

/// Runs an OrderBook on a dedicated thread, fed by a lock-free inbound command
/// queue and publishing to a lock-free outbound event queue.
///
/// Threading contract:
///   * submit() is called from exactly one producer thread.
///   * poll() is called from exactly one consumer thread.
///   * book() may only be inspected while the engine is stopped.
class MatchingEngine {
public:
    explicit MatchingEngine(EngineConfig config = {});

    MatchingEngine(const MatchingEngine&) = delete;
    MatchingEngine& operator=(const MatchingEngine&) = delete;
    MatchingEngine(MatchingEngine&&) = delete;
    MatchingEngine& operator=(MatchingEngine&&) = delete;
    ~MatchingEngine();

    /// Starts the matching thread. No-op if already running.
    void start();

    /// Requests the matching thread to stop and joins it. Idempotent.
    void stop();

    /// Enqueues a command. Returns false on back-pressure (queue full).
    [[nodiscard]] bool submit(const Command& command) noexcept;

    /// Dequeues the next event, if any.
    [[nodiscard]] std::optional<Event> poll() noexcept;

    [[nodiscard]] bool running() const noexcept { return worker_.joinable(); }
    [[nodiscard]] std::uint64_t commands_processed() const noexcept {
        return processed_.load(std::memory_order_acquire);
    }

    [[nodiscard]] const OrderBook& book() const noexcept { return book_; }

private:
    void run(const std::stop_token& stop);

    OrderBook book_;
    SpscQueue<Command> commands_;
    SpscQueue<Event> events_;
    std::vector<Event> scratch_;
    std::atomic<std::uint64_t> processed_{0};
    std::jthread worker_;  // Declared last: joins before the members it uses die.
};

}  // namespace ferrite
