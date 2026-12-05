#include <chrono>
#include <cstdlib>
#include <exception>
#include <print>
#include <span>
#include <string_view>

#include "test_framework.hpp"

int main(int argc, char** argv) {
    using namespace ferrite::test;
    const std::span<char*> args(argv, static_cast<std::size_t>(argc));
    const std::string_view filter = args.size() > 1 ? std::string_view(args[1]) : std::string_view{};

    int passed = 0;
    int failed = 0;
    const auto suite_start = std::chrono::steady_clock::now();

    for (const auto& test : registry()) {
        if (!filter.empty() && !test.name.contains(filter)) {
            continue;
        }
        current_failures() = 0;
        const auto start = std::chrono::steady_clock::now();
        try {
            test.fn();
        } catch (const RequireFailed&) {
            // Already reported.
        } catch (const std::exception& e) {
            ++current_failures();
            std::println(stderr, "    unexpected exception: {}", e.what());
        } catch (...) {
            ++current_failures();
            std::println(stderr, "    unexpected non-standard exception");
        }
        const auto us =
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();

        if (current_failures() == 0) {
            ++passed;
            std::println("[ PASS ] {} ({} us)", test.name, us);
        } else {
            ++failed;
            std::println("[ FAIL ] {} ({} failure(s))", test.name, current_failures());
        }
    }

    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                                                          suite_start)
                        .count();
    std::println("\n{} passed, {} failed ({} ms)", passed, failed, ms);
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
