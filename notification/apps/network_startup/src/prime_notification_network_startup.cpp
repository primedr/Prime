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

// Start-up: a late joiner discovering peers and synchronising.
//
// store-a starts alone: nobody answers its announcement, so after the discovery
// window it treats itself as first. store-b joins and synchronises from it. Both
// publish. store-c joins later still: it finds both, synchronises every shared
// carrier from the oldest store (store-a) and ends up holding every current
// value. Every step is visible as an event on the local prime.status carrier,
// and remote_transport::peers() lists the stores each one knows. Finally
// store-b leaves, and the others see it go.

#include "prime_notification.h"
#include "prime_loopback.h"

#include <algorithm>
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

/// @brief Text of a field in an event's details, or empty.
///
std::string text ( const prime::value &details, const char *key )
{
    const prime::value *v = details.find(key);

    if ( !v )
        return std::string();

    return v->is_string() ? v->as_string() : std::to_string(v->as_int());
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
        pn.history_active("game");      // what a joining store synchronises comes from history

        for ( const char *topic : { "player", "score", "level" } )
            pn.bind("game", topic, prime::make_handle(&store::on_package, *this));

        net = hub->connect();
        net->settings().node_id             = name;
        net->settings().discovery_window_us = 300'000;  // short for the example (default 2 s)

        pn.transport_register(net);

        for ( const char *event : { "discovery_finished", "peer_joined", "peer_left", "sync_started", "sync_finished" } )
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
        std::cout << "  [" << name_ << "] game / " << hdr.topic << " = " << pkg.content<int>()
                  << "   from " << hdr.origin
                  << (hdr.has(prime::pkg_flag::SYNC_REPLY) ? "   (synchronisation)" : "") << "\n";
    }

    /// @brief A sharing event on prime.status.
    void on_event ( const prime::package &pkg )
    {
        const std::string    &topic   = pkg.header().topic;
        const prime::value   &details = pkg.content<prime::value>();

        {
            cout_lock guard;
            std::cout << "  [" << name_ << "] event " << topic;

            if ( topic == "discovery_finished" )
                std::cout << ": " << text(details, "peers") << " peer(s) found";
            else if ( topic == "sync_started" )
                std::cout << ": " << text(details, "carrier") << " asks " << text(details, "from");
            else if ( topic == "sync_finished" )
            {
                const std::string from = text(details, "from");
                std::cout << ": " << text(details, "carrier") << " from "
                          << (from.empty() ? std::string("no one") : from)
                          << ", " << text(details, "received") << " value(s)";
            }
            else
                std::cout << ": " << text(details, "node");

            std::cout << "\n";
        }

        if ( topic == "sync_finished" )
            ++synced;
    }

    /// @brief Print the peers this store knows.
    void print_peers ()
    {
        const auto now = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();

        cout_lock guard;
        std::cout << "  " << name_ << " knows:";

        auto peers = net->peers();
        std::sort(peers.begin(), peers.end(), [](const prime::peer_info &x, const prime::peer_info &y) { return x.node < y.node; });

        if ( peers.empty() )
            std::cout << " no one";

        for ( const auto &p : peers )
            std::cout << "  " << p.node << " (heard " << (now - static_cast<int64_t>(p.last_heard_us)) / 1000 << " ms ago)";

        std::cout << "\n";
    }

    /// @brief Node ids of the peers this store knows, sorted.
    std::vector<std::string> peer_ids ()
    {
        std::vector<std::string> ids;
        for ( const auto &p : net->peers() )
            ids.push_back(p.node);
        std::sort(ids.begin(), ids.end());
        return ids;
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

    // ─────────────────────────────────────────────────────────────────────────
    // store-a starts alone: nobody answers, so after the discovery window it
    // is the first store and synchronises from no one.
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── store-a starts alone ──────────────────────────────────────\n\n";

    store a("store-a", hub);
    passed = wait_until([&]{ return a.synced == 1; }) && passed;

    a.pn.forward("game", "player", 1);
    a.pn.forward("game", "score", 100);

    // ─────────────────────────────────────────────────────────────────────────
    // store-b joins: it finds store-a and synchronises from it.
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "\n── store-b joins ─────────────────────────────────────────────\n\n";

    auto b = std::make_unique<store>("store-b", hub);
    passed = wait_until([&]{ return b->synced == 1; }) && passed;

    b->pn.forward("game", "level", 3);
    b->pn.forward("game", "score", 250);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    // ─────────────────────────────────────────────────────────────────────────
    // store-c joins later: it finds both and synchronises from the oldest,
    // store-a, which holds every current value by now.
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "\n── store-c joins later ───────────────────────────────────────\n\n";

    store c("store-c", hub);
    passed = wait_until([&]{ return c.synced == 1; }) && passed;
    passed = wait_until([&]{ return c.pn.history_count("game", "score") >= 1 && c.pn.history_count("game", "level") >= 1; }) && passed;
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    std::cout << "\n── what store-c holds ────────────────────────────────────────\n\n";

    for ( const char *topic : { "player", "score", "level" } )
    {
        auto last = c.pn.history_last("game", topic);
        std::cout << "  game / " << topic << " = " << (last ? std::to_string(last->content<int>()) : std::string("(none)")) << "\n";
    }

    auto value_of = [&](const char *topic) { auto p = c.pn.history_last("game", topic); return p ? p->content<int>() : -1; };
    passed = passed && value_of("player") == 1 && value_of("score") == 250 && value_of("level") == 3;

    std::cout << "\n── peers ─────────────────────────────────────────────────────\n\n";

    passed = wait_until([&]{ return a.peer_ids().size() == 2 && b->peer_ids().size() == 2 && c.peer_ids().size() == 2; }) && passed;
    a.print_peers();
    b->print_peers();
    c.print_peers();

    // ─────────────────────────────────────────────────────────────────────────
    // store-b leaves: it announces leaving, and the others drop it at once.
    // (A store that disappears without leaving is dropped after the peer timeout.)
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "\n── store-b leaves ────────────────────────────────────────────\n\n";

    b.reset();
    passed = wait_until([&]{ return a.peer_ids() == std::vector<std::string>{"store-c"}
                                 && c.peer_ids() == std::vector<std::string>{"store-a"}; }) && passed;
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    std::cout << "\n";
    a.print_peers();
    c.print_peers();

    return passed;
}

}

///-----------------------------------------------------------------------------
///
int main
()
{
    std::cout << "prime::notification network example (start-up)\n\n";

    const bool passed = run();

    std::cout << "\n── done ──────────────────────────────────────────────────────\n";
    std::cout << (passed ? "\n>>> TEST PASSED\n" : "\n>>> TEST FAILED\n");

    return passed ? 0 : 1;
}
