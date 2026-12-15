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

#include <atomic>
#include <chrono>
#include <fstream>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include "prime_notification.h"

using namespace prime;

// ────────────────────────────────────────────────────────────────────────────────
// Helpers
// ────────────────────────────────────────────────────────────────────────────────

template <typename Predicate>
static bool wait_until(Predicate&& pred, std::chrono::milliseconds timeout = std::chrono::seconds(5))
{
    const auto start = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - start < timeout)
    {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

/// A clock the test sets by hand
class manual_timestamper : public timestamper {
public:
    explicit manual_timestamper(uint64_t start) : now_(start) {}
    uint64_t now_us() noexcept override { return now_.load(); }
    void set(uint64_t us) { now_ = us; }
private:
    std::atomic<uint64_t> now_;
};

/// A package with a hand-made header, as one arriving from another store would look
static package make_package(const std::string& car, const std::string& top, uint64_t ts,
                            int payload, const std::string& origin = "remote", uint64_t id = 0)
{
    pkg_header hdr(timestamp_format(ts), delivery::DISPATCH, delivery::DISPATCH, top, car, sizeof(int));
    hdr.timestamp_us = ts;
    hdr.origin       = origin;
    hdr.run          = 1;
    hdr.id           = id ? id : ts;
    return package(hdr, payload);
}

/// Records what a receiver was given: payload and whether it was flagged late
struct delivery_log {
    std::mutex mtx;
    std::vector<std::pair<int, bool>> seen;

    void operator()(const package& pkg) {
        std::lock_guard<std::mutex> lock(mtx);
        seen.emplace_back(pkg.is_empty() ? -1 : pkg.content<int>(), pkg.header().has(pkg_flag::LATE));
    }
    size_t count() {
        std::lock_guard<std::mutex> lock(mtx);
        return seen.size();
    }
};

static std::vector<int> payloads(const package_list& list)
{
    std::vector<int> out;
    for (const auto& p : list) out.push_back(p.content<int>());
    return out;
}


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 1 — Header identity fields
// ════════════════════════════════════════════════════════════════════════════════

TEST_CASE("Header identity fields", "[header]") {

    SECTION("published packages carry timestamp, run, id and type token") {
        notification n;
        n.carrier_register("hdr");
        std::optional<package> got;
        n.bind("hdr", "t", make_handle([&got](const package& p){ got = p; }));

        n.forward("hdr", "t", 42);
        REQUIRE(got);

        const pkg_header h = got->header();     // copy: got is replaced below
        REQUIRE(h.timestamp_us > 0);
        REQUIRE(h.timestamp == timestamp_format(h.timestamp_us));
        REQUIRE(h.id > 0);
        REQUIRE(h.origin.empty());
        REQUIRE(h.flags == 0);
        REQUIRE(h.type == detail::token_for<int>());
        REQUIRE_FALSE(h.empty);

        n.forward("hdr", "t");
        REQUIRE(got->header().type == 0);
        REQUIRE(got->header().empty);
        REQUIRE(got->header().id > h.id);
        REQUIRE(got->header().run == h.run);
        n.carrier_unregister("hdr");
    }

    SECTION("header fields survive dispatch and history") {
        notification n;
        n.carrier_register("hdr_async");
        n.history_active("hdr_async", true);
        std::atomic<uint64_t> delivered_id{0};
        n.bind("hdr_async", "t", make_handle([&delivered_id](const package& p){ delivered_id = p.header().id; }));

        n.dispatch("hdr_async", "t", std::string("x"));
        REQUIRE(wait_until([&]{ return delivered_id.load() != 0; }));

        auto last = n.history_last("hdr_async", "t");
        REQUIRE(last);
        REQUIRE(last->header().id == delivered_id.load());
        REQUIRE(last->header().type == detail::token_for<std::string>());
        n.carrier_unregister("hdr_async");
    }

    SECTION("precedes orders by timestamp, then origin, run and id") {
        pkg_header a, b;
        a.timestamp_us = 10; b.timestamp_us = 20;
        REQUIRE(a.precedes(b));
        REQUIRE_FALSE(b.precedes(a));

        b.timestamp_us = 10; a.origin = "a"; b.origin = "b";
        REQUIRE(a.precedes(b));

        b.origin = "a"; a.run = 1; b.run = 2;
        REQUIRE(a.precedes(b));

        b.run = 1; a.id = 5; b.id = 6;
        REQUIRE(a.precedes(b));
        REQUIRE_FALSE(a.precedes(a));
    }

    SECTION("package ids are unique across threads") {
        notification n;
        n.carrier_register("ids");
        std::mutex mtx;
        std::set<std::pair<uint64_t, uint64_t>> seen;
        n.bind("ids", "t", make_handle([&](const package& p){
            std::lock_guard<std::mutex> lock(mtx);
            seen.emplace(p.header().run, p.header().id);
        }));

        constexpr int THREADS = 8, PER = 12500;
        std::vector<std::thread> tv;
        for (int i = 0; i < THREADS; ++i)
            tv.emplace_back([&n]{ for (int j = 0; j < PER; ++j) n.forward("ids", "t", j); });
        for (auto& t : tv) t.join();

        REQUIRE(seen.size() == static_cast<size_t>(THREADS * PER));
        n.carrier_unregister("ids");
    }
}


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 2 — Timestamper
// ════════════════════════════════════════════════════════════════════════════════

TEST_CASE("Timestamper registration", "[timestamper]") {

    SECTION("a registered timestamper drives package timestamps") {
        notification n;
        n.carrier_register("clock");
        n.history_active("clock", true);
        auto clock = std::make_shared<manual_timestamper>(1'800'000'000'000'000ULL);
        n.timestamper_register(clock);

        n.forward("clock", "t", 1);
        REQUIRE(n.history_last("clock", "t")->header().timestamp_us == 1'800'000'000'000'000ULL);

        clock->set(1'800'000'000'500'000ULL);
        n.forward("clock", "t", 2);
        auto last = n.history_last("clock", "t");
        REQUIRE(last->header().timestamp_us == 1'800'000'000'500'000ULL);
        REQUIRE(last->header().timestamp == timestamp_format(1'800'000'000'500'000ULL));
        n.carrier_unregister("clock");
    }

    SECTION("timestamps never go backwards, even if the clock does") {
        notification n;
        n.carrier_register("backwards");
        n.history_active("backwards", true);
        n.history_limit("backwards", 0);
        auto clock = std::make_shared<manual_timestamper>(1'000'000);
        n.timestamper_register(clock);

        n.forward("backwards", "t", 1);
        n.forward("backwards", "t", 2);             // same clock reading
        clock->set(500);                            // clock jumps back
        n.forward("backwards", "t", 3);

        auto list = n.history_list("backwards", "t");
        REQUIRE(payloads(list) == std::vector<int>{1, 2, 3});
        auto it = list.begin();
        const uint64_t t1 = it->header().timestamp_us; ++it;
        const uint64_t t2 = it->header().timestamp_us; ++it;
        const uint64_t t3 = it->header().timestamp_us;
        REQUIRE(t1 == 1'000'000);
        REQUIRE(t2 == 1'000'001);
        REQUIRE(t3 == 1'000'002);
        n.carrier_unregister("backwards");
    }

    SECTION("unregistering returns to the system clock") {
        notification n;
        n.carrier_register("restore");
        n.history_active("restore", true);
        n.timestamper_register(std::make_shared<manual_timestamper>(1'000));
        n.timestamper_unregister();

        n.forward("restore", "t", 1);
        const uint64_t ts = n.history_last("restore", "t")->header().timestamp_us;
        const uint64_t sys = system_timestamper().now_us();
        REQUIRE(ts <= sys);
        REQUIRE(sys - ts < 5'000'000);
        n.carrier_unregister("restore");
    }
}


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 3 — Carrier options
// ════════════════════════════════════════════════════════════════════════════════

TEST_CASE("Carrier options", "[options]") {

    SECTION("carriers are local by default") {
        std::ofstream log;
        carrier plain("plain", log);
        REQUIRE_FALSE(plain.options().shared);
    }

    SECTION("the shared option is kept") {
        std::ofstream log;
        carrier shared("shared", log, carrier_options{true});
        REQUIRE(shared.options().shared);
    }

    SECTION("carrier_register accepts options and still refuses duplicates") {
        notification n;
        REQUIRE(n.carrier_register("opt", carrier_options{true}));
        REQUIRE_FALSE(n.carrier_register("opt"));
        REQUIRE(n.carrier_available("opt"));
        n.carrier_unregister("opt");
    }
}


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 4 — History in timestamp order and late arrivals
// ════════════════════════════════════════════════════════════════════════════════

TEST_CASE("History in timestamp order", "[order]") {

    std::ofstream log;

    SECTION("packages arriving out of order are stored in timestamp order") {
        carrier c("order", log);
        c.history(true);
        c.history_limit(0);
        delivery_log seen;
        c.bind("t", topic_callback(std::ref(seen)));

        c.forward(make_package("order", "t", 30, 3));
        c.forward(make_package("order", "t", 10, 1));
        c.forward(make_package("order", "t", 20, 2));

        REQUIRE(payloads(c.history_list("t")) == std::vector<int>{1, 2, 3});
        REQUIRE(c.history_last("t")->content<int>() == 3);

        // Every package is delivered; the older ones are flagged late
        REQUIRE(seen.seen == std::vector<std::pair<int, bool>>{{3, false}, {1, true}, {2, true}});

        // The stored copies carry the flag too
        auto list = c.history_list("t");
        REQUIRE_FALSE(list.back().header().has(pkg_flag::LATE));
        REQUIRE(list.front().header().has(pkg_flag::LATE));
    }

    SECTION("a newer package is current however late it arrives") {
        carrier c("newer", log);
        c.history(true);
        c.forward(make_package("newer", "t", 10, 1));
        c.forward(make_package("newer", "t", 50, 5));
        REQUIRE(c.history_last("t")->content<int>() == 5);
        REQUIRE_FALSE(c.history_last("t")->header().has(pkg_flag::LATE));
    }

    SECTION("equal timestamps are ordered by origin, then id") {
        carrier c("ties", log);
        c.history(true);
        c.history_limit(0);
        c.forward(make_package("ties", "t", 10, 2, "node-b", 1));
        c.forward(make_package("ties", "t", 10, 1, "node-a", 9));
        c.forward(make_package("ties", "t", 10, 3, "node-b", 2));
        REQUIRE(payloads(c.history_list("t")) == std::vector<int>{1, 2, 3});
    }

    SECTION("a limit of one keeps the newest, not the last to arrive") {
        carrier c("limit1", log);
        c.history(true);
        c.forward(make_package("limit1", "t", 20, 2));
        c.forward(make_package("limit1", "t", 10, 1));
        REQUIRE(c.history_count("t") == 1);
        REQUIRE(c.history_last("t")->content<int>() == 2);
    }

    SECTION("trimming removes the oldest by timestamp") {
        carrier c("trim", log);
        c.history(true);
        c.history_limit(2);
        c.forward(make_package("trim", "t", 30, 3));
        c.forward(make_package("trim", "t", 10, 1));
        c.forward(make_package("trim", "t", 20, 2));
        REQUIRE(payloads(c.history_list("t")) == std::vector<int>{2, 3});
    }

    SECTION("a shared carrier flags late packages even without history") {
        carrier c("shared_nohist", log, carrier_options{true});
        delivery_log seen;
        c.bind("t", topic_callback(std::ref(seen)));
        c.forward(make_package("shared_nohist", "t", 20, 2));
        c.forward(make_package("shared_nohist", "t", 10, 1));
        REQUIRE(seen.seen == std::vector<std::pair<int, bool>>{{2, false}, {1, true}});
        REQUIRE(c.history_count("t") == 0);
    }

    SECTION("a plain carrier without history never flags packages") {
        carrier c("plain_order", log);
        delivery_log seen;
        c.bind("t", topic_callback(std::ref(seen)));
        c.forward(make_package("plain_order", "t", 20, 2));
        c.forward(make_package("plain_order", "t", 10, 1));
        REQUIRE(seen.seen == std::vector<std::pair<int, bool>>{{2, false}, {1, false}});
    }

    SECTION("clearing history forgets the newest package") {
        carrier c("clear", log);
        c.history(true);
        c.forward(make_package("clear", "t", 20, 2));
        c.history_clear("t");
        c.forward(make_package("clear", "t", 10, 1));
        REQUIRE(c.history_last("t")->content<int>() == 1);
        REQUIRE_FALSE(c.history_last("t")->header().has(pkg_flag::LATE));
    }

    SECTION("dispatched packages are ordered and flagged the same way") {
        carrier c("order_async", log);
        c.history(true);
        c.history_limit(0);
        delivery_log seen;
        c.bind("t", topic_callback(std::ref(seen)));

        c.dispatch(make_package("order_async", "t", 30, 3));
        c.dispatch(make_package("order_async", "t", 10, 1));
        REQUIRE(wait_until([&]{ return seen.count() == 2; }));

        REQUIRE(payloads(c.history_list("t")) == std::vector<int>{1, 3});
        REQUIRE(seen.seen == std::vector<std::pair<int, bool>>{{3, false}, {1, true}});
    }
}


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 5 — Local behaviour unchanged
// ════════════════════════════════════════════════════════════════════════════════

TEST_CASE("Local publishing keeps publish order", "[order][local]") {

    SECTION("locally published packages are never late and stay in publish order") {
        notification n;
        n.carrier_register("local");
        n.history_active("local", true);
        n.history_limit("local", 0);
        delivery_log seen;
        n.bind("local", "t", make_handle(std::ref(seen)));

        for (int i = 0; i < 100; ++i)
            n.forward("local", "t", i);

        REQUIRE(seen.count() == 100);
        for (int i = 0; i < 100; ++i)
            REQUIRE(seen.seen[i] == std::make_pair(i, false));

        auto list = n.history_list("local", "t");
        int expected = 0;
        for (const auto& p : list)
            REQUIRE(p.content<int>() == expected++);
        n.carrier_unregister("local");
    }

    SECTION("dispatches on one carrier are delivered in the order made") {
        notification n;
        n.carrier_register("fifo");
        delivery_log seen;
        n.bind("fifo", "t", make_handle(std::ref(seen)));

        for (int i = 0; i < 200; ++i)
            n.dispatch("fifo", "t", i);

        REQUIRE(wait_until([&]{ return seen.count() == 200; }));
        for (int i = 0; i < 200; ++i)
            REQUIRE(seen.seen[i].first == i);
        n.carrier_unregister("fifo");
    }

    SECTION("an empty package published after a value becomes the current value") {
        notification n;
        n.carrier_register("gone");
        n.history_active("gone", true);
        n.forward("gone", "item/7", 7);
        n.forward("gone", "item/7");
        auto last = n.history_last("gone", "item/7");
        REQUIRE(last);
        REQUIRE(last->is_empty());
        n.carrier_unregister("gone");
    }
}
