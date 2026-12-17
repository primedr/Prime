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
#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "prime_notification.h"
#include "prime_loopback.h"
#include "prime_frame.h"
#include "prime_network_test_helpers.h"

using namespace prime;
using namespace net_test;

#if PRIME_NETWORKING

namespace {

/// Microseconds since the epoch, for frames built by hand
uint64_t now_us()
{
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

/// A store driven through a probe transport, so the test plays its peers
struct probe_store {
    notification n;
    std::shared_ptr<probe_transport> t = std::make_shared<probe_transport>();
    inbox received;
    status_log status;

    probe_store() {
        n.carrier_register("game", carrier_options{true});
        n.history_active("game", true);
        n.history_limit("game", 0);
        n.bind("game", "t", make_handle(&inbox::on, received));
        t->settings().node_id = "me";
        t->settings().peer_timeout_us = 5'000'000;     // pretend peers send no heartbeats
        REQUIRE(n.transport_register(t));
        for (const char* topic : {"sync_started", "sync_finished", "peer_joined", "peer_left", "peer_dropped"})
            status.watch(n, topic);
        t->open();
    }
    ~probe_store() { n.transport_unregister(t); }

    /// A pretend peer answers this store's discovery
    void peer(const std::string& node, int64_t start) {
        t->inject(make_link("discover_reply", node, value::map_t{ { "node", value(node) }, { "start", value(start) } }, "me"));
    }
    /// Number of synchronisation requests sent so far
    size_t requests() { return t->links_named("sync_request").size(); }
    /// Node asked by the nth synchronisation request
    std::string asked(size_t index) { return t->links_named("sync_request").at(index).to; }
};

} // namespace


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 1 — Discovery
// ════════════════════════════════════════════════════════════════════════════════

TEST_CASE("Discovery", "[network][startup][discovery]") {

    SECTION("the first store hears no replies and is ready after the window") {
        auto hub = loopback_hub::create();
        const auto started = std::chrono::steady_clock::now();
        store a(hub, "node-a");

        REQUIRE(all_synced(a));
        REQUIRE(std::chrono::steady_clock::now() - started >= std::chrono::milliseconds(150));
        REQUIRE(a.status.count("discovery_finished") == 1);
        REQUIRE(a.status.number("discovery_finished", "peers") == 0);
        REQUIRE(a.status.text("sync_finished", "from").empty());
        REQUIRE(a.peer_ids().empty());
    }

    SECTION("a store that starts later is found by the stores already running") {
        auto hub = loopback_hub::create();
        store a(hub, "node-a");
        REQUIRE(all_synced(a));
        std::this_thread::sleep_for(std::chrono::milliseconds(200));     // well after a's window

        store b(hub, "node-b");
        REQUIRE(wait_until([&]{ return a.peer_ids() == std::vector<std::string>{"node-b"}; }));
        REQUIRE(wait_until([&]{ return a.status.text("peer_joined", "node") == "node-b"; }));
        REQUIRE(wait_until([&]{ return b.peer_ids() == std::vector<std::string>{"node-a"}; }));
    }

    SECTION("a timestamper that jumps back doesn't stall start-up: timers use the steady clock") {
        class behind : public timestamper {
        public:
            uint64_t now_us() noexcept override { return system_timestamper().now_us() - 10'000'000; }
        };

        auto hub = loopback_hub::create();
        store a(hub, "node-a");
        std::this_thread::sleep_for(std::chrono::milliseconds(30));     // the discovery window has started
        a.n.timestamper_register(std::make_shared<behind>());           // the store's clock jumps 10 s back

        const auto started = std::chrono::steady_clock::now();
        REQUIRE(wait_until([&]{ return a.synced(); }, std::chrono::seconds(3)));
        REQUIRE(std::chrono::steady_clock::now() - started < std::chrono::seconds(2));
    }

    SECTION("a reply after the window still adds the peer, and carriers that found no one synchronise from it") {
        auto hub = loopback_hub::create();
        store a(hub, "node-a");
        REQUIRE(all_synced(a));
        a.n.forward("game", "t", 7);

        hub->set_faults(loopback_hub::faults{300'000, 0.0, 0.0, 0.0});  // slower than the discovery window
        store b(hub, "node-b");

        REQUIRE(wait_until([&]{ return b.synced(1); }));
        REQUIRE(b.status.text("sync_finished", "from").empty());          // nobody had answered yet

        REQUIRE(wait_until([&]{ return b.synced(2); }));
        REQUIRE(b.status.text("sync_finished", "from") == "node-a");
        REQUIRE(wait_until([&]{ return b.received.count() == 1; }));
        REQUIRE(b.received.snapshot() == std::vector<int>{7});
    }
}


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 2 — Synchronisation
// ════════════════════════════════════════════════════════════════════════════════

TEST_CASE("Synchronisation", "[network][startup][sync]") {

    SECTION("a joining store gets every topic's current value from the oldest peer") {
        auto hub = loopback_hub::create();
        store a(hub, "node-a");
        REQUIRE(all_synced(a));
        a.n.forward("game", "t", 1);
        a.n.forward("game", "u", 2);
        a.n.forward("game", "t", 3);

        store b(hub, "node-b");
        REQUIRE(all_synced(b));
        REQUIRE(b.status.text("sync_finished", "from") == "node-a");
        // a may still be sending its publishes live when b joins; either way b ends with the current values
        REQUIRE(wait_until([&]{ return b.n.history_count("game", "t") >= 1 && b.n.history_count("game", "u") == 1; }));
        REQUIRE(b.n.history_last("game", "t")->content<int>() == 3);
        REQUIRE(b.n.history_last("game", "u")->content<int>() == 2);

        store c(hub, "node-c");
        REQUIRE(all_synced(c));
        REQUIRE(c.status.text("sync_finished", "from") == "node-a");     // a started first
    }

    SECTION("a peer without the carrier says so and the next oldest is asked") {
        auto hub = loopback_hub::create();
        store a(hub, "node-a", frame_encoding::CBOR, nullptr, false);    // "game" not shared
        REQUIRE(wait_until([&]{ return a.status.count("discovery_finished") == 1; }));

        store b(hub, "node-b");
        REQUIRE(all_synced(b));
        b.n.forward("game", "t", 5);

        store c(hub, "node-c");
        REQUIRE(all_synced(c));
        REQUIRE(c.status.text("sync_finished", "from") == "node-b");
        REQUIRE(wait_until([&]{ return c.received.count() == 1; }));
        REQUIRE(c.received.snapshot() == std::vector<int>{5});
    }

    SECTION("a peer that doesn't answer in time is passed over") {
        probe_store s;
        s.peer("old", 1);
        s.peer("young", 2);

        REQUIRE(wait_until([&]{ return s.requests() == 1; }));
        REQUIRE(s.asked(0) == "old");                                    // oldest first

        REQUIRE(wait_until([&]{ return s.requests() == 2; }));           // after the sync timeout
        REQUIRE(s.asked(1) == "young");

        s.t->inject(make_link("sync_complete", "young", value::map_t{ { "carrier", value("game") }, { "count", value(0) } }, "me"));
        REQUIRE(wait_until([&]{ return s.status.count("sync_finished") == 1; }));
        REQUIRE(s.status.text("sync_finished", "from") == "young");
    }

    SECTION("a peer that leaves mid-synchronisation is passed over at once") {
        probe_store s;
        s.peer("old", 1);
        s.peer("young", 2);
        REQUIRE(wait_until([&]{ return s.requests() == 1; }));

        const auto left = std::chrono::steady_clock::now();
        s.t->inject(make_link("leave", "old", value::map_t{ { "node", value("old") } }));
        REQUIRE(wait_until([&]{ return s.requests() == 2; }));
        REQUIRE(std::chrono::steady_clock::now() - left < std::chrono::milliseconds(700));   // well before the timeout
        REQUIRE(s.asked(1) == "young");
        REQUIRE(wait_until([&]{ return s.status.text("peer_left", "node") == "old"; }));
    }

    SECTION("publishes wait for synchronisation; packages arriving meanwhile merge by timestamp") {
        probe_store s;
        s.peer("old", 1);
        REQUIRE(wait_until([&]{ return s.requests() == 1; }));

        s.n.forward("game", "t", 9);
        REQUIRE(s.received.snapshot() == std::vector<int>{9});           // delivered locally at once
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        REQUIRE(s.t->sent_count() == 0);                                 // not sent yet

        // The peer's (older) value arrives, then it finishes
        s.t->inject(make_frame("game", "t", now_us() - 60'000'000, 4, "old", 1, frame_encoding::CBOR, nullptr,
                               "me", pkg_flag::SYNC_REPLY));
        s.t->inject(make_link("sync_complete", "old", value::map_t{ { "carrier", value("game") }, { "count", value(1) } }, "me"));

        REQUIRE(wait_until([&]{ return s.t->sent_count() == 1; }));
        REQUIRE(s.t->sent_packages()[0].content<int>() == 9);
        REQUIRE(wait_until([&]{ return s.status.number("sync_finished", "received") == 1; }));

        REQUIRE(wait_until([&]{ return s.received.count() == 2; }));
        REQUIRE(s.received.late == std::vector<bool>{false, true});      // the older value is late
        std::vector<int> stored;
        for (const auto& p : s.n.history_list("game", "t")) stored.push_back(p.content<int>());
        REQUIRE(stored == std::vector<int>{4, 9});                       // history in timestamp order
        REQUIRE(s.n.history_last("game", "t")->content<int>() == 9);
    }

    SECTION("replies addressed to another store are ignored") {
        probe_store s;
        REQUIRE(wait_until([&]{ return s.status.count("sync_finished") == 1; }));

        const uint64_t ts = now_us();
        s.t->inject(make_frame("game", "t", ts, 5, "other", 1, frame_encoding::CBOR, nullptr,
                               "someone-else", pkg_flag::SYNC_REPLY));
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        REQUIRE(s.received.count() == 0);

        // The same package addressed to this store is accepted: seeing another's reply doesn't hide it
        s.t->inject(make_frame("game", "t", ts, 5, "other", 1, frame_encoding::CBOR, nullptr,
                               "me", pkg_flag::SYNC_REPLY));
        REQUIRE(wait_until([&]{ return s.received.count() == 1; }));
    }

    SECTION("a store serves only values newer than the requester holds") {
        probe_store s;
        REQUIRE(wait_until([&]{ return s.status.count("sync_finished") == 1; }));
        s.n.forward("game", "t", 1);
        s.n.forward("game", "u", 2);
        REQUIRE(wait_until([&]{ return s.t->sent_count() == 2; }));
        const uint64_t t_ts = s.n.history_last("game", "t")->header().timestamp_us;

        // The joiner already holds t, but not u
        s.t->inject(make_link("sync_request", "joiner",
                              value::map_t{ { "carrier", value("game") },
                                            { "held", value(value::map_t{ { "t", value(static_cast<int64_t>(t_ts)) } }) } },
                              "me"));
        REQUIRE(wait_until([&]{ return s.t->links_named("sync_complete").size() == 1; }));

        const auto done = s.t->links_named("sync_complete")[0];
        REQUIRE(done.to == "joiner");
        REQUIRE(done.payload.find("count")->as_int() == 1);

        std::vector<uint8_t> reply;
        {
            std::lock_guard<std::mutex> lock(s.t->mtx);
            REQUIRE(s.t->sent.size() == 3);
            reply = s.t->sent.back();
        }
        value env; package pkg; std::string to;
        REQUIRE(detail::frame::decode(reply.data(), reply.size(), nullptr, {}, env) == detail::frame_status::OK);
        REQUIRE(detail::frame::open(env, pkg, to) == detail::frame_status::OK);
        REQUIRE(to == "joiner");
        REQUIRE(pkg.header().topic == "u");
        REQUIRE(pkg.header().has(pkg_flag::SYNC_REPLY));
        REQUIRE(pkg.header().origin == "me");                            // original header kept
    }

    SECTION("a store with nothing to offer says so: carrier not shared, or no values yet") {
        probe_store s;
        REQUIRE(wait_until([&]{ return s.status.count("sync_finished") == 1; }));
        s.t->inject(make_link("sync_request", "joiner", value::map_t{ { "carrier", value("other") } }, "me"));
        s.t->inject(make_link("sync_request", "joiner", value::map_t{ { "carrier", value("game") } }, "me"));
        REQUIRE(wait_until([&]{ return s.t->links_named("sync_unavailable").size() == 2; }));
        REQUIRE(s.t->links_named("sync_unavailable")[0].to == "joiner");
        REQUIRE(s.t->links_named("sync_complete").empty());
    }

    SECTION("a peer that keeps no history has nothing to offer and the next oldest is asked") {
        auto hub = loopback_hub::create();
        store a(hub, "node-a");
        a.n.history_active("game", false);                               // shared, but no history
        REQUIRE(all_synced(a));
        a.n.forward("game", "t", 4);

        store b(hub, "node-b");
        REQUIRE(all_synced(b));
        b.n.forward("game", "t", 5);
        REQUIRE(wait_until([&]{ return a.received.count() == 2; }));

        store c(hub, "node-c");
        REQUIRE(all_synced(c));
        REQUIRE(c.status.text("sync_finished", "from") == "node-b");     // a is oldest but holds nothing
        REQUIRE(wait_until([&]{ return c.n.history_count("game", "t") == 1; }));
        REQUIRE(c.n.history_last("game", "t")->content<int>() == 5);
    }

    SECTION("a carrier registered as shared later synchronises on its own") {
        auto hub = loopback_hub::create();
        store a(hub, "node-a"), b(hub, "node-b");
        REQUIRE(all_synced(a, b));

        a.n.carrier_register("late", carrier_options{true});
        a.n.history_active("late", true);                                // values are served from history
        a.n.forward("late", "x", 3);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));     // b doesn't share it yet: dropped there

        inbox got;
        b.n.carrier_register("late", carrier_options{true});
        b.n.bind("late", "x", make_handle(&inbox::on, got));
        REQUIRE(wait_until([&]{ return got.count() == 1; }));
        REQUIRE(got.snapshot() == std::vector<int>{3});
    }
}


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 3 — Reconnecting and restarting
// ════════════════════════════════════════════════════════════════════════════════

TEST_CASE("Reconnecting and restarting", "[network][startup][reconnect]") {

    SECTION("after reopening, only values newer than those held are sent") {
        auto hub = loopback_hub::create();
        store a(hub, "node-a"), b(hub, "node-b");
        REQUIRE(all_synced(a, b));
        a.n.forward("game", "t", 1);
        a.n.forward("game", "u", 1);
        REQUIRE(wait_until([&]{ return b.n.history_count("game", "t") == 1 && b.n.history_count("game", "u") == 1; }));

        b.net->close();
        a.n.forward("game", "t", 2);                                     // b misses it
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        const int before = b.status.count("sync_finished");

        b.net->open();
        REQUIRE(wait_until([&]{ return b.synced(before + 1); }));
        REQUIRE(b.status.text("sync_finished", "from") == "node-a");
        REQUIRE(b.status.number("sync_finished", "received") == 1);      // t only; u was already held
        REQUIRE(wait_until([&]{ return b.n.history_last("game", "t")->content<int>() == 2; }));
    }

    SECTION("a store restarted with the same node id starts empty, synchronises, and has a new start time") {
        auto hub = loopback_hub::create();
        store a(hub, "node-a");
        REQUIRE(all_synced(a));
        a.n.forward("game", "t", 1);

        uint64_t first_start = 0;
        {
            store b(hub, "node-b");
            REQUIRE(all_synced(b));
            REQUIRE(wait_until([&]{ return a.peer_ids() == std::vector<std::string>{"node-b"}; }));
            first_start = a.peer_start("node-b");
            REQUIRE(first_start > 0);
        }
        REQUIRE(wait_until([&]{ return a.peer_ids().empty(); }));        // b left

        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        store b(hub, "node-b");
        REQUIRE(all_synced(b));
        REQUIRE(wait_until([&]{ return b.received.count() == 1; }));
        REQUIRE(b.received.snapshot() == std::vector<int>{1});
        REQUIRE(wait_until([&]{ return a.peer_start("node-b") > first_start; }));
    }
}


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 4 — Peer list
// ════════════════════════════════════════════════════════════════════════════════

TEST_CASE("Peer list", "[network][startup][peers]") {

    SECTION("joins and leaves are reflected, with events") {
        auto hub = loopback_hub::create();
        store a(hub, "node-a");
        REQUIRE(all_synced(a));
        {
            store b(hub, "node-b");
            REQUIRE(wait_until([&]{ return a.peer_ids() == std::vector<std::string>{"node-b"}; }));
            const auto peers = a.net->peers();
            REQUIRE(peers.size() == 1);
            REQUIRE(peers[0].start_us > 0);
            REQUIRE(peers[0].last_heard_us > 0);
        }
        REQUIRE(wait_until([&]{ return a.peer_ids().empty(); }));
        REQUIRE(wait_until([&]{ return a.status.count("peer_joined") == 1; }));
        REQUIRE(wait_until([&]{ return a.status.count("peer_left") == 1; }));
        REQUIRE(wait_until([&]{ return a.status.text("peer_left", "node") == "node-b"; }));
    }

    SECTION("a peer that goes silent is dropped after the timeout") {
        auto hub = loopback_hub::create();
        store a(hub, "node-a"), c(hub, "node-c");
        REQUIRE(wait_until([&]{ return a.peer_ids() == std::vector<std::string>{"node-c"}; }));

        c.net->close();                                                  // silent: no leave
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        REQUIRE(a.peer_ids() == std::vector<std::string>{"node-c"});      // not yet

        REQUIRE(wait_until([&]{ return a.peer_ids().empty(); }, std::chrono::seconds(5)));
        REQUIRE(wait_until([&]{ return a.status.count("peer_dropped") == 1; }));
        REQUIRE(wait_until([&]{ return a.status.text("peer_dropped", "node") == "node-c"; }));
    }

    SECTION("a remote transport lists the peers its store knows") {
        probe_store s;
        s.peer("old", 1);
        REQUIRE(wait_until([&]{ return s.t->peers().size() == 1; }));
        const auto peers = s.t->peers();
        REQUIRE(peers.size() == 1);
        REQUIRE(peers[0].node == "old");
        REQUIRE(peers[0].start_us == 1);
    }
}


// ════════════════════════════════════════════════════════════════════════════════
// SECTION 5 — Fixes from the integration evaluation
// ════════════════════════════════════════════════════════════════════════════════

namespace {

/// A probe whose transport can refuse data frames while still passing prime.link messages
class refusing_data : public probe_transport {
public:
    bool send(const uint8_t* d, size_t n) noexcept override {
        if (refuse_data.load()) {
            value env; package pkg; std::string to;
            if (detail::frame::decode(d, n, nullptr, {}, env) == detail::frame_status::OK &&
                detail::frame::open(env, pkg, to) == detail::frame_status::OK && pkg.header().carrier != "prime.link")
                return false;                               // e.g. a full socket buffer
        }
        return probe_transport::send(d, n);
    }
    std::atomic<bool> refuse_data{false};
};

} // namespace

TEST_CASE("Restarting with the same node id", "[network][startup][evaluation]") {

    SECTION("a restarted store gets back the values it published before") {
        auto hub = loopback_hub::create();
        store a(hub, "node-a");
        REQUIRE(all_synced(a));
        {
            store b(hub, "node-b");
            REQUIRE(all_synced(b));
            b.n.forward("game", "t", 7);
            REQUIRE(wait_until([&]{ return a.n.history_count("game", "t") == 1; }));
        }
        store b2(hub, "node-b");
        REQUIRE(all_synced(b2));
        REQUIRE(wait_until([&]{ return b2.n.history_count("game", "t") == 1; }));
        REQUIRE(b2.n.history_last("game", "t")->content<int>() == 7);
        REQUIRE(b2.n.history_last("game", "t")->header().origin == "node-b");
    }

    SECTION("this run's own packages sent back are still ignored") {
        probe_store s;
        REQUIRE(wait_until([&]{ return s.status.count("sync_finished") == 1; }));
        s.n.forward("game", "t", 1);
        REQUIRE(wait_until([&]{ return s.t->sent_count() == 1; }));
        s.t->inject(s.t->sent.front());                     // a broadcast network echoes it back
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        REQUIRE(s.received.count() == 1);                   // only the local delivery
    }

    SECTION("another store using this node id is reported once") {
        probe_store s;
        status_log events;
        events.watch(s.n, "node_conflict");
        REQUIRE(wait_until([&]{ return s.status.count("sync_finished") == 1; }));
        s.t->inject(make_link("heartbeat", "me", value::map_t{ { "node", value("me") }, { "start", value(5) } }));
        s.t->inject(make_link("heartbeat", "me", value::map_t{ { "node", value("me") }, { "start", value(5) } }));
        REQUIRE(wait_until([&]{ return events.count("node_conflict") == 1; }));
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        REQUIRE(events.count("node_conflict") == 1);
        REQUIRE(s.t->peers().empty());                      // not taken for a peer
    }
}

TEST_CASE("Serving synchronisation through a busy transport", "[network][startup][evaluation]") {
    notification n;
    n.carrier_register("game", carrier_options{true});
    n.history_active("game");
    auto t = std::make_shared<refusing_data>();
    t->settings().node_id = "me";
    fast(t->settings());
    REQUIRE(n.transport_register(t));
    t->open();
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    n.forward("game", "t", 1);
    REQUIRE(wait_until([&]{ return t->sent_count() == 1; }));

    t->refuse_data = true;                                  // the buffer fills
    t->inject(make_link("sync_request", "joiner", value::map_t{ { "carrier", value("game") } }, "me"));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    REQUIRE(t->links_named("sync_complete").empty());       // not complete while the value is waiting

    t->refuse_data = false;                                 // the buffer drains
    REQUIRE(wait_until([&]{ return t->links_named("sync_complete").size() == 1; }));
    REQUIRE(t->sent_count() == 2);                          // the value went, before sync_complete
    REQUIRE(t->links_named("sync_complete")[0].payload.find("count")->as_int() == 1);
    n.transport_unregister(t);
}

TEST_CASE("Synchronisation is retried after timeouts", "[network][startup][evaluation]") {
    probe_store s;
    auto beat = [&]{ s.t->inject(make_link("heartbeat", "gm", value::map_t{ { "node", value("gm") }, { "start", value(1) } })); };
    beat();
    REQUIRE(wait_until([&]{ return s.requests() == 1; }));             // the gm misses this one

    std::atomic<bool> beating{true};
    std::thread keep_alive([&]{ while (beating) { beat(); std::this_thread::sleep_for(std::chrono::milliseconds(100)); } });

    REQUIRE(wait_until([&]{ return s.status.count("sync_finished") == 1; }));          // gave up for now
    REQUIRE(s.status.text("sync_finished", "from").empty());
    REQUIRE(wait_until([&]{ return s.requests() >= 2; }, std::chrono::seconds(5)));   // asked again while it is alive
    REQUIRE(s.asked(1) == "gm");

    s.t->inject(make_link("sync_complete", "gm", value::map_t{ { "carrier", value("game") }, { "count", value(0) } }, "me"));
    REQUIRE(wait_until([&]{ return s.status.count("sync_finished") == 2; }));
    REQUIRE(s.status.text("sync_finished", "from") == "gm");

    beating = false;
    keep_alive.join();
}

TEST_CASE("Frames larger than the decode limit", "[network][evaluation]") {
    notification n;
    n.carrier_register("game", carrier_options{true});
    status_log events;
    auto t = std::make_shared<probe_transport>();
    t->settings().limits.max_total = 64;
    REQUIRE(n.transport_register(t));
    events.watch(n, "dropped");
    t->open();
    t->inject(std::vector<uint8_t>(65, 0x80));                          // refused before it is copied or decoded
    REQUIRE(wait_until([&]{ return events.count("dropped") == 1; }));
    REQUIRE(events.reason("dropped") == "too_large");
    n.transport_unregister(t);
}

TEST_CASE("Source of truth", "[network][startup][source]") {

    SECTION("a source store is asked first, even though it is not the oldest") {
        auto hub = loopback_hub::create();
        store a(hub, "node-a");
        REQUIRE(all_synced(a));
        a.n.forward("game", "t", 1);                    // something to synchronise
        store b(hub, "node-b", frame_encoding::CBOR, nullptr, true, true);    // the source
        REQUIRE(all_synced(b));
        REQUIRE(wait_until([&]{ return b.n.history_count("game", "t") == 1; }));

        store c(hub, "node-c");
        REQUIRE(all_synced(c));
        REQUIRE(c.status.text("sync_finished", "from") == "node-b");
    }

    SECTION("peers report which store is a source") {
        auto hub = loopback_hub::create();
        store a(hub, "node-a");
        store b(hub, "node-b", frame_encoding::CBOR, nullptr, true, true);
        REQUIRE(wait_until([&]{ return a.net->peers().size() == 1; }));
        const auto peers = a.net->peers();
        REQUIRE(peers.size() == 1);
        REQUIRE(peers[0].node == "node-b");
        REQUIRE(peers[0].source);
    }

    SECTION("a source found later is asked for anything newer") {
        auto hub = loopback_hub::create();
        store a(hub, "node-a"), c(hub, "node-c");
        REQUIRE(all_synced(a, c));
        a.n.forward("game", "t", 1);
        REQUIRE(wait_until([&]{ return c.n.history_count("game", "t") == 1; }));
        REQUIRE_FALSE(c.status.any("sync_started", "from", "node-b"));

        store b(hub, "node-b", frame_encoding::CBOR, nullptr, true, true);    // e.g. a restarted host
        REQUIRE(all_synced(b));
        // c asks it (if it holds nothing newer yet, c falls back as usual)
        REQUIRE(wait_until([&]{ return c.status.any("sync_started", "from", "node-b"); }));
        REQUIRE(wait_until([&]{ return a.status.any("sync_started", "from", "node-b"); }));
    }

    SECTION("with two sources, the oldest of them is asked") {
        auto hub = loopback_hub::create();
        store a(hub, "node-a");
        REQUIRE(all_synced(a));
        a.n.forward("game", "t", 1);
        store b(hub, "node-b", frame_encoding::CBOR, nullptr, true, true);
        REQUIRE(all_synced(b));
        store d(hub, "node-d", frame_encoding::CBOR, nullptr, true, true);
        REQUIRE(all_synced(d));
        REQUIRE(wait_until([&]{ return b.n.history_count("game", "t") == 1 && d.n.history_count("game", "t") == 1; }));

        store c(hub, "node-c");
        REQUIRE(all_synced(c));
        REQUIRE(c.status.text("sync_finished", "from") == "node-b");
    }
}

#endif
