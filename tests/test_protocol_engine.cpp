#include <chrono>
#include <cstdint>
#include <thread>
#include <variant>
#include <vector>

#include "ferrite/engine.hpp"
#include "ferrite/protocol.hpp"
#include "test_framework.hpp"

using namespace ferrite;
using protocol::ParseError;
using protocol::parse_command;

// ------------------------------------------------------------ protocol

TEST(protocol_parses_limit_order_with_default_tif) {
    const auto cmd = parse_command("buy 7 100 2500");
    REQUIRE(cmd.has_value());
    const auto* order = std::get_if<NewOrder>(&*cmd);
    REQUIRE(order != nullptr);
    CHECK(order->id == OrderId{7});
    CHECK(order->side == Side::Buy);
    CHECK(order->type == OrderType::Limit);
    CHECK(order->tif == TimeInForce::GoodTillCancel);
    CHECK(order->price == Price{2500});
    CHECK(order->quantity == Quantity{100});
}

TEST(protocol_parses_market_and_tif) {
    const auto mkt = parse_command("  SELL 1 5 MKT  ");
    REQUIRE(mkt.has_value());
    CHECK(std::get<NewOrder>(*mkt).type == OrderType::Market);

    const auto fok = parse_command("SELL 2 5 100 fok");
    REQUIRE(fok.has_value());
    CHECK(std::get<NewOrder>(*fok).tif == TimeInForce::FillOrKill);
}

TEST(protocol_parses_cancel_and_modify) {
    CHECK(parse_command("CANCEL 9") == Command{CancelOrder{OrderId{9}}});
    CHECK(parse_command("MODIFY 9 50 101") == Command{ModifyOrder{OrderId{9}, Price{101}, Quantity{50}}});
}

TEST(protocol_reports_errors) {
    CHECK(parse_command("").error() == ParseError::Empty);
    CHECK(parse_command("HOLD 1").error() == ParseError::UnknownVerb);
    CHECK(parse_command("BUY 1 10").error() == ParseError::MissingArgument);
    CHECK(parse_command("BUY x 10 100").error() == ParseError::InvalidNumber);
    CHECK(parse_command("BUY 1 -10 100").error() == ParseError::InvalidNumber);
    CHECK(parse_command("BUY 1 10 100 DAY").error() == ParseError::InvalidTimeInForce);
    CHECK(parse_command("CANCEL 1 2").error() == ParseError::TooManyArguments);
    CHECK(parse_command("a b c d e f g h").error() == ParseError::TooManyArguments);
}

TEST(protocol_formats_events) {
    const auto s = protocol::format_event(Trade{OrderId{1}, OrderId{2}, Side::Sell, Price{100}, Quantity{5}});
    CHECK(s.contains("maker=1"));
    CHECK(s.contains("aggressor=SELL"));
    CHECK(s.contains("qty=5"));
}

// ------------------------------------------------------------ engine

TEST(engine_processes_commands_on_worker_thread) {
    MatchingEngine engine(EngineConfig{.command_queue_capacity = 1024,
                                       .event_queue_capacity = 4096,
                                       .book = {.max_orders = 1024}});
    engine.start();
    CHECK(engine.running());

    constexpr std::uint64_t kPairs = 200;
    for (std::uint64_t i = 0; i < kPairs; ++i) {
        const auto sell = NewOrder{.id = OrderId{i * 2 + 1},
                                   .side = Side::Sell,
                                   .price = Price{100},
                                   .quantity = Quantity{1}};
        const auto buy = NewOrder{.id = OrderId{i * 2 + 2},
                                  .side = Side::Buy,
                                  .price = Price{100},
                                  .quantity = Quantity{1}};
        while (!engine.submit(sell)) {
        }
        while (!engine.submit(buy)) {
        }
    }

    std::uint64_t trades = 0;
    std::uint64_t accepted = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while ((trades < kPairs || accepted < kPairs * 2) && std::chrono::steady_clock::now() < deadline) {
        if (const auto ev = engine.poll()) {
            trades += std::holds_alternative<Trade>(*ev) ? 1 : 0;
            accepted += std::holds_alternative<OrderAccepted>(*ev) ? 1 : 0;
        }
    }
    engine.stop();

    CHECK(trades == kPairs);
    CHECK(accepted == kPairs * 2);
    CHECK(engine.commands_processed() == kPairs * 2);
    CHECK(!engine.running());
    CHECK(engine.book().order_count() == 0);
}

TEST(engine_start_stop_is_idempotent) {
    MatchingEngine engine(EngineConfig{.command_queue_capacity = 16, .event_queue_capacity = 16, .book = {.max_orders = 16}});
    engine.stop();
    engine.start();
    engine.start();
    engine.stop();
    engine.stop();
    CHECK(!engine.running());
}
