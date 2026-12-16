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

// Sharing performance over loopback.
//
//   Throughput  store-a dispatches a burst of small packages on a shared carrier;
//               store-b counts them in. Target (B3): at least 10,000 a second.
//   Latency     packages are published at a steady pace; store-b measures how
//               long each took from its timestamp to its receiver. Target (B3):
//               under 1 ms at p99.
//   Local cost  forward() on a local carrier with no transport, then with a
//               remote transport registered. Local carriers never leave the
//               store, but every publish now asks the transport whether its
//               carrier is shared.
//
// The loopback transport runs in one process, so these numbers measure Prime's
// own work (framing, encoding, queues, threads), not a network. The example
// fails only if packages are lost; the targets are reported, not enforced.

#include "prime_notification.h"
#include "prime_loopback.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace
{

constexpr int BURST      = 50'000;      ///< packages in the throughput burst
constexpr int PACED      = 5'000;       ///< packages in the latency run
constexpr int PACE_US    = 200;         ///< interval between paced packages
constexpr int LOCAL_RUNS = 1'000'000;   ///< forwards in each local run

/// @brief Poll a condition until it holds or the timeout passes.
///
template <typename Predicate>
bool wait_until ( Predicate &&pred, std::chrono::milliseconds timeout = std::chrono::seconds(30) )
{
    const auto start = std::chrono::steady_clock::now();

    while ( std::chrono::steady_clock::now() - start < timeout )
    {
        if ( pred() )
            return true;

        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    return false;
}

/// @brief Microseconds since the epoch, on the same clock as the default timestamper.
///
uint64_t now_us ()
{
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

/// @brief One store with a shared "bench" carrier.
///
struct store : public prime::receiver
{
    /// @brief Register the shared carrier and join the network.
    store ( const std::string &name, const std::shared_ptr<prime::loopback_hub> &hub )
    {
        pn.carrier_register("bench", prime::carrier_options{true});
        pn.bind("bench", "tick", prime::make_handle(&store::on_tick, *this));

        net = hub->connect();
        net->settings().node_id             = name;
        net->settings().discovery_window_us = 300'000;  // short for the example (default 2 s)
        net->settings().queue_size          = 100'000;  // room for the whole burst (default 10,000)

        pn.transport_register(net);
        pn.bind("prime.status", "sync_finished", prime::make_handle(&store::on_synced, *this));
        net->open();
    }

    /// @brief Unbind before the members go, then leave the network.
    ~store ()
    {
        unbind_all();
        pn.transport_unregister(net);
    }

    /// @brief Count packages from other stores, recording their latency while asked to.
    void on_tick ( const prime::package &pkg )
    {
        if ( pkg.header().origin == net->node_id() )
            return;

        if ( measuring )
            latencies.push_back(now_us() - pkg.header().timestamp_us);   // only this carrier's thread writes

        ++received;
    }

    /// @brief The shared carrier has synchronised.
    void on_synced ( const prime::package & )
    {
        synced = true;
    }

    prime::notification                         pn;                 ///< the store
    std::shared_ptr<prime::loopback_transport>  net;                ///< its transport
    std::atomic<int>                            received{0};        ///< packages from other stores
    std::atomic<bool>                           synced{false};      ///< "bench" has synchronised
    std::atomic<bool>                           measuring{false};   ///< record latencies
    std::vector<uint64_t>                       latencies;          ///< µs from timestamp to receiver
};

/// @brief Value at the given fraction of a sorted list.
///
uint64_t percentile ( const std::vector<uint64_t> &sorted, double fraction )
{
    if ( sorted.empty() )
        return 0;

    return sorted[std::min(sorted.size() - 1, static_cast<size_t>(fraction * sorted.size()))];
}

/// @brief Seconds taken by LOCAL_RUNS forwards on a local carrier.
///
double local_run ( prime::notification &pn )
{
    const auto start = std::chrono::steady_clock::now();

    for ( int i = 0; i < LOCAL_RUNS; ++i )
        pn.forward("local", "tick", i);

    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

///-----------------------------------------------------------------------------
/// The scenario; the stores are gone by the time it returns.
///
bool run
()
{
    bool passed = true;

    std::cout << std::fixed << std::setprecision(1);

    {
        auto hub = prime::loopback_hub::create();
        store a("store-a", hub);
        store b("store-b", hub);
        passed = wait_until([&]{ return a.synced && b.synced; }) && passed;

        // ─────────────────────────────────────────────────────────────────────
        // Throughput: a burst of dispatches.
        // ─────────────────────────────────────────────────────────────────────

        std::cout << "── throughput ────────────────────────────────────────────────\n\n";

        const auto start = std::chrono::steady_clock::now();

        for ( int i = 0; i < BURST; ++i )
            a.pn.dispatch("bench", "tick", i);

        const bool all = wait_until([&]{ return b.received == BURST; });
        const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        const double rate = b.received / secs;

        std::cout << "  " << b.received << " of " << BURST << " packages in " << secs * 1000 << " ms\n"
                  << "  " << rate << " packages a second   (target 10,000: " << (rate >= 10'000 ? "met" : "not met") << ")\n\n";

        passed = passed && all;

        // ─────────────────────────────────────────────────────────────────────
        // Latency: a steady pace, measured at store-b's receiver.
        // ─────────────────────────────────────────────────────────────────────

        std::cout << "── latency ───────────────────────────────────────────────────\n\n";

        b.received = 0;
        b.latencies.reserve(PACED);
        b.measuring = true;

        auto next = std::chrono::steady_clock::now();

        for ( int i = 0; i < PACED; ++i )
        {
            a.pn.forward("bench", "tick", i);
            next += std::chrono::microseconds(PACE_US);
            std::this_thread::sleep_until(next);
        }

        const bool paced = wait_until([&]{ return b.received == PACED; });
        b.measuring = false;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));

        std::vector<uint64_t> sorted = b.latencies;
        std::sort(sorted.begin(), sorted.end());

        const uint64_t p99 = percentile(sorted, 0.99);

        std::cout << "  " << sorted.size() << " packages, one every " << PACE_US << " µs\n"
                  << "  p50 " << percentile(sorted, 0.50) << " µs   p99 " << p99 << " µs   max "
                  << (sorted.empty() ? 0 : sorted.back()) << " µs   (target p99 under 1,000 µs: "
                  << (p99 < 1'000 ? "met" : "not met") << ")\n\n";

        passed = passed && paced;
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Local cost: a local carrier with no transport, then with one registered.
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── local carrier ─────────────────────────────────────────────\n\n";
    {
        prime::notification pn;
        std::atomic<int> count{0};

        pn.carrier_register("local");
        pn.bind("local", "tick", prime::make_handle([&count](const prime::package &) { ++count; }));

        local_run(pn);                                  // warm up
        const double without = local_run(pn);

        auto hub = prime::loopback_hub::create();
        auto net = hub->connect();
        net->settings().discovery_window_us = 300'000;
        pn.transport_register(net);
        net->open();

        const double with = local_run(pn);

        pn.transport_unregister(net);

        std::cout << "  " << LOCAL_RUNS << " forwards, no transport:          " << without * 1000 << " ms\n"
                  << "  " << LOCAL_RUNS << " forwards, transport registered:  " << with * 1000 << " ms   ("
                  << std::showpos << (with / without - 1.0) * 100 << std::noshowpos << " %)\n";

        passed = passed && count == 3 * LOCAL_RUNS;
    }

    return passed;
}

}

///-----------------------------------------------------------------------------
///
int main
()
{
    std::cout << "prime::notification network example (performance)\n\n";

    const bool passed = run();

    std::cout << "\n── done ──────────────────────────────────────────────────────\n";
    std::cout << (passed ? "\n>>> TEST PASSED\n" : "\n>>> TEST FAILED\n");

    return passed ? 0 : 1;
}
