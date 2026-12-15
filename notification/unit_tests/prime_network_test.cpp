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

#include <algorithm>
#include <atomic>
#include <chrono>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "prime_notification.h"
#include "prime_loopback.h"
#include "prime_frame.h"
#include "prime_hmac_authenticator.h"

using namespace prime;

#if PRIME_NETWORKING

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
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}

/// A remote transport the test drives by hand: frames sent are captured, frames can be injected
class probe_transport : public remote_transport {
public:
    bool send(const uint8_t* data, size_t len) noexcept override {
        std::lock_guard<std::mutex> lock(mtx);
        if (!accept) return false;
        sent.emplace_back(data, data + len);
        return true;
    }
    size_t max_frame_size() const noexcept override { return 65536; }
    bool   encrypted() const noexcept override { return false; }

    void open()  { opened(); }
    void close() { closed(); }
    void inject(const std::vector<uint8_t>& frame) { received(frame.data(), frame.size()); }

    size_t sent_count() { std::lock_guard<std::mutex> lock(mtx); return sent.size(); }

    std::mutex mtx;
    std::vector<std::vector<uint8_t>> sent;
    bool accept = true;
};

/// Collects the payloads a receiver sees, with their late flags and origins
struct inbox {
    std::mutex mtx;
    std::vector<int> values;
    std::vector<bool> late;
    std::vector<std::string> origins;

    void operator()(const package& pkg) {
        std::lock_guard<std::mutex> lock(mtx);
        values.push_back(pkg.is_empty() ? -1 : pkg.content<int>());
        late.push_back(pkg.header().has(pkg_flag::LATE));
        origins.push_back(pkg.header().origin);
    }
    size_t count() { std::lock_guard<std::mutex> lock(mtx); return values.size(); }
    std::vector<int> snapshot() { std::lock_guard<std::mutex> lock(mtx); return values; }
};

/// Counts prime.status events by topic, keeping the last payload of each
struct status_log {
    std::mutex mtx;
    std::map<std::string, int> counts;
    std::map<std::string, value> last;

    void watch(notification& n, const std::string& topic) {
        n.bind("prime.status", topic, make_handle([this, topic](const package& pkg) {
            std::lock_guard<std::mutex> lock(mtx);
            ++counts[topic];
            last[topic] = pkg.content<value>();
        }));
    }
    int count(const std::string& topic) { std::lock_guard<std::mutex> lock(mtx); return counts[topic]; }
    std::string reason(const std::string& topic) {
        std::lock_guard<std::mutex> lock(mtx);
        const value* r = last[topic].find("reason");
        return r ? r->as_string() : std::string();
    }
};

/// Build a frame the way a remote store would send it
static std::vector<uint8_t> make_frame(const std::string& car, const std::string& top, uint64_t ts, int payload,
                                       const std::string& origin = "remote-node", uint64_t id = 1,
                                       frame_encoding enc = frame_encoding::CBOR, authenticator* auth = nullptr)
{
    pkg_header hdr(timestamp_format(ts), delivery::DISPATCH, delivery::DISPATCH, top, car);
    hdr.timestamp_us = ts;
    hdr.origin = origin;
    hdr.run = 77;
    hdr.id = id;
    package pkg(hdr, payload);

    value env;
    REQUIRE(detail::frame::envelope(pkg, std::string(), env));
    std::vector<uint8_t> bytes;
    REQUIRE(detail::frame::encode(env, enc, auth, bytes));
    return bytes;
}

/// Encode a package and decode it again, as a receiving store would
static detail::frame_status through_frame(const package& pkg, package& out, frame_encoding enc,
                                          authenticator* signer = nullptr, authenticator* checker = nullptr)
{
    value env;
    if (!detail::frame::envelope(pkg, std::string(), env)) return detail::frame_status::NO_CODEC;
    std::vector<uint8_t> bytes;
    detail::frame::encode(env, enc, signer, bytes);

    value back;
    auto status = detail::frame::decode(bytes.data(), bytes.size(), checker, decode_limits{}, back);
    if (status != detail::frame_status::OK) return status;
    std::string to;
    return detail::frame::open(back, out, to);
}

