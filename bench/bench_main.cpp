// ferrite-bench: throughput and tail-latency benchmarks.
//
//   $ ferrite-bench [num_commands]

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <print>
#include <random>
#include <span>
#include <string_view>
#include <thread>
#include <vector>

#include "ferrite/engine.hpp"
#include "ferrite/order_book.hpp"

namespace {

using Clock = std::chrono::steady_clock;
using ferrite::Command;
using ferrite::Event;

/// Realistic-ish order flow: clustered around a mid price, with cancels
/// targeting recently placed orders (as market makers do).
std::vector<Command> generate_workload(std::size_t count, std::uint64_t seed) {
    using namespace ferrite;
    std::mt19937_64 rng(seed);
    std::uniform_int_distribution<int> action(0, 99);
    std::normal_distribution<double> offset(0.0, 8.0);
    std::uniform_int_distribution<std::uint64_t> qty(1, 100);
    constexpr std::int64_t kMid = 10'000;

    std::vector<Command> out;
    out.reserve(count);
    std::vector<std::uint64_t> live;
    live.reserve(count);
    std::uint64_t next_id = 1;

    while (out.size() < count) {
        const int a = action(rng);
        const Side side = (rng() & 1U) != 0 ? Side::Buy : Side::Sell;
        if (a < 55 || live.empty()) {
            // Passive-biased limit orders: buys below mid, sells above.
            const auto delta = static_cast<std::int64_t>(std::abs(offset(rng)));
            const std::int64_t px = side == Side::Buy ? kMid - delta + 2 : kMid + delta - 2;
            out.emplace_back(NewOrder{.id = OrderId{next_id},
                                      .side = side,
                                      .price = Price{px},
                                      .quantity = Quantity{qty(rng)}});
            live.push_back(next_id++);
        } else if (a < 90) {
            const std::size_t window = std::min<std::size_t>(live.size(), 64);
            const std::size_t idx = live.size() - 1 - (rng() % window);
            out.emplace_back(CancelOrder{OrderId{live[idx]}});
            live[idx] = live.back();
            live.pop_back();
        } else if (a < 95) {
            out.emplace_back(NewOrder{.id = OrderId{next_id++},
                                      .side = side,
                                      .type = OrderType::Market,
                                      .tif = TimeInForce::ImmediateOrCancel,
                                      .quantity = Quantity{qty(rng)}});
        } else {
            const std::size_t idx = rng() % live.size();
            out.emplace_back(ModifyOrder{OrderId{live[idx]}, Price{kMid + (side == Side::Buy ? -3 : 3)},
                                         Quantity{qty(rng)}});
        }
    }
    return out;
}

struct Percentiles {
    std::uint64_t p50, p90, p99, p999, max;
};

Percentiles percentiles(std::vector<std::uint64_t>& samples) {
    std::ranges::sort(samples);
    const auto at = [&](double q) {
        return samples[std::min(samples.size() - 1, static_cast<std::size_t>(q * static_cast<double>(samples.size())))];
    };
    return {at(0.50), at(0.90), at(0.99), at(0.999), samples.back()};
}

void bench_book_throughput(const std::vector<Command>& workload) {
    ferrite::OrderBook book(ferrite::OrderBookConfig{.max_orders = workload.size()});
    std::vector<Event> events;
    events.reserve(1024);
    std::size_t total_events = 0;

    const auto start = Clock::now();
    for (const auto& cmd : workload) {
        events.clear();
        book.apply(cmd, events);
        total_events += events.size();
    }
    const auto elapsed = std::chrono::duration<double>(Clock::now() - start).count();

    std::println("order book (single thread)");
    std::println("  commands   : {}", workload.size());
    std::println("  events     : {}", total_events);
    std::println("  elapsed    : {:.3f} s", elapsed);
    std::println("  throughput : {:.2f} M cmds/s", static_cast<double>(workload.size()) / elapsed / 1e6);
    std::println("  resting    : {} orders across {} bid / {} ask levels\n", book.order_count(),
                 book.level_count(ferrite::Side::Buy), book.level_count(ferrite::Side::Sell));
}

void bench_book_latency(const std::vector<Command>& workload) {
    ferrite::OrderBook book(ferrite::OrderBookConfig{.max_orders = workload.size()});
    std::vector<Event> events;
    events.reserve(1024);
    std::vector<std::uint64_t> samples;
    samples.reserve(workload.size());

    for (const auto& cmd : workload) {
        events.clear();
        const auto t0 = Clock::now();
        book.apply(cmd, events);
        const auto t1 = Clock::now();
        samples.push_back(static_cast<std::uint64_t>(std::chrono::nanoseconds(t1 - t0).count()));
    }
    const auto p = percentiles(samples);
    std::println("order book latency per command (includes clock overhead)");
    std::println("  p50={} ns  p90={} ns  p99={} ns  p99.9={} ns  max={} ns\n", p.p50, p.p90, p.p99, p.p999, p.max);
}

void bench_engine_pipeline(const std::vector<Command>& workload) {
    ferrite::MatchingEngine engine(ferrite::EngineConfig{
        .command_queue_capacity = 1U << 16U,
        .event_queue_capacity = 1U << 20U,
        .book = {.max_orders = workload.size()},
    });
    engine.start();

    std::size_t events = 0;
    const auto start = Clock::now();
    std::jthread producer([&] {
        for (const auto& cmd : workload) {
            while (!engine.submit(cmd)) {
                std::this_thread::yield();
            }
        }
    });
    while (engine.commands_processed() < workload.size() || engine.poll().has_value()) {
        while (engine.poll()) {
            ++events;
        }
    }
    const auto elapsed = std::chrono::duration<double>(Clock::now() - start).count();
    producer.join();
    engine.stop();

    std::println("matching engine pipeline (producer -> engine -> consumer, 3 threads)");
    std::println("  events     : {}", events);
    std::println("  elapsed    : {:.3f} s", elapsed);
    std::println("  throughput : {:.2f} M cmds/s", static_cast<double>(workload.size()) / elapsed / 1e6);
}

int run(std::span<char*> args) {
    std::size_t count = 2'000'000;
    if (args.size() > 1) {
        const std::string_view arg = args[1];
        const auto [ptr, ec] = std::from_chars(arg.data(), arg.data() + arg.size(), count);
        if (ec != std::errc{} || ptr != arg.data() + arg.size() || count == 0) {
            std::println(stderr, "usage: ferrite-bench [num_commands]");
            return EXIT_FAILURE;
        }
    }

    std::println("generating {} commands...\n", count);
    const auto workload = generate_workload(count, 0xF3221E);

    bench_book_throughput(workload);
    bench_book_latency(workload);
    bench_engine_pipeline(workload);
    return EXIT_SUCCESS;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        return run(std::span<char*>(argv, static_cast<std::size_t>(argc)));
    } catch (const std::exception& e) {
        std::println(stderr, "fatal: {}", e.what());
        return EXIT_FAILURE;
    }
}
