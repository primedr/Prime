/// @copyright Copyright 2026 Stephen McCauley
///
/// Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
/// documentation files (the "Software"), to deal in the Software without restriction, including without limitation
/// the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and
/// to permit persons to whom the Software is furnished to do so, subject to the following conditions:
///
/// The above copyright notice and this permission notice shall be included in all copies or substantial portions
/// of the Software.
///
/// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED,
/// INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
/// PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
/// COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN
/// AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION
/// WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

// Two stores sharing over a loopback "network".
//
// Each store is a notification instance with two carriers: "game", registered as
// shared, and "ui", kept local. A package published on "game" in one store is
// delivered in the other with an identical header; a package on "ui" never
// leaves its store. Both stores keep history, so each holds the same current
// value for every shared topic.
//
// A real application derives its own transport from prime::remote_transport
// (sockets, WebSocket, a relay...). The loopback transport used here joins stores
// in the same process, which makes the example self-contained.

#include "prime_notification.h"
#include "prime_loopback.h"

#include <atomic>
#include <chrono>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace
{

std::mutex cout_mtx;    ///< serialises console output across Prime's threads

/// @brief Convenience RAII guard that locks cout_mtx.
///
struct cout_lock
{
    std::lock_guard<std::mutex> lock_;  ///< held for the lifetime of this guard
    cout_lock() : lock_(cout_mtx) {}
};

/// @brief Poll a condition until it holds or the timeout passes.
///
template <typename Predicate>
bool wait_until ( Predicate &&pred, std::chrono::milliseconds timeout = std::chrono::seconds(5) )
{
    const auto start = std::chrono::steady_clock::now();

    while ( std::chrono::steady_clock::now() - start < timeout )
    {
        if ( pred() )
            return true;

        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    return false;
}

/// @brief One store: a notification instance joined to the loopback network.
///
/// A prime::receiver, so its bindings are tracked; it unbinds first in its own
/// destructor, before its members go.
///
struct store : public prime::receiver
{
    /// @brief Register the carriers, bind the receivers and join the network.
    store ( const std::string &name, const std::shared_ptr<prime::loopback_hub> &hub )
    : name_(name)
    {
        pn.carrier_register("game", prime::carrier_options{true});  // shared with other stores
        pn.carrier_register("ui");                                  // local to this store
        pn.history_active("game");
        pn.history_active("ui");

        pn.bind("game", "score",  prime::make_handle(&store::on_package, *this));
        pn.bind("ui",   "cursor", prime::make_handle(&store::on_package, *this));

        net = hub->connect();
        net->settings().node_id             = name;
        net->settings().discovery_window_us = 300'000;  // short for the example (default 2 s)

        pn.transport_register(net);                     // also registers the local prime.status carrier
        pn.bind("prime.status", "sync_finished", prime::make_handle(&store::on_synced, *this));
        net->open();                                    // a real transport calls opened() when its network is up
    }

    /// @brief Unbind before the members go, then leave the network.
    ~store ()
    {
        unbind_all();
        pn.transport_unregister(net);
    }

    /// @brief Print every package this store receives.
    void on_package ( const prime::package &pkg )
    {
        const auto &hdr = pkg.header();

        cout_lock guard;
        std::cout << "  [" << name_ << "] " << hdr.carrier << " / " << hdr.topic << " = " << pkg.content<int>()
                  << "   from " << (hdr.origin.empty() ? std::string("local (only shared packages carry a node id)") : hdr.origin)
                  << "   id " << hdr.id << "   " << hdr.timestamp << "\n";

        if ( hdr.carrier == "game" )
            ++received;
    }

    /// @brief A shared carrier has synchronised with the other stores.
    void on_synced ( const prime::package & )
    {
        synced = true;
    }

    std::string                                 name_;          ///< store name, also its node id
    prime::notification                         pn;             ///< the store
    std::shared_ptr<prime::loopback_transport>  net;            ///< its transport
    std::atomic<int>                            received{0};    ///< "game" packages received (own included)
    std::atomic<bool>                           synced{false};  ///< "game" has synchronised
};

/// @brief True if two headers identify the same package.
///
bool same_package ( const prime::pkg_header &a, const prime::pkg_header &b )
{
    return a.timestamp_us == b.timestamp_us && a.origin == b.origin && a.run == b.run && a.id == b.id
        && a.carrier == b.carrier && a.topic == b.topic;
}

///-----------------------------------------------------------------------------
/// The scenario; the stores are gone by the time it returns.
///
bool run
()
{
    bool passed = true;

    // ─────────────────────────────────────────────────────────────────────────
    // Start two stores on the same network. Each announces itself, finds the
    // other, and synchronises its shared carriers before sending.
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── start-up ──────────────────────────────────────────────────\n\n";

    auto hub = prime::loopback_hub::create();
    store a("store-a", hub);
    store b("store-b", hub);

    if ( !wait_until([&]{ return a.synced && b.synced; }) )
    {
        std::cout << "  stores did not synchronise\n";
        passed = false;
    }

    std::cout << "  store-a and store-b are synchronised\n\n";

    // ─────────────────────────────────────────────────────────────────────────
    // Publish on both carriers in store-a. The publisher doesn't know who is
    // listening: "game" reaches store-b as well, "ui" stays in store-a.
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── publish from store-a ──────────────────────────────────────\n\n";

    a.pn.forward("game", "score", 42);
    a.pn.forward("ui", "cursor", 7);

    if ( !wait_until([&]{ return b.received == 1; }) )
    {
        std::cout << "  store-b did not receive the shared package\n";
        passed = false;
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(200));    // time for anything that shouldn't arrive
    std::cout << "\n";

    // ─────────────────────────────────────────────────────────────────────────
    // Compare the stores' history: the shared value is identical in both,
    // header included; the local value exists only where it was published.
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── history ───────────────────────────────────────────────────\n\n";

    auto score_a = a.pn.history_last("game", "score");
    auto score_b = b.pn.history_last("game", "score");

    if ( score_a && score_b )
    {
        const bool same = same_package(score_a->header(), score_b->header());

        std::cout << "  game / score   store-a: " << score_a->content<int>() << "   store-b: " << score_b->content<int>()
                  << "   same header: " << (same ? "yes" : "no") << "\n";

        passed = passed && same && score_b->content<int>() == 42;
    }
    else
    {
        std::cout << "  game / score missing from a store's history\n";
        passed = false;
    }

    const size_t cursor_a = a.pn.history_count("ui", "cursor");
    const size_t cursor_b = b.pn.history_count("ui", "cursor");

    std::cout << "  ui / cursor    store-a: " << cursor_a << " entry   store-b: " << cursor_b << " entries (local carrier)\n";

    passed = passed && cursor_a == 1 && cursor_b == 0;

    return passed;
}

}

///-----------------------------------------------------------------------------
///
int main
()
{
    std::cout << "prime::notification network example (basic)\n\n";

    const bool passed = run();

    std::cout << "\n── done ──────────────────────────────────────────────────────\n";
    std::cout << (passed ? "\n>>> TEST PASSED\n" : "\n>>> TEST FAILED\n");

    return passed ? 0 : 1;
}
