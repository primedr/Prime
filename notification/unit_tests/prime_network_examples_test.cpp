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

// The network examples' scenarios (notification/apps/network_*), checked
// instead of printed.

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "prime_notification.h"
#include "prime_loopback.h"
#include "prime_hmac_authenticator.h"
#include "prime_network_test_helpers.h"

using namespace prime;
using namespace net_test;

#if PRIME_NETWORKING

namespace {

/// The user guide's basic authenticator: a fixed shared tag (not secure)
class shared_tag_authenticator : public authenticator {
public:
    explicit shared_tag_authenticator(std::array<uint8_t, 8> tag) : tag_(tag) {}
    size_t code_size() const noexcept override { return tag_.size(); }
    bool sign(const uint8_t*, size_t, uint8_t* code) noexcept override
    { std::copy(tag_.begin(), tag_.end(), code); return true; }
    bool verify(const uint8_t*, size_t, const uint8_t* code) noexcept override
    { return std::equal(tag_.begin(), tag_.end(), code); }
private:
    std::array<uint8_t, 8> tag_;
};

/// Values in a store's "game" / "t" history, oldest first
std::vector<int> history_of(store& s) {
    std::vector<int> values;
    for (const auto& pkg : s.n.history_list("game", "t")) values.push_back(pkg.content<int>());
    return values;
}

} // namespace


TEST_CASE("Example: basic", "[network][examples]") {
    auto hub = loopback_hub::create();
    store a(hub, "store-a"), b(hub, "store-b");
    a.n.history_active("ui", true);
    b.n.history_active("ui", true);
    REQUIRE(all_synced(a, b));

    a.n.forward("game", "t", 42);
    a.n.forward("ui", "x", 7);
    REQUIRE(wait_until([&]{ return b.received.count() == 1; }));
    std::this_thread::sleep_for(std::chrono::milliseconds(150));

    // The shared value is in both stores with an identical header
    auto in_a = a.n.history_last("game", "t");
    auto in_b = b.n.history_last("game", "t");
    REQUIRE(in_a);
    REQUIRE(in_b);
    REQUIRE(in_b->content<int>() == 42);
    REQUIRE(in_b->header().timestamp_us == in_a->header().timestamp_us);
    REQUIRE(in_b->header().origin == "store-a");
    REQUIRE(in_b->header().run == in_a->header().run);
    REQUIRE(in_b->header().id == in_a->header().id);

    // The local value stays where it was published
    REQUIRE(a.n.history_count("ui", "x") == 1);
    REQUIRE(b.n.history_count("ui", "x") == 0);
}

TEST_CASE("Example: start-up", "[network][examples]") {
    auto hub = loopback_hub::create();
    store a(hub, "store-a");
    REQUIRE(all_synced(a));
    a.n.forward("game", "t", 1);
    a.n.forward("game", "u", 2);

    store b(hub, "store-b");
    REQUIRE(all_synced(b));
    b.n.forward("game", "t", 3);
    REQUIRE(wait_until([&]{ return a.n.history_last("game", "t")->content<int>() == 3; }));

    // The late joiner lists both peers and holds every current value once synchronised
    store c(hub, "store-c");
    REQUIRE(all_synced(c));
    REQUIRE(c.status.text("sync_finished", "from") == "store-a");
    REQUIRE(wait_until([&]{ return c.peer_ids().size() == 2; }));
    auto ids = c.peer_ids();
    std::sort(ids.begin(), ids.end());
    REQUIRE(ids == std::vector<std::string>{"store-a", "store-b"});
    REQUIRE(wait_until([&]{ return c.n.history_count("game", "t") >= 1 && c.n.history_count("game", "u") >= 1; }));
    REQUIRE(c.n.history_last("game", "t")->content<int>() == 3);
    REQUIRE(c.n.history_last("game", "u")->content<int>() == 2);
}

