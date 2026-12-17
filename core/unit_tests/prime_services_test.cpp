/// @copyright Copyright 2026 Stephen McCauley
///
/// Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
/// documentation files (the “Software”), to deal in the Software without restriction, including without limitation
/// the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and
/// to permit persons to whom the Software is furnished to do so, subject to the following conditions:
///
/// The above copyright notice and this permission notice shall be included in all copies or substantial portions
/// of the Software.
///
/// THE SOFTWARE IS PROVIDED “AS IS”, WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED,
/// INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
/// PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
/// COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN
/// AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION
/// WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

#include <catch2/catch_test_macros.hpp>

#include <prime_services.h>

#include <chrono>
#include <string>
#include <thread>

using namespace prime;

// ────────────────────────────────────────────────────────────────────────────────
// Timestamper
// ────────────────────────────────────────────────────────────────────────────────

TEST_CASE("system_timestamper follows the system clock", "[services][timestamper]")
{
    system_timestamper clock;

    const auto sys = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    const uint64_t first = clock.now_us();

    REQUIRE(first >= static_cast<uint64_t>(sys));
    REQUIRE(first - static_cast<uint64_t>(sys) < 1'000'000);

    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    REQUIRE(clock.now_us() > first);
}

TEST_CASE("timestamp_format matches the notification timestamp format", "[services][timestamper]")
{
    const std::string text = timestamp_format(1'765'000'000'123'456ULL);

    // "YYYY-MM-DD HH:MM:SS.mmm"
    REQUIRE(text.size() == 23);
    REQUIRE(text[4] == '-');
    REQUIRE(text[7] == '-');
    REQUIRE(text[10] == ' ');
    REQUIRE(text[13] == ':');
    REQUIRE(text[16] == ':');
    REQUIRE(text[19] == '.');
    REQUIRE(text.substr(20) == "123");
}

// ────────────────────────────────────────────────────────────────────────────────
// Transport settings
// ────────────────────────────────────────────────────────────────────────────────

TEST_CASE("transport_settings defaults are valid", "[services][settings]")
{
    transport_settings s;
    REQUIRE(s.valid());
    REQUIRE(s.node_id.empty());
    REQUIRE(s.encoding == frame_encoding::CBOR);
    REQUIRE(s.discovery_window_us == 2'000'000);
    REQUIRE(s.heartbeat_us == 1'000'000);
    REQUIRE(s.peer_timeout_us == 5'000'000);
}

TEST_CASE("transport_settings rejects unusable values", "[services][settings]")
{
    transport_settings s;

    s = transport_settings{}; s.queue_size = 0;                      REQUIRE_FALSE(s.valid());
    s = transport_settings{}; s.heartbeat_us = 0;                    REQUIRE_FALSE(s.valid());
    s = transport_settings{}; s.peer_timeout_us = s.heartbeat_us;    REQUIRE_FALSE(s.valid());
    s = transport_settings{}; s.discovery_window_us = 0;             REQUIRE_FALSE(s.valid());
    s = transport_settings{}; s.sync_timeout_us = 0;                 REQUIRE_FALSE(s.valid());
    s = transport_settings{}; s.dedupe_us = 0;                       REQUIRE_FALSE(s.valid());
    s = transport_settings{}; s.limits.max_depth = 0;                REQUIRE_FALSE(s.valid());
    s = transport_settings{}; s.limits.max_total_items = 0;          REQUIRE_FALSE(s.valid());
}
