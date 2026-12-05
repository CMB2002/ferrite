#include "ferrite/protocol.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <format>
#include <optional>

namespace ferrite::protocol {

namespace {

constexpr std::size_t kMaxTokens = 6;

struct Tokens {
    std::array<std::string_view, kMaxTokens> items{};
    std::size_t count{0};
    bool overflow{false};
};

[[nodiscard]] constexpr bool is_space(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

[[nodiscard]] Tokens tokenize(std::string_view line) noexcept {
    Tokens tokens;
    std::size_t pos = 0;
    while (pos < line.size()) {
        while (pos < line.size() && is_space(line[pos])) {
            ++pos;
        }
        if (pos == line.size()) {
            break;
        }
        const std::size_t start = pos;
        while (pos < line.size() && !is_space(line[pos])) {
            ++pos;
        }
        if (tokens.count == kMaxTokens) {
            tokens.overflow = true;
            break;
        }
        tokens.items[tokens.count++] = line.substr(start, pos - start);
    }
    return tokens;
}

[[nodiscard]] bool iequals(std::string_view a, std::string_view b) noexcept {
    return std::ranges::equal(a, b, [](char x, char y) {
        return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
    });
}

template <typename Int>
[[nodiscard]] std::optional<Int> parse_int(std::string_view text) noexcept {
    Int value{};
    const auto* first = text.data();
    const auto* last = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(first, last, value);
    if (ec != std::errc{} || ptr != last) {
        return std::nullopt;
    }
    return value;
}

[[nodiscard]] std::optional<TimeInForce> parse_tif(std::string_view text) noexcept {
    if (iequals(text, "GTC")) return TimeInForce::GoodTillCancel;
    if (iequals(text, "IOC")) return TimeInForce::ImmediateOrCancel;
    if (iequals(text, "FOK")) return TimeInForce::FillOrKill;
    return std::nullopt;
}

using Result = std::expected<Command, ParseError>;

[[nodiscard]] Result parse_new_order(Side side, const Tokens& t) {
    if (t.count < 4) return std::unexpected(ParseError::MissingArgument);
    if (t.count > 5) return std::unexpected(ParseError::TooManyArguments);

    const auto id = parse_int<std::uint64_t>(t.items[1]);
    const auto qty = parse_int<std::uint64_t>(t.items[2]);
    if (!id || !qty) return std::unexpected(ParseError::InvalidNumber);

    NewOrder order{.id = OrderId{*id}, .side = side, .quantity = Quantity{*qty}};

    if (iequals(t.items[3], "MKT")) {
        order.type = OrderType::Market;
        order.tif = TimeInForce::ImmediateOrCancel;
    } else {
        const auto price = parse_int<std::int64_t>(t.items[3]);
        if (!price) return std::unexpected(ParseError::InvalidNumber);
        order.price = Price{*price};
    }

    if (t.count == 5) {
        const auto tif = parse_tif(t.items[4]);
        if (!tif) return std::unexpected(ParseError::InvalidTimeInForce);
        order.tif = *tif;
    }
    return order;
}

[[nodiscard]] Result parse_cancel(const Tokens& t) {
    if (t.count < 2) return std::unexpected(ParseError::MissingArgument);
    if (t.count > 2) return std::unexpected(ParseError::TooManyArguments);
    const auto id = parse_int<std::uint64_t>(t.items[1]);
    if (!id) return std::unexpected(ParseError::InvalidNumber);
    return CancelOrder{OrderId{*id}};
}

[[nodiscard]] Result parse_modify(const Tokens& t) {
    if (t.count < 4) return std::unexpected(ParseError::MissingArgument);
    if (t.count > 4) return std::unexpected(ParseError::TooManyArguments);
    const auto id = parse_int<std::uint64_t>(t.items[1]);
    const auto qty = parse_int<std::uint64_t>(t.items[2]);
    const auto price = parse_int<std::int64_t>(t.items[3]);
    if (!id || !qty || !price) return std::unexpected(ParseError::InvalidNumber);
    return ModifyOrder{OrderId{*id}, Price{*price}, Quantity{*qty}};
}

}  // namespace

std::string_view to_string(ParseError error) noexcept {
    switch (error) {
        case ParseError::Empty: return "empty input";
        case ParseError::UnknownVerb: return "unknown command";
        case ParseError::MissingArgument: return "missing argument";
        case ParseError::InvalidNumber: return "invalid number";
        case ParseError::InvalidTimeInForce: return "invalid time-in-force (expected GTC, IOC or FOK)";
        case ParseError::TooManyArguments: return "too many arguments";
    }
    return "?";
}

std::expected<Command, ParseError> parse_command(std::string_view line) {
    const Tokens tokens = tokenize(line);
    if (tokens.overflow) return std::unexpected(ParseError::TooManyArguments);
    if (tokens.count == 0) return std::unexpected(ParseError::Empty);

    const std::string_view verb = tokens.items[0];
    if (iequals(verb, "BUY")) return parse_new_order(Side::Buy, tokens);
    if (iequals(verb, "SELL")) return parse_new_order(Side::Sell, tokens);
    if (iequals(verb, "CANCEL")) return parse_cancel(tokens);
    if (iequals(verb, "MODIFY")) return parse_modify(tokens);
    return std::unexpected(ParseError::UnknownVerb);
}

std::string format_event(const Event& event) {
    return std::visit(
        Overloaded{
            [](const OrderAccepted& e) {
                // Limit prices are validated > 0, so 0 unambiguously denotes a market order.
                const std::string px = e.price.value() > 0 ? std::to_string(e.price.value()) : "MKT";
                return std::format("ACCEPTED  id={} side={} px={} qty={}", e.id.value(), to_string(e.side), px,
                                   e.quantity.value());
            },
            [](const OrderRejected& e) {
                return std::format("REJECTED  id={} reason=\"{}\"", e.id.value(), to_string(e.reason));
            },
            [](const OrderCancelled& e) {
                return std::format("CANCELLED id={} remaining={} reason=\"{}\"", e.id.value(), e.remaining.value(),
                                   to_string(e.reason));
            },
            [](const OrderModified& e) {
                return std::format("MODIFIED  id={} px={} qty={}", e.id.value(), e.price.value(),
                                   e.quantity.value());
            },
            [](const Trade& e) {
                return std::format("TRADE     maker={} taker={} aggressor={} px={} qty={}", e.maker.value(),
                                   e.taker.value(), to_string(e.taker_side), e.price.value(), e.quantity.value());
            },
        },
        event);
}

}  // namespace ferrite::protocol