TEST_CASE("Example: reconnect", "[network][examples]") {
    auto hub = loopback_hub::create();
    store a(hub, "store-a"), b(hub, "store-b");
    REQUIRE(all_synced(a, b));
    a.n.forward("game", "t", 1);
    REQUIRE(wait_until([&]{ return b.received.count() == 1; }));

    // store-a publishes while offline; store-b publishes something newer meanwhile
    a.net->close();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    a.n.forward("game", "t", 2);
    a.n.forward("game", "t", 3);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    b.n.forward("game", "t", 10);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    const int a_synced = a.status.count("sync_finished");
    a.net->open();
    REQUIRE(wait_until([&]{ return a.synced(a_synced + 1); }));
    REQUIRE(wait_until([&]{ return b.received.count() == 4; }));

    // The held packages arrive in order, late, and don't become current
    const auto got  = b.received.snapshot();
    REQUIRE(std::vector<int>(got.end() - 2, got.end()) == std::vector<int>{2, 3});
    {
        std::lock_guard<std::mutex> lock(b.received.mtx);
        REQUIRE(b.received.late[2]);
        REQUIRE(b.received.late[3]);
    }
    REQUIRE(b.n.history_last("game", "t")->content<int>() == 10);

    // Both stores converge
    REQUIRE(wait_until([&]{ return history_of(a) == std::vector<int>{1, 2, 3, 10}; }));
    REQUIRE(history_of(b) == std::vector<int>{1, 2, 3, 10});
    REQUIRE(a.n.history_last("game", "t")->content<int>() == 10);
}

TEST_CASE("Example: authenticators", "[network][examples][auth]") {

    SECTION("stores with the same basic tag exchange packages") {
        const std::array<uint8_t, 8> tag{ 'p', 'r', 'i', 'm', 'e', '-', 'e', 'x' };
        auto hub = loopback_hub::create();
        store a(hub, "tag-a", frame_encoding::CBOR, std::make_shared<shared_tag_authenticator>(tag));
        store b(hub, "tag-b", frame_encoding::CBOR, std::make_shared<shared_tag_authenticator>(tag));
        REQUIRE(all_synced(a, b));

        a.n.forward("game", "t", 1);
        REQUIRE(wait_until([&]{ return b.received.count() == 1; }));
        REQUIRE(b.received.snapshot() == std::vector<int>{1});
    }

    SECTION("with hmac_authenticator, a store with the wrong token is shut out") {
        const std::string token = "example token for the tests";
        auto hub = loopback_hub::create();
        store c(hub, "hmac-c", frame_encoding::CBOR, std::make_shared<hmac_authenticator>(token));
        store d(hub, "hmac-d", frame_encoding::CBOR, std::make_shared<hmac_authenticator>(token));
        store e(hub, "hmac-e", frame_encoding::CBOR, std::make_shared<hmac_authenticator>("a different token"));
        REQUIRE(all_synced(c, d, e));

        c.n.forward("game", "t", 3);
        e.n.forward("game", "t", 666);
        REQUIRE(wait_until([&]{ return d.received.count() == 1; }));
        REQUIRE(wait_until([&]{ return d.status.reason("dropped") == "auth_failed"; }));
        std::this_thread::sleep_for(std::chrono::milliseconds(150));

        REQUIRE(d.received.snapshot() == std::vector<int>{3});      // none of e's packages accepted
        REQUIRE(e.received.snapshot() == std::vector<int>{666});    // only its own
        REQUIRE(e.peer_ids().empty());
    }
}

TEST_CASE("Example: performance", "[network][examples][performance]") {
    constexpr int count = 5'000;
    auto hub = loopback_hub::create();
    store a(hub, "store-a"), b(hub, "store-b");
    a.n.history_active("game", false);
    b.n.history_active("game", false);
    REQUIRE(all_synced(a, b));

    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < count; ++i)
        a.n.dispatch("game", "t", i);
    REQUIRE(wait_until([&]{ return b.received.count() == count; }, std::chrono::seconds(20)));
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();

    // A lower bound well under the 10,000-a-second target, so slow machines pass; phase 7 checks the target
    REQUIRE(count / secs >= 2'000);
}

#endif
