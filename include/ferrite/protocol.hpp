#pragma once

#include <expected>
#include <string>
#include <string_view>

#include "ferrite/messages.hpp"

namespace ferrite::protocol {

/// Line-oriented text protocol (case-insensitive verbs):
///
///   BUY  <id> <qty> <price|MKT> [GTC|IOC|FOK]
///   SELL <id> <qty> <price|MKT> [GTC|IOC|FOK]
///   CANCEL <id>
///   MODIFY <id> <qty> <price>
enum class ParseError : std::uint8_t {
    Empty,
    UnknownVerb,
    MissingArgument,
    InvalidNumber,
    InvalidTimeInForce,
    TooManyArguments,
};

[[nodiscard]] std::string_view to_string(ParseError error) noexcept;

[[nodiscard]] std::expected<Command, ParseError> parse_command(std::string_view line);

[[nodiscard]] std::string format_event(const Event& event);

}  // namespace ferrite::protocol
