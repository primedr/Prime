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

// Reconnecting: closing and reopening a transport.
//
//   1. Offline queue. store-a's network goes down. What it publishes meanwhile is
//      delivered in store-a at once and held; it is sent, in order, when the
//      network is back and store-a has synchronised again.
//   2. A late arrival. While store-a was away, store-b published a newer value
//      on the same topic. store-a's held values reach store-b after it, so
//      store-b receives them flagged late: they go into history in timestamp
//      order, and store-b's current value stays the newer one. store-a catches
//      up on that newer value when it synchronises.
//   3. Catching up. store-b's network goes down and store-a publishes. When
//      store-b reopens it synchronises and receives only what is newer than
//      what it holds.
//
// Both stores end with the same history and the same current value.

#include "prime_notification.h"
#include "prime_loopback.h"

#include <atomic>
#include <chrono>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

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

/// @brief One store, printing what it receives and the sharing events it sees.
///
struct store : public prime::receiver
{
    /// @brief Register the shared carrier, bind receivers and events, and join the network.
    store ( const std::string &name, const std::shared_ptr<prime::loopback_hub> &hub )
    : name_(name)
    {
        pn.carrier_register("game", prime::carrier_options{true});
        pn.history_active("game");
        pn.history_limit("game", 0);    // keep everything, to show the order

        pn.bind("game", "position", prime::make_handle(&store::on_package, *this));

        net = hub->connect();
        net->settings().node_id             = name;
        net->settings().discovery_window_us = 300'000;  // short for the example (default 2 s)

        pn.transport_register(net);

        for ( const char *event : { "transport_opened", "transport_closed", "sync_finished" } )
            pn.bind("prime.status", event, prime::make_handle(&store::on_event, *this));

        net->open();
    }

    /// @brief Unbind before the members go, then leave the network.
    ~store ()
    {
        unbind_all();
        pn.transport_unregister(net);
    }

    /// @brief A package on the shared carrier.
    void on_package ( const prime::package &pkg )
    {
        const auto &hdr = pkg.header();

        cout_lock guard;
        std::cout << "  [" << name_ << "] position = " << pkg.content<int>() << "   from " << hdr.origin
                  << (hdr.has(prime::pkg_flag::LATE)       ? "   LATE (older than the current value)" : "")
                  << (hdr.has(prime::pkg_flag::SYNC_REPLY) ? "   (synchronisation)" : "") << "\n";
    }

    /// @brief A sharing event on prime.status.
    void on_event ( const prime::package &pkg )
    {
        const std::string  &topic   = pkg.header().topic;
        const prime::value &details = pkg.content<prime::value>();

        {
            cout_lock guard;
            std::cout << "  [" << name_ << "] event " << topic;

            if ( topic == "sync_finished" )
            {
                const prime::value *from     = details.find("from");
                const prime::value *received = details.find("received");
                std::cout << ": from " << (from && !from->as_string().empty() ? from->as_string() : std::string("no one"))
                          << ", " << (received ? received->as_int() : 0) << " value(s)";
            }

            std::cout << "\n";
        }

        if ( topic == "sync_finished" )
            ++synced;
    }

    /// @brief Values in this store's history, oldest first by timestamp.
    std::vector<int> history ()
    {
        std::vector<int> values;
        for ( const auto &pkg : pn.history_list("game", "position") )
            values.push_back(pkg.content<int>());
        return values;
    }

    /// @brief Print this store's history and current value.
    void print_history ()
    {
        cout_lock guard;
        std::cout << "  " << name_ << " history:";

        for ( int v : history() )
            std::cout << " " << v;

        auto last = pn.history_last("game", "position");
        std::cout << "   current: " << (last ? last->content<int>() : -1) << "\n";
    }

    std::string                                 name_;          ///< store name, also its node id
    prime::notification                         pn;             ///< the store
    std::shared_ptr<prime::loopback_transport>  net;            ///< its transport
    std::atomic<int>                            synced{0};      ///< synchronisations finished
};

///-----------------------------------------------------------------------------
/// The scenario; the stores are gone by the time it returns.
///
bool run
()
{
    bool passed = true;
    auto hub = prime::loopback_hub::create();

    std::cout << "── start-up ──────────────────────────────────────────────────\n\n";

    store a("store-a", hub);
    store b("store-b", hub);
    passed = wait_until([&]{ return a.synced == 1 && b.synced == 1; }) && passed;

    a.pn.forward("game", "position", 1);
    passed = wait_until([&]{ return b.pn.history_count("game", "position") == 1; }) && passed;

    // ─────────────────────────────────────────────────────────────────────────
    // 1 and 2. store-a goes offline and keeps publishing; store-b publishes a
    // newer value while store-a is away.
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "\n── store-a offline: publishes are held ───────────────────────\n\n";

    a.net->close();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    a.pn.forward("game", "position", 2);
    a.pn.forward("game", "position", 3);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    std::cout << "\n── store-b publishes a newer value meanwhile ─────────────────\n\n";

    b.pn.forward("game", "position", 10);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    std::cout << "\n── store-a back online ───────────────────────────────────────\n\n";

    const int a_synced = a.synced;
    a.net->open();
    passed = wait_until([&]{ return a.synced > a_synced; }) && passed;
    passed = wait_until([&]{ return b.pn.history_count("game", "position") == 4 && a.pn.history_count("game", "position") == 4; }) && passed;
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    std::cout << "\n";
    a.print_history();
    b.print_history();

    // ─────────────────────────────────────────────────────────────────────────
    // 3. store-b goes offline and misses a publish; it catches up on reopening.
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "\n── store-b offline, store-a publishes ────────────────────────\n\n";

    b.net->close();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    a.pn.forward("game", "position", 20);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    std::cout << "\n── store-b back online: catches up ───────────────────────────\n\n";

    const int b_synced = b.synced;
    b.net->open();
    passed = wait_until([&]{ return b.synced > b_synced; }) && passed;
    passed = wait_until([&]{ auto p = b.pn.history_last("game", "position"); return p && p->content<int>() == 20; }) && passed;
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    std::cout << "\n";
    a.print_history();
    b.print_history();

    const std::vector<int> expected{1, 2, 3, 10, 20};
    passed = passed && a.history() == expected && b.history() == expected;

    return passed;
}

}

///-----------------------------------------------------------------------------
///
int main
()
{
    std::cout << "prime::notification network example (reconnect)\n\n";

    const bool passed = run();

    std::cout << "\n── done ──────────────────────────────────────────────────────\n";
    std::cout << (passed ? "\n>>> TEST PASSED\n" : "\n>>> TEST FAILED\n");

    return passed ? 0 : 1;
}
