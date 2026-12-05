#include "ferrite/engine.hpp"

#include <utility>

namespace ferrite {

namespace {

inline void cpu_relax() noexcept {
#if defined(__x86_64__) || defined(_M_X64)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    asm volatile("yield" ::: "memory");
#endif
}

/// Spin briefly for latency, then yield so an idle engine does not burn a core
/// at 100% when the host is oversubscribed.
class Backoff {
public:
    void pause() noexcept {
        if (spins_ < kSpinLimit) {
            ++spins_;
            cpu_relax();
        } else {
            std::this_thread::yield();
        }
    }
    void reset() noexcept { spins_ = 0; }

private:
    static constexpr unsigned kSpinLimit = 256;
    unsigned spins_{0};
};

}  // namespace

MatchingEngine::MatchingEngine(EngineConfig config)
    : book_(config.book),
      commands_(config.command_queue_capacity),
      events_(config.event_queue_capacity) {
    scratch_.reserve(256);
}

MatchingEngine::~MatchingEngine() { stop(); }

void MatchingEngine::start() {
    if (worker_.joinable()) {
        return;
    }
    worker_ = std::jthread([this](const std::stop_token& stop) { run(stop); });
}

void MatchingEngine::stop() {
    if (!worker_.joinable()) {
        return;
    }
    worker_.request_stop();
    worker_.join();
}

bool MatchingEngine::submit(const Command& command) noexcept { return commands_.try_push(command); }

std::optional<Event> MatchingEngine::poll() noexcept { return events_.try_pop(); }

void MatchingEngine::run(const std::stop_token& stop) {
    Backoff backoff;
    while (!stop.stop_requested()) {
        auto command = commands_.try_pop();
        if (!command) {
            backoff.pause();
            continue;
        }
        backoff.reset();

        scratch_.clear();
        book_.apply(*command, scratch_);

        for (Event& event : scratch_) {
            while (!events_.try_push(std::move(event))) {
                if (stop.stop_requested()) {
                    return;
                }
                backoff.pause();
            }
            backoff.reset();
        }
        processed_.fetch_add(1, std::memory_order_release);
    }
}

}  // namespace ferrite
