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
#include <prime_hmac_authenticator.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace prime;

// ────────────────────────────────────────────────────────────────────────────────
// Helpers
// ────────────────────────────────────────────────────────────────────────────────

/// A transport whose protected reports can be triggered by the test
class test_transport : public transport
{
    public:
    bool   send(const uint8_t*, size_t) noexcept override { return true; }
    size_t max_frame_size() const noexcept override { return 1024; }
    bool   encrypted() const noexcept override { return false; }

    void report_opened() { opened(); }
    void report_closed() { closed(); }
    void report_received(const std::vector<uint8_t>& frame) { received(frame.data(), frame.size()); }
    void report_error(int code, const std::string& what) { error(code, what); }
};

/// A sink that counts what it is told
struct counting_sink : public detail::transport_sink
{
    std::atomic<int> opened{0};
    std::atomic<int> closed{0};
    std::atomic<int> received{0};
    std::atomic<int> errors{0};
    size_t last_len = 0;

    void transport_opened() noexcept override { ++opened; }
    void transport_closed() noexcept override { ++closed; }
    void transport_received(const uint8_t*, size_t len) noexcept override { ++received; last_len = len; }
    void transport_error(int, const std::string&) noexcept override { ++errors; }
};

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
}

// ────────────────────────────────────────────────────────────────────────────────
// Transport
// ────────────────────────────────────────────────────────────────────────────────

TEST_CASE("transport carries settings and an authenticator", "[services][transport]")
{
    test_transport t;
    REQUIRE(t.ordered());
    REQUIRE(t.authenticator() == nullptr);

    t.settings().node_id  = "kitchen-tablet";
    t.settings().encoding = frame_encoding::JSON;
    REQUIRE(t.settings().node_id == "kitchen-tablet");
    REQUIRE(t.settings().encoding == frame_encoding::JSON);

    auto auth = std::make_shared<hmac_authenticator>("token-for-transport-test");
    t.authenticator(auth);
    REQUIRE(t.authenticator() == auth);

    t.authenticator(nullptr);
    REQUIRE(t.authenticator() == nullptr);
}

TEST_CASE("transport reports reach an attached sink only", "[services][transport]")
{
    test_transport t;
    auto sink = std::make_shared<counting_sink>();

    // Not attached: reports are ignored
    t.report_opened();
    REQUIRE(sink->opened == 0);
    REQUIRE_FALSE(detail::transport_access::attached(t));

    detail::transport_access::attach(t, sink);
    REQUIRE(detail::transport_access::attached(t));

    t.report_opened();
    t.report_received({1, 2, 3});
    t.report_error(7, "oops");
    t.report_closed();

    REQUIRE(sink->opened == 1);
    REQUIRE(sink->received == 1);
    REQUIRE(sink->last_len == 3);
    REQUIRE(sink->errors == 1);
    REQUIRE(sink->closed == 1);

    // Detached: further reports are ignored
    detail::transport_access::detach(t);
    REQUIRE_FALSE(detail::transport_access::attached(t));
    t.report_opened();
    t.report_received({4});
    REQUIRE(sink->opened == 1);
    REQUIRE(sink->received == 1);
}

TEST_CASE("transport reports from many threads while detaching are safe", "[services][transport]")
{
    test_transport t;
    auto sink = std::make_shared<counting_sink>();
    detail::transport_access::attach(t, sink);

    std::atomic<bool> running{true};
    std::vector<std::thread> reporters;

    for (int i = 0; i < 4; ++i)
        reporters.emplace_back([&] { while (running) t.report_received({0}); });

    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    detail::transport_access::detach(t);
    const int after_detach = sink->received;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));

    running = false;
    for (auto& r : reporters) r.join();

    REQUIRE(after_detach > 0);
    // Reports already in flight when detach returned may still land, but no more than one per thread
    REQUIRE(sink->received <= after_detach + 4);
}
