#pragma once

// Minimal, dependency-free test harness. Keeps the project buildable on
// air-gapped CI runners; the macro surface mirrors Catch2/GoogleTest so the
// suite can be ported in minutes if a full framework is preferred.

#include <exception>
#include <print>
#include <source_location>
#include <string_view>
#include <vector>

namespace ferrite::test {

struct TestCase {
    std::string_view name;
    void (*fn)();
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> tests;
    return tests;
}

inline int& current_failures() {
    static int failures = 0;
    return failures;
}

struct RequireFailed : std::exception {
    [[nodiscard]] const char* what() const noexcept override { return "REQUIRE failed"; }
};

struct Registrar {
    Registrar(std::string_view name, void (*fn)()) { registry().push_back({name, fn}); }
};

inline bool report(bool ok, std::string_view expr, std::source_location loc = std::source_location::current()) {
    if (!ok) {
        ++current_failures();
        std::println(stderr, "    {}:{}: check failed: {}", loc.file_name(), loc.line(), expr);
    }
    return ok;
}

}  // namespace ferrite::test

#define FERRITE_CONCAT_INNER(a, b) a##b
#define FERRITE_CONCAT(a, b) FERRITE_CONCAT_INNER(a, b)

#define TEST(name)                                                                               \
    static void name();                                                                          \
    static const ::ferrite::test::Registrar FERRITE_CONCAT(name, _registrar){#name, &name};     \
    static void name()

#define CHECK(...) static_cast<void>(::ferrite::test::report(static_cast<bool>(__VA_ARGS__), #__VA_ARGS__))

#define REQUIRE(...)                                                                \
    do {                                                                            \
        if (!::ferrite::test::report(static_cast<bool>(__VA_ARGS__), #__VA_ARGS__)) { \
            throw ::ferrite::test::RequireFailed{};                                 \
        }                                                                           \
    } while (false)

#define CHECK_THROWS_AS(expr, type)                                                 \
    do {                                                                            \
        bool caught_ = false;                                                       \
        try {                                                                       \
            static_cast<void>(expr);                                                \
        } catch (const type&) {                                                     \
            caught_ = true;                                                         \
        } catch (...) {                                                             \
        }                                                                           \
        ::ferrite::test::report(caught_, #expr " throws " #type);                   \
    } while (false)
