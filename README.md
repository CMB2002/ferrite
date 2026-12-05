# Ferrite

A low-latency **limit order book matching engine** written in modern C++23.

Ferrite runs a price-time priority order book behind lock-free queues on its own
thread. It does not allocate on the order path, and it builds cleanly under
`-Werror` with ASan, UBSan and TSan.

```
order book (single thread)          13.2 M cmds/s   p50 42 ns   p99 541 ns
matching engine (3-thread pipeline)  5.4 M cmds/s
```
<sub>Apple M-series, `-O3`, 2M-command mixed workload (`ferrite-bench`). Latency numbers include `steady_clock` overhead.</sub>

---

## Features

| Area | Details |
|---|---|
| **Order types** | Limit, Market |
| **Time-in-force** | GTC, IOC, FOK (FOK checks liquidity before it touches the book) |
| **Operations** | Submit, cancel, modify (reducing size keeps queue priority, any other change loses it) |
| **Matching** | Strict price-time priority. Fills execute at the maker's price, so aggressive orders get the better price. |
| **Validation** | Rejects duplicate IDs, zero quantity, bad prices, unknown orders, and orders beyond capacity |
| **Concurrency** | `MatchingEngine` runs the book on a `std::jthread` that reads commands from a wait-free SPSC queue and writes events to another |
| **Tooling** | CMake presets, sanitizer builds, LTO, install/export package, clang-format, clang-tidy, GitHub Actions matrix |

## Architecture

```
            ┌────────────────┐   SpscQueue<Command>   ┌───────────────────────┐   SpscQueue<Event>   ┌──────────────┐
 producer → │ submit(Command)│ ─────────────────────▶ │  matching thread      │ ───────────────────▶ │ poll() Event │ → consumer
            └────────────────┘   wait-free, bounded   │  OrderBook::apply()   │   wait-free, bounded └──────────────┘
                                                      └──────────┬────────────┘
                                                                 │
                       ┌─────────────────────────────────────────┴──────────────────────────────────────┐
                       │ bids: std::map<Price, Level, greater>     asks: std::map<Price, Level, less>   │
                       │ Level = intrusive FIFO of RestingOrder (O(1) unlink, address-stable nodes)     │
                       │ index: unordered_map<OrderId, RestingOrder*>  (O(1) cancel / modify)           │
                       │ ObjectPool<RestingOrder>: one up-front allocation, intrusive free list         │
                       └────────────────────────────────────────────────────────────────────────────────┘
```

### Complexity

| Operation | Cost |
|---|---|
| Add at an existing level / cancel / reduce | O(1) amortised |
| Add at a new level | O(log L), where L is the number of price levels |
| Match | O(F + log L), where F is the number of fills |
| Best bid / ask | O(1) |

## C++ techniques on display

- **Strong typedefs** (`StrongType<Tag, Rep, Arithmetic>`): `Price`, `Quantity` and `OrderId` cannot be mixed up. Arithmetic is opt-in per tag through `requires` clauses, and `static_assert` proves the wrappers add no overhead.
- **Concepts and constraints** on container templates (`requires std::is_trivially_destructible_v<T>`, `std::assignable_from`).
- **`std::variant` and the overload pattern** for commands and events. Dispatch is checked at compile time with no virtual calls.
- **`std::expected`** for parsing that can fail without exceptions (`protocol::parse_command`).
- **Lock-free SPSC ring buffer**: indices grow monotonically and are masked; acquire/release ordering; each side caches the other's index; the hot atomics are padded to the cache line (128 B on Apple Silicon, 64 B elsewhere).
- **Custom memory management**: a fixed-capacity `ObjectPool` built on a union slot and `std::construct_at`/`std::destroy_at`, so allocation latency is predictable.
- **Intrusive data structures**: doubly-linked FIFOs inside address-stable `std::map` nodes.
- **RAII threading**: `std::jthread` + `std::stop_token`. The worker is declared last so it joins before the members it uses are destroyed.
- **Spin-then-yield backoff** with an architecture-specific `pause`/`yield` instruction.
- **C++20/23 library**: `std::format`, `std::print`, `std::span`, `std::from_chars`, designated initialisers, `<=>`, `[[likely]]`.
- **Rule of five** is followed throughout; types that own resources are non-copyable and non-movable where moving would be unsafe.

## Build

Requirements: a C++23 compiler (GCC 14+, Clang 18+, Apple Clang 16+), CMake ≥ 3.25 and Ninja.

```bash
cmake --preset release && cmake --build --preset release && ctest --preset release
```

| Preset | Purpose |
|---|---|
| `debug` | `-O0 -g` |
| `release` | `-O3` + LTO |
| `asan` | AddressSanitizer + UndefinedBehaviorSanitizer |
| `tsan` | ThreadSanitizer |

There is also a Makefile that uses the same flags, for machines without CMake:

```bash
make test               # release build + unit tests
make MODE=asan test     # ASan + UBSan
make MODE=tsan test     # TSan
make bench
```

## Usage

### CLI

```bash
./build/release/ferrite-cli < examples/session.txt
```

```
ACCEPTED  id=1 side=SELL px=101 qty=10
ACCEPTED  id=3 side=BUY px=101 qty=4
TRADE     maker=1 taker=3 aggressor=BUY px=101 qty=4
     BID QTY     BID PX      # | ASK PX     ASK QTY      #
----------------------------------------------------------------
                               | 101        6            1
                               | 102        5            1
```

Protocol (verbs are case-insensitive, `#` starts a comment):

```text
BUY  <id> <qty> <price|MKT> [GTC|IOC|FOK]
SELL <id> <qty> <price|MKT> [GTC|IOC|FOK]
CANCEL <id>
MODIFY <id> <qty> <price>
BOOK [levels]
```

### Library

```cpp
#include <ferrite/order_book.hpp>

ferrite::OrderBook book({.max_orders = 100'000});
std::vector<ferrite::Event> events;

book.submit({.id = ferrite::OrderId{1}, .side = ferrite::Side::Sell,
             .price = ferrite::Price{101}, .quantity = ferrite::Quantity{10}}, events);
```

Consume it from another CMake project:

```cmake
find_package(ferrite 1.0 REQUIRED)
target_link_libraries(app PRIVATE ferrite::ferrite)
```

## Testing

There are 29 tests in total. They cover unit tests for each primitive, matching-rule scenarios (priority, sweeps, IOC, FOK, modify semantics, capacity), a 2M-message concurrent SPSC ordering test, an end-to-end engine test, and a **randomised invariant test**. The randomised test runs 50k mixed operations and checks that the book is never crossed and that the aggregated level quantities always equal the sum of the resting orders.

The test harness lives in the repo and has no dependencies, so the suite builds on air-gapped CI runners. Its macros mirror Catch2/GoogleTest.

## Project layout

```
include/ferrite/   public headers (types, messages, pool, queue, book, engine, protocol)
src/               library implementation
apps/cli/          interactive / scriptable front-end
bench/             throughput + latency benchmarks
tests/             unit, scenario, concurrency and property tests
cmake/             warnings, sanitizers, package config, smoke test
examples/          sample CLI session
```

## Roadmap

- Swap `std::map` for a flat price-indexed array when the tick band is bounded
- Replace `std::unordered_map` with an open-addressing hash map
- Self-trade prevention, stop orders, multi-instrument routing
- Binary wire protocol plus a journal for deterministic replay

## License

MIT. See [LICENSE](LICENSE).
