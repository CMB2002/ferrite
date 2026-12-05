// ferrite-cli: interactive / scriptable front-end for the order book.
//
//   $ ferrite-cli < orders.txt
//   $ ferrite-cli --max-orders 1000

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <format>
#include <iostream>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#if __has_include(<unistd.h>)
#include <unistd.h>
#define FERRITE_HAS_ISATTY 1
#endif

#include "ferrite/order_book.hpp"
#include "ferrite/protocol.hpp"
#include "ferrite/version.hpp"

namespace {

constexpr std::string_view kHelp = R"(Commands:
  BUY  <id> <qty> <price|MKT> [GTC|IOC|FOK]   submit an order
  SELL <id> <qty> <price|MKT> [GTC|IOC|FOK]
  CANCEL <id>                                 cancel a resting order
  MODIFY <id> <qty> <price>                   cancel/replace
  BOOK [levels]                               print the book (default 5)
  HELP                                        show this text
  QUIT                                        exit
)";

constexpr std::string_view kUsage = R"(Usage: ferrite-cli [--max-orders N] [--help] [--version]

Reads commands from stdin and writes events to stdout.
)";

bool interactive() {
#ifdef FERRITE_HAS_ISATTY
    return ::isatty(STDIN_FILENO) == 1;
#else
    return false;
#endif
}

std::string upper(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return out;
}

void print_book(const ferrite::OrderBook& book, std::size_t levels) {
    using ferrite::Side;
    const auto asks = book.depth(Side::Sell, levels);
    const auto bids = book.depth(Side::Buy, levels);

    std::println("{:>12} {:>10} {:>6} | {:<10} {:<12} {:<6}", "BID QTY", "BID PX", "#", "ASK PX", "ASK QTY", "#");
    std::println("{:-<64}", "");
    const std::size_t rows = std::max(asks.size(), bids.size());
    for (std::size_t i = 0; i < rows; ++i) {
        std::string left = i < bids.size() ? std::format("{:>12} {:>10} {:>6}", bids[i].quantity.value(),
                                                         bids[i].price.value(), bids[i].order_count)
                                           : std::format("{:>30}", "");
        std::string right = i < asks.size() ? std::format("{:<10} {:<12} {:<6}", asks[i].price.value(),
                                                          asks[i].quantity.value(), asks[i].order_count)
                                            : std::string{};
        std::println("{} | {}", left, right);
    }
    if (const auto spread = book.spread()) {
        std::println("spread={} orders={}", spread->value(), book.order_count());
    } else {
        std::println("spread=n/a orders={}", book.order_count());
    }
}

int run(std::span<char*> args) {
    ferrite::OrderBookConfig config;

    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        if (arg == "--help" || arg == "-h") {
            std::print("{}\n{}", kUsage, kHelp);
            return EXIT_SUCCESS;
        }
        if (arg == "--version") {
            std::println("ferrite-cli {}", ferrite::kVersion);
            return EXIT_SUCCESS;
        }
        if (arg == "--max-orders" && i + 1 < args.size()) {
            const std::string_view value = args[++i];
            std::size_t n = 0;
            const auto [ptr, ec] = std::from_chars(value.data(), value.data() + value.size(), n);
            if (ec != std::errc{} || ptr != value.data() + value.size() || n == 0) {
                std::println(stderr, "error: --max-orders expects a positive integer");
                return EXIT_FAILURE;
            }
            config.max_orders = n;
            continue;
        }
        std::println(stderr, "error: unknown argument '{}'\n{}", arg, kUsage);
        return EXIT_FAILURE;
    }

    ferrite::OrderBook book(config);
    std::vector<ferrite::Event> events;
    events.reserve(64);

    const bool tty = interactive();
    if (tty) {
        std::println("ferrite {} — type HELP for commands", ferrite::kVersion);
    }

    std::string line;
    std::size_t line_no = 0;
    while (true) {
        if (tty) {
            std::print("> ");
            std::fflush(stdout);
        }
        if (!std::getline(std::cin, line)) {
            break;
        }
        ++line_no;

        const std::string_view trimmed = std::string_view(line).substr(0, line.find('#'));
        const auto first = trimmed.find_first_not_of(" \t\r");
        if (first == std::string_view::npos) {
            continue;
        }
        const std::string_view body = trimmed.substr(first);
        const std::string verb = upper(body.substr(0, body.find_first_of(" \t")));

        if (verb == "QUIT" || verb == "EXIT") {
            break;
        }
        if (verb == "HELP") {
            std::print("{}", kHelp);
            continue;
        }
        if (verb == "BOOK") {
            std::size_t levels = 5;
            if (const auto start = body.find_first_not_of(" \t", verb.size()); start != std::string_view::npos) {
                const auto arg = body.substr(start);
                std::from_chars(arg.data(), arg.data() + arg.size(), levels);
            }
            print_book(book, levels);
            continue;
        }

        const auto command = ferrite::protocol::parse_command(body);
        if (!command) {
            std::println(stderr, "line {}: {}", line_no, ferrite::protocol::to_string(command.error()));
            continue;
        }

        events.clear();
        book.apply(*command, events);
        for (const auto& event : events) {
            std::println("{}", ferrite::protocol::format_event(event));
        }
    }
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