/// A store with a shared "game" carrier keeping all history, joined to a hub
struct store {
    notification n;
    std::shared_ptr<loopback_transport> net;
    inbox received;

    store(const std::shared_ptr<loopback_hub>& hub, const std::string& node_id,
          frame_encoding enc = frame_encoding::CBOR, std::shared_ptr<authenticator> auth = nullptr) {
        n.carrier_register("game", carrier_options{true});
        n.carrier_register("ui");
        n.history_active("game", true);
        n.history_limit("game", 0);
        n.bind("game", "t", make_handle(std::ref(received)));
        net = hub->connect();
        net->settings().node_id = node_id;
        net->settings().encoding = enc;
        net->authenticator(std::move(auth));
        REQUIRE(n.transport_register(net));
        net->open();
    }
    ~store() { n.transport_unregister(net); }
};

struct unregistered_payload { int v = 0; };


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 1 — Frames
// ════════════════════════════════════════════════════════════════════════════════

TEST_CASE("Frames round-trip packages", "[frame]") {

    pkg_header hdr(timestamp_format(1'700'000'000'000'000ULL), delivery::DISPATCH, delivery::DISPATCH, "topic", "car");
    hdr.timestamp_us = 1'700'000'000'000'000ULL;
    hdr.origin = "node-x";
    hdr.run = std::numeric_limits<uint64_t>::max();
    hdr.id = std::numeric_limits<uint64_t>::max() - 1;

    for (auto enc : { frame_encoding::CBOR, frame_encoding::JSON }) {

        SECTION(enc == frame_encoding::CBOR ? "CBOR: header fields survive" : "JSON: header fields survive") {
            package out;
            REQUIRE(through_frame(package(hdr, 42), out, enc) == detail::frame_status::OK);
            const auto& h = out.header();
            REQUIRE(h.origin == "node-x");
            REQUIRE(h.run == hdr.run);
            REQUIRE(h.id == hdr.id);
            REQUIRE(h.timestamp_us == hdr.timestamp_us);
            REQUIRE(h.timestamp == hdr.timestamp);
            REQUIRE(h.carrier == "car");
            REQUIRE(h.topic == "topic");
            REQUIRE(h.type == detail::token_for<int>());
            REQUIRE(out.content<int>() == 42);
        }

        SECTION(enc == frame_encoding::CBOR ? "CBOR: every built-in payload type" : "JSON: every built-in payload type") {
            package out;
            REQUIRE(through_frame(package(hdr, std::string("text")), out, enc) == detail::frame_status::OK);
            REQUIRE(out.content<std::string>() == "text");
            REQUIRE(through_frame(package(hdr, 2.5), out, enc) == detail::frame_status::OK);
            REQUIRE(out.content<double>() == 2.5);
            REQUIRE(through_frame(package(hdr, true), out, enc) == detail::frame_status::OK);
            REQUIRE(out.content<bool>() == true);
            REQUIRE(through_frame(package(hdr, std::numeric_limits<uint64_t>::max()), out, enc) == detail::frame_status::OK);
            REQUIRE(out.content<uint64_t>() == std::numeric_limits<uint64_t>::max());
            REQUIRE(through_frame(package(hdr, value::bytes_t{1, 2, 3}), out, enc) == detail::frame_status::OK);
            REQUIRE(out.content<value::bytes_t>() == value::bytes_t{1, 2, 3});
            value v; v["hp"] = 12; v["tags"] = value::array_t{"a", "b"};
            REQUIRE(through_frame(package(hdr, v), out, enc) == detail::frame_status::OK);
            REQUIRE(out.content<value>() == v);
        }

        SECTION(enc == frame_encoding::CBOR ? "CBOR: empty payload" : "JSON: empty payload") {
            package out;
            REQUIRE(through_frame(package(hdr), out, enc) == detail::frame_status::OK);
            REQUIRE(out.is_empty());
            REQUIRE(out.header().type == 0);
        }
    }

    SECTION("only the sync-reply flag travels; late is decided by each receiver") {
        pkg_header flagged = hdr;
        flagged.flags = pkg_flag::LATE | pkg_flag::SYNC_REPLY;
        package out;
        REQUIRE(through_frame(package(flagged, 1), out, frame_encoding::CBOR) == detail::frame_status::OK);
        REQUIRE(out.header().has(pkg_flag::SYNC_REPLY));
        REQUIRE_FALSE(out.header().has(pkg_flag::LATE));
    }

    SECTION("unknown envelope keys are ignored") {
        value env;
        REQUIRE(detail::frame::envelope(package(hdr, 5), std::string(), env));
        env["zz_future_field"] = "ignored";
        package out; std::string to;
        REQUIRE(detail::frame::open(env, out, to) == detail::frame_status::OK);
        REQUIRE(out.content<int>() == 5);
    }

    SECTION("a payload type without a codec can't be framed") {
        value env;
        REQUIRE_FALSE(detail::frame::envelope(package(hdr, unregistered_payload{}), std::string(), env));
    }
}

TEST_CASE("Frames reject bad input", "[frame]") {

    const auto good = make_frame("car", "t", 1000, 7);
    value env;

    SECTION("bad prefix, version and encoding") {
        auto bad = good; bad[0] = 'X';
        REQUIRE(detail::frame::decode(bad.data(), bad.size(), nullptr, {}, env) == detail::frame_status::BAD_PREFIX);
        bad = good; bad[2] = 9;
        REQUIRE(detail::frame::decode(bad.data(), bad.size(), nullptr, {}, env) == detail::frame_status::BAD_PREFIX);
        bad = good; bad[3] = 99;
        REQUIRE(detail::frame::decode(bad.data(), bad.size(), nullptr, {}, env) == detail::frame_status::UNKNOWN_ENCODING);
        REQUIRE(detail::frame::decode(good.data(), 2, nullptr, {}, env) == detail::frame_status::BAD_PREFIX);
    }

    SECTION("a corrupted body fails to decode") {
        auto bad = good; bad.resize(bad.size() - 3);
        REQUIRE(detail::frame::decode(bad.data(), bad.size(), nullptr, {}, env) == detail::frame_status::DECODE_FAILED);
    }

    SECTION("decode limits apply") {
        decode_limits tiny; tiny.max_total = 8;
        REQUIRE(detail::frame::decode(good.data(), good.size(), nullptr, tiny, env) == detail::frame_status::DECODE_FAILED);
    }

    SECTION("an unknown wire name has no codec") {
        REQUIRE(detail::frame::decode(good.data(), good.size(), nullptr, {}, env) == detail::frame_status::OK);
        env["w"] = "nobody.knows.this";
        package out; std::string to;
        REQUIRE(detail::frame::open(env, out, to) == detail::frame_status::NO_CODEC);
    }

    SECTION("missing required fields") {
        REQUIRE(detail::frame::decode(good.data(), good.size(), nullptr, {}, env) == detail::frame_status::OK);
        env.as_map().erase("i");
        package out; std::string to;
        REQUIRE(detail::frame::open(env, out, to) == detail::frame_status::DECODE_FAILED);
    }
}

TEST_CASE("Frames are authenticated", "[frame][auth]") {

    static hmac_authenticator alice("network-test-shared-token");
    static hmac_authenticator mallory("some-other-token");

    pkg_header hdr(timestamp_format(5000), delivery::DISPATCH, delivery::DISPATCH, "t", "car");
    hdr.timestamp_us = 5000; hdr.origin = "a"; hdr.run = 1; hdr.id = 1;

    package out;
    REQUIRE(through_frame(package(hdr, 1), out, frame_encoding::CBOR, &alice, &alice) == detail::frame_status::OK);
    REQUIRE(through_frame(package(hdr, 1), out, frame_encoding::JSON, &alice, &alice) == detail::frame_status::OK);
    REQUIRE(through_frame(package(hdr, 1), out, frame_encoding::CBOR, &alice, &mallory) == detail::frame_status::AUTH_FAILED);
    REQUIRE(through_frame(package(hdr, 1), out, frame_encoding::CBOR, nullptr, &alice) == detail::frame_status::AUTH_FAILED);
    REQUIRE(through_frame(package(hdr, 1), out, frame_encoding::CBOR, &alice, nullptr) == detail::frame_status::DECODE_FAILED);

    auto bytes = make_frame("car", "t", 5000, 1, "a", 1, frame_encoding::CBOR, &alice);
    bytes[6] ^= 0x01;
    value env;
    REQUIRE(detail::frame::decode(bytes.data(), bytes.size(), &alice, {}, env) == detail::frame_status::AUTH_FAILED);
}


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 2 — Registration and lifetime
// ════════════════════════════════════════════════════════════════════════════════

TEST_CASE("Transport registration", "[network][register]") {

    SECTION("null transport and invalid settings are refused") {
        notification n;
        REQUIRE_FALSE(n.transport_register(nullptr));
        auto t = std::make_shared<probe_transport>();
        t->settings().peer_timeout_us = t->settings().heartbeat_us;
        REQUIRE_FALSE(n.transport_register(t));
    }

    SECTION("only one transport at a time; unregistering needs the same transport") {
        notification n;
        auto t1 = std::make_shared<probe_transport>();
        auto t2 = std::make_shared<probe_transport>();
        REQUIRE(n.transport_register(t1));
        REQUIRE_FALSE(n.transport_register(t2));
        REQUIRE_FALSE(n.transport_unregister(t2));
        REQUIRE(n.transport_unregister(t1));
        REQUIRE_FALSE(n.transport_unregister(t1));
        REQUIRE(n.transport_register(t2));
        REQUIRE(n.transport_unregister(t2));
    }

    SECTION("without a transport, shared carriers behave as local and nothing is queued") {
        notification n;
        n.carrier_register("game", carrier_options{true});
        inbox got;
        n.bind("game", "t", make_handle(std::ref(got)));
        n.forward("game", "t", 1);
        REQUIRE(got.count() == 1);
        REQUIRE(got.origins[0].empty());

        // Registering later doesn't send what was published before
        auto t = std::make_shared<probe_transport>();
        REQUIRE(n.transport_register(t));
        t->open();
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        REQUIRE(t->sent_count() == 0);
        n.transport_unregister(t);
    }

    SECTION("reports from a transport after unregistering are ignored") {
        notification n;
        n.carrier_register("game", carrier_options{true});
        inbox got;
        n.bind("game", "t", make_handle(std::ref(got)));
        auto t = std::make_shared<probe_transport>();
        REQUIRE(n.transport_register(t));
        t->open();
        REQUIRE(n.transport_unregister(t));
        t->inject(make_frame("game", "t", 1000, 5));
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        REQUIRE(got.count() == 0);
    }

    SECTION("destroying a store with a transport registered is safe") {
        auto t = std::make_shared<probe_transport>();
        {
            notification n;
            n.carrier_register("game", carrier_options{true});
            REQUIRE(n.transport_register(t));
            t->open();
            n.forward("game", "t", 1);
        }
        t->inject(make_frame("game", "t", 1000, 5));   // the store is gone: must not crash
        REQUIRE(t->node_id().empty());                  // detached when the store was destroyed
    }

    SECTION("transport events are published on prime.status") {
        notification n;
        n.carrier_register("prime.status");
        status_log events;
        events.watch(n, "transport_opened");
        events.watch(n, "transport_closed");
        events.watch(n, "transport_error");
        auto t = std::make_shared<probe_transport>();
        REQUIRE(n.transport_register(t));
        t->open();
        t->close();
        REQUIRE(wait_until([&]{ return events.count("transport_opened") == 1 && events.count("transport_closed") == 1; }));
        n.transport_unregister(t);
    }
}


TEST_CASE("Transports carry every publish", "[network][transport]") {

    /// A plain transport (not remote) that counts what passes through, then delivers locally
    class counting_transport : public transport {
    public:
        bool attach(delivery_target& t) override { target = &t; ++attaches; return true; }
        void detach() override { ++detaches; }
        bool forward(const package& pkg) override { ++forwards; return target->deliver_now(pkg); }
        bool dispatch(const package& pkg) override { ++dispatches; return target->deliver_queued(pkg); }

        delivery_target* target = nullptr;
        std::atomic<int> attaches{0}, detaches{0}, forwards{0}, dispatches{0};
    };

    SECTION("a registered transport sees every publish and still delivers locally") {
        notification n;
        n.carrier_register("game");
        inbox got;
        n.bind("game", "t", make_handle(std::ref(got)));

        auto t = std::make_shared<counting_transport>();
        REQUIRE(n.transport_register(t));
        REQUIRE(t->attaches == 1);

        REQUIRE(n.forward("game", "t", 1));
        REQUIRE(n.dispatch("game", "t", 2));
        REQUIRE(wait_until([&]{ return got.count() == 2; }));
        REQUIRE(t->forwards == 1);
        REQUIRE(t->dispatches == 1);

        REQUIRE(n.transport_unregister(t));
        REQUIRE(t->detaches == 1);

        n.forward("game", "t", 3);                      // back on the local transport
        REQUIRE(t->forwards == 1);
        REQUIRE(got.count() == 3);
    }

    SECTION("a transport that refuses to attach is not registered") {
        class refusing_transport : public counting_transport {
        public:
            bool attach(delivery_target&) override { return false; }
        };
        notification n;
        auto t = std::make_shared<refusing_transport>();
        REQUIRE_FALSE(n.transport_register(t));
        REQUIRE_FALSE(n.transport_unregister(t));
    }

    SECTION("a remote transport has no peers before the start-up protocol and an id while registered") {
        notification n;
        auto t = std::make_shared<probe_transport>();
        REQUIRE(t->node_id().empty());
        REQUIRE(t->peers().empty());
        REQUIRE(n.transport_register(t));
        REQUIRE_FALSE(t->node_id().empty());
        REQUIRE(n.transport_unregister(t));
        REQUIRE(t->node_id().empty());
    }

    SECTION("publishing while transports are swapped loses nothing locally") {
        notification n;
        n.carrier_register("game", carrier_options{true});
        std::atomic<int> got{0};
        n.bind("game", "t", make_handle([&](const package&) { ++got; }));

        std::atomic<bool> stop{false};
        std::thread publisher([&] {
            for (int i = 0; i < 2000; ++i) n.forward("game", "t", i);
            stop = true;
        });
        while (!stop) {
            auto t = std::make_shared<probe_transport>();
            if (n.transport_register(t)) { t->open(); n.transport_unregister(t); }
        }
        publisher.join();
        REQUIRE(got == 2000);
    }
}


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 3 — Sharing between stores
// ════════════════════════════════════════════════════════════════════════════════

TEST_CASE("Sharing between stores", "[network][share]") {

    SECTION("a shared package arrives with an identical header; local carriers never leave") {
        auto hub = loopback_hub::create();
        store a(hub, "node-a"), b(hub, "node-b");
        inbox ui;
        b.n.bind("ui", "x", make_handle(std::ref(ui)));

        a.n.forward("game", "t", 17);
        a.n.forward("ui", "x", 99);
        REQUIRE(wait_until([&]{ return b.received.count() == 1; }));

        auto sent = a.n.history_last("game", "t");
        auto got  = b.n.history_last("game", "t");
        REQUIRE(got);
        REQUIRE(got->content<int>() == 17);
        REQUIRE(got->header().origin == "node-a");
        REQUIRE(got->header().origin == sent->header().origin);
        REQUIRE(got->header().run == sent->header().run);
        REQUIRE(got->header().id == sent->header().id);
        REQUIRE(got->header().timestamp_us == sent->header().timestamp_us);

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        REQUIRE(ui.count() == 0);
    }

    SECTION("three stores: everyone receives, nobody receives their own back") {
        auto hub = loopback_hub::create();
        store a(hub, "node-a"), b(hub, "node-b"), c(hub, "node-c");

        a.n.dispatch("game", "t", 1);
        b.n.dispatch("game", "t", 2);
        c.n.dispatch("game", "t", 3);

        REQUIRE(wait_until([&]{ return a.received.count() == 3 && b.received.count() == 3 && c.received.count() == 3; }));
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        REQUIRE(a.received.count() == 3);   // its own once (locally), the others once each
    }

    SECTION("duplicated frames are delivered once") {
        auto hub = loopback_hub::create();
        hub->set_faults(loopback_hub::faults{0, 0.0, 1.0, 0.0});    // every frame twice
        store a(hub, "node-a"), b(hub, "node-b");
        status_log events;
        events.watch(b.n, "dropped");

        a.n.forward("game", "t", 5);
        // The event and the delivery come from different carrier threads, so wait for both
        REQUIRE(wait_until([&]{ return events.count("dropped") >= 1 && b.received.count() >= 1; }));
        REQUIRE(events.reason("dropped") == "duplicate");
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        REQUIRE(b.received.count() == 1);
    }

    SECTION("a carrier not shared on the receiver is dropped") {
        auto hub = loopback_hub::create();
        store a(hub, "node-a");
        notification lone;
        lone.carrier_register("game");                     // registered, but local
        inbox got;
        lone.bind("game", "t", make_handle(std::ref(got)));
        status_log events;
        events.watch(lone, "dropped");
        auto t = hub->connect();
        REQUIRE(lone.transport_register(t));
        t->open();

        a.n.forward("game", "t", 1);
        REQUIRE(wait_until([&]{ return events.count("dropped") == 1; }));
        REQUIRE(events.reason("dropped") == "not_shared");
        REQUIRE(got.count() == 0);
        lone.transport_unregister(t);
    }

    SECTION("payloads without a codec are reported on both sides") {
        auto hub = loopback_hub::create();
        store a(hub, "node-a");
        status_log sender;
        sender.watch(a.n, "send_failed");
        a.n.forward("game", "t", unregistered_payload{});
        REQUIRE(wait_until([&]{ return sender.count("send_failed") == 1; }));
        REQUIRE(sender.reason("send_failed") == "no_codec");

        notification n;
        n.carrier_register("game", carrier_options{true});
        status_log receiver;
        receiver.watch(n, "dropped");
        auto t = std::make_shared<probe_transport>();
        REQUIRE(n.transport_register(t));
        t->open();

        value env;
        auto frame = make_frame("game", "t", 1000, 1);
        REQUIRE(detail::frame::decode(frame.data(), frame.size(), nullptr, {}, env) == detail::frame_status::OK);
        env["w"] = "app.only.on.the.sender";
        std::vector<uint8_t> unknown;
        REQUIRE(detail::frame::encode(env, frame_encoding::CBOR, nullptr, unknown));
        t->inject(unknown);
        REQUIRE(wait_until([&]{ return receiver.count("dropped") == 1; }));
        REQUIRE(receiver.reason("dropped") == "no_codec");
        n.transport_unregister(t);
    }

    SECTION("a package too large for the transport is reported") {
        auto hub = loopback_hub::create(false, 64);
        store a(hub, "node-a");
        status_log events;
        events.watch(a.n, "send_failed");
        a.n.forward("game", "t", 1);
        REQUIRE(wait_until([&]{ return events.count("send_failed") == 1; }));
        REQUIRE(events.reason("send_failed") == "too_large");
    }

    SECTION("a store sending JSON and one sending CBOR both reach a third") {
        auto hub = loopback_hub::create();
        store a(hub, "node-a", frame_encoding::CBOR), b(hub, "node-b", frame_encoding::JSON), c(hub, "node-c");
        a.n.forward("game", "t", 1);
        b.n.forward("game", "t", 2);
        REQUIRE(wait_until([&]{ return c.received.count() == 2; }));
    }
}


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 4 — Authentication between stores
// ════════════════════════════════════════════════════════════════════════════════

TEST_CASE("Authentication between stores", "[network][auth]") {

    static auto shared_token = std::make_shared<hmac_authenticator>("network-test-token-between-stores");
    static auto other_token  = std::make_shared<hmac_authenticator>("a-different-network-token");

    SECTION("the same token is accepted") {
        auto hub = loopback_hub::create();
        store a(hub, "node-a", frame_encoding::CBOR, shared_token), b(hub, "node-b", frame_encoding::CBOR, shared_token);
        a.n.forward("game", "t", 1);
        REQUIRE(wait_until([&]{ return b.received.count() == 1; }));
    }

    SECTION("a different token is dropped") {
        auto hub = loopback_hub::create();
        store a(hub, "node-a", frame_encoding::CBOR, shared_token), b(hub, "node-b", frame_encoding::CBOR, other_token);
        status_log events;
        events.watch(b.n, "dropped");
        a.n.forward("game", "t", 1);
        REQUIRE(wait_until([&]{ return events.count("dropped") == 1; }));
        REQUIRE(events.reason("dropped") == "auth_failed");
        REQUIRE(b.received.count() == 0);
    }

    SECTION("a store without an authenticator can't send to one that has it") {
        auto hub = loopback_hub::create();
        store a(hub, "node-a"), b(hub, "node-b", frame_encoding::CBOR, shared_token);
        status_log events;
        events.watch(b.n, "dropped");
        a.n.forward("game", "t", 1);
        REQUIRE(wait_until([&]{ return events.count("dropped") == 1; }));
        REQUIRE(b.received.count() == 0);
    }
}


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 5 — Ordering, clocks and convergence
// ════════════════════════════════════════════════════════════════════════════════

TEST_CASE("Ordering across stores", "[network][order]") {

    SECTION("a package arriving after a newer one is delivered late and not current") {
        notification n;
        n.carrier_register("game", carrier_options{true});
        n.history_active("game", true);
        inbox got;
        n.bind("game", "t", make_handle(std::ref(got)));
        auto t = std::make_shared<probe_transport>();
        REQUIRE(n.transport_register(t));
        t->open();

        t->inject(make_frame("game", "t", 2000, 2, "remote", 2));
        t->inject(make_frame("game", "t", 1000, 1, "remote", 1));
        REQUIRE(wait_until([&]{ return got.count() == 2; }));

        REQUIRE(got.values == std::vector<int>{2, 1});
        REQUIRE(got.late == std::vector<bool>{false, true});
        REQUIRE(n.history_last("game", "t")->content<int>() == 2);
        n.transport_unregister(t);
    }

    SECTION("a reply from a store whose clock is behind still sorts after what it answers") {
        auto hub = loopback_hub::create();
        store a(hub, "node-a"), b(hub, "node-b");

        class behind : public timestamper {
        public:
            uint64_t now_us() noexcept override { return system_timestamper().now_us() - 10'000'000; }
        };
        b.n.timestamper_register(std::make_shared<behind>());

        a.n.forward("game", "t", 1);
        REQUIRE(wait_until([&]{ return b.received.count() == 1; }));
        b.n.forward("game", "t", 2);                        // the reply
        REQUIRE(wait_until([&]{ return a.received.count() == 2; }));

        auto question = b.n.history_list("game", "t").front();
        auto reply    = b.n.history_last("game", "t");
        REQUIRE(reply->content<int>() == 2);
        REQUIRE(reply->header().timestamp_us > question.header().timestamp_us);
        REQUIRE(a.n.history_last("game", "t")->content<int>() == 2);
    }

    SECTION("stores receiving in different orders end with the same history") {
        auto hub = loopback_hub::create(true);          // deterministic
        hub->set_faults(loopback_hub::faults{0, 0.0, 0.0, 0.5});
        store a(hub, "node-a"), b(hub, "node-b"), c(hub, "node-c");

        for (int i = 0; i < 20; ++i) {
            a.n.forward("game", "t", i);
            b.n.forward("game", "t", 100 + i);
        }

        // Frames are sent by each engine thread; deliver them in shuffled batches
        REQUIRE(wait_until([&]{
            hub->deliver_all();
            return a.received.count() == 40 && b.received.count() == 40 && c.received.count() == 40;
        }));

        auto order = [](notification& n) {
            std::vector<int> v;
            for (const auto& p : n.history_list("game", "t")) v.push_back(p.content<int>());
            return v;
        };
        REQUIRE(order(a.n) == order(b.n));
        REQUIRE(order(b.n) == order(c.n));
        REQUIRE(a.n.history_last("game", "t")->header().id == c.n.history_last("game", "t")->header().id);
    }
}


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 6 — Offline queue and faults
// ════════════════════════════════════════════════════════════════════════════════

TEST_CASE("Offline queue", "[network][offline]") {

    SECTION("publishes while closed are sent in order once reopened") {
        auto hub = loopback_hub::create();
        store a(hub, "node-a"), b(hub, "node-b");

        a.net->close();
        for (int i = 1; i <= 5; ++i)
            a.n.forward("game", "t", i);

        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        REQUIRE(b.received.count() == 0);
        REQUIRE(a.received.count() == 5);           // delivered locally at once

        a.net->open();
        REQUIRE(wait_until([&]{ return b.received.count() == 5; }));
        REQUIRE(b.received.snapshot() == std::vector<int>{1, 2, 3, 4, 5});
    }

    SECTION("a refusing transport keeps packages until it accepts them") {
        notification n;
        n.carrier_register("game", carrier_options{true});
        auto t = std::make_shared<probe_transport>();
        t->accept = false;
        REQUIRE(n.transport_register(t));
        t->open();
        n.forward("game", "t", 1);
        n.forward("game", "t", 2);
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        REQUIRE(t->sent_count() == 0);
        {
            std::lock_guard<std::mutex> lock(t->mtx);
            t->accept = true;
        }
        REQUIRE(wait_until([&]{ return t->sent_count() == 2; }));
        n.transport_unregister(t);
    }

    SECTION("a full offline queue drops the oldest and says so") {
        notification n;
        n.carrier_register("game", carrier_options{true});
        status_log events;
        events.watch(n, "offline_queue_full");
        auto t = std::make_shared<probe_transport>();
        t->settings().queue_size = 3;
        REQUIRE(n.transport_register(t));
        events.watch(n, "offline_queue_full");

        for (int i = 1; i <= 5; ++i)
            n.forward("game", "t", i);

        REQUIRE(wait_until([&]{ return events.count("offline_queue_full") >= 2; }));
        t->open();
        REQUIRE(wait_until([&]{ return t->sent_count() == 3; }));

        // The three newest were kept
        std::vector<int> sent;
        for (const auto& bytes : t->sent) {
            value env; package pkg; std::string to;
            REQUIRE(detail::frame::decode(bytes.data(), bytes.size(), nullptr, {}, env) == detail::frame_status::OK);
            REQUIRE(detail::frame::open(env, pkg, to) == detail::frame_status::OK);
            sent.push_back(pkg.content<int>());
        }
        REQUIRE(sent == std::vector<int>{3, 4, 5});
        n.transport_unregister(t);
    }
}

TEST_CASE("Network faults", "[network][faults]") {

    SECTION("dropped and reordered frames cause no crash or corruption") {
        auto hub = loopback_hub::create(true);
        hub->set_faults(loopback_hub::faults{0, 0.1, 0.1, 0.3});
        store a(hub, "node-a"), b(hub, "node-b");

        for (int i = 0; i < 200; ++i)
            a.n.forward("game", "t", i);

        // Let the sender's engine hand everything to the hub, then deliver
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        hub->deliver_all();
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        hub->deliver_all();
        std::this_thread::sleep_for(std::chrono::milliseconds(200));

        const auto got = b.received.snapshot();
        REQUIRE(got.size() > 100);
        REQUIRE(got.size() <= 200);

        // History stays sorted and holds each value at most once
        std::vector<int> stored;
        for (const auto& p : b.n.history_list("game", "t")) stored.push_back(p.content<int>());
        REQUIRE(std::is_sorted(stored.begin(), stored.end()));
        REQUIRE(std::adjacent_find(stored.begin(), stored.end()) == stored.end());
    }
}

#else

TEST_CASE("Sharing is unavailable when built without it", "[network]") {
    notification n;
    REQUIRE_FALSE(n.transport_register(nullptr));
}

#endif
