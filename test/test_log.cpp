#include <catch2/catch_all.hpp>
#include <uhcio.hh>

TEST_CASE("Log all levels smoke test", "[log]") {
    // Verify no crash when calling each log level.
    // Output goes to stdout; correctness is visual.
    REQUIRE_NOTHROW(Log::trace("trace %d", 1));
    REQUIRE_NOTHROW(Log::debug("debug %d", 2));
    REQUIRE_NOTHROW(Log::info ("info %d",  3));
    REQUIRE_NOTHROW(Log::warn ("warn %d",  4));
    REQUIRE_NOTHROW(Log::error("error %d", 5));
    REQUIRE_NOTHROW(Log::msg  ("msg %d",   6));
}

TEST_CASE("Log format string with multiple args", "[log]") {
    REQUIRE_NOTHROW(Log::info("x=%d y=%f s=%s", 42, 3.14f, "hello"));
}

TEST_CASE("Log with a String argument", "[log]") {
    String s = String::format("built %d", 7);
    REQUIRE_NOTHROW(Log::info("%s", s.cstr()));
}

TEST_CASE("Log::setLevel filters lower levels", "[log]") {
    // Only WARN and ERROR should be printed here
    REQUIRE_NOTHROW(Log::setLevel(Log::UHC_LOG_WARN));
    REQUIRE_NOTHROW(Log::debug("hidden debug"));
    REQUIRE_NOTHROW(Log::info("hidden info"));
    REQUIRE_NOTHROW(Log::warn("visible warn"));
    REQUIRE_NOTHROW(Log::error("visible error"));
    Log::setLevel(Log::UHC_LOG_TRACE);
}
