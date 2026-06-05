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

#include "prime_notification.h"
#include <iostream>
#include <vector>
#include <string>
#include <chrono>
#include <atomic>
#include <iomanip>

std::atomic<long long> total_processed{0};

const std::string CARRIER = "perf_bus";
const std::string TOPIC   = "perf_topic";

const size_t NOTIFICATION_ROUNDS = 1'000'000;

const std::vector<size_t> SLOT_COUNTS = {1, 10, 50, 100};

struct TestReceiver : public prime::receiver {
    void on_perf(const prime::package&) {
        total_processed.fetch_add(1, std::memory_order_relaxed);
    }
};

struct Result {
    size_t slots;
    bool is_forward;
    double total_ms;
    double ns_per_emission;
    double ns_per_slot_invocation;
    long long callbacks_invoked;
};

std::string format_ns(double ns) {
    if (ns < 1000)
        return std::to_string(static_cast<long long>(ns)) + " ns";
    if (ns < 1e6)
        return std::to_string(static_cast<long long>(ns / 1000)) + " us";
    return std::to_string(static_cast<long long>(ns / 1000)) + " us";
}

void run_single_test(prime::notification& pn, size_t num_slots, bool use_forward, Result& out) {
    total_processed.store(0);

    std::vector<TestReceiver> receivers(num_slots);
    std::vector<prime::binding_id> ids;
    ids.reserve(num_slots);

    for (auto& rec : receivers) {
        auto id = pn.bind(CARRIER, TOPIC, prime::make_handle(&TestReceiver::on_perf, rec));
        ids.push_back(id);
    }

    long long expected = static_cast<long long>(NOTIFICATION_ROUNDS) * num_slots;

    auto start = std::chrono::high_resolution_clock::now();

    for (size_t i = 0; i < NOTIFICATION_ROUNDS; ++i) {
        int payload = 42;
        if (use_forward) {
            pn.forward(CARRIER, TOPIC, payload);
        } else {
            pn.dispatch(CARRIER, TOPIC, payload);
        }
    }

    if (!use_forward) {
        auto wait_start = std::chrono::steady_clock::now();
        while (total_processed.load() < expected) {
            if (std::chrono::steady_clock::now() - wait_start > std::chrono::seconds(60)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }

    auto end = std::chrono::high_resolution_clock::now();
    auto duration_ms = std::chrono::duration<double, std::milli>(end - start).count();

    double ns_per_emission = duration_ms * 1'000'000.0 / NOTIFICATION_ROUNDS;
    double ns_per_slot_invocation = ns_per_emission / num_slots;

    out = { num_slots, use_forward, duration_ms, ns_per_emission, ns_per_slot_invocation, total_processed.load() };

    for (auto id : ids) pn.unbind(CARRIER, TOPIC, id);
}

int main() {
    prime::notification& pn = prime::notification::default_instance();
    pn.carrier_register(CARRIER);

    std::cout << "Prime Notification Performance Benchmark\n";
    std::cout << "Rounds per test: " << NOTIFICATION_ROUNDS << "\n";
    std::cout << "----------------------------------------\n\n";

    std::vector<Result> results;

    for (size_t slots : SLOT_COUNTS) {
        Result r_sync, r_async;

        std::cout << "Testing " << slots << " slots (sync)...\n";
        run_single_test(pn, slots, true, r_sync);
        results.push_back(r_sync);

        std::cout << "Testing " << slots << " slots (async)...\n";
        run_single_test(pn, slots, false, r_async);
        results.push_back(r_async);

        std::cout << "\n";
    }

    pn.carrier_unregister(CARRIER);

    // ────────────────────────────────────────────────
    // Beautiful table – same style as prime_notification_robust.cpp
    // ────────────────────────────────────────────────
    std::cout << "\n";
    std::cout << "┌────────────┬──────────────────┬────────────────┬──────────────────┬─────────────────────────┬───────────────┐\n";
    std::cout << "│ Slots      │ Mode             │ Total time     │ sec per emission │ sec per slot invocation │ Callbacks     │\n";
    std::cout << "├────────────┼──────────────────┼────────────────┼──────────────────┼─────────────────────────┼───────────────┤\n";

    for (const auto& r : results) {
        std::string total_str;
        {
            std::stringstream ss;
            ss << std::fixed << std::setprecision(1) << r.total_ms << " ms";
            total_str = ss.str();
        }

        std::cout << "│ " << std::right << std::setw(10) << r.slots
                  << " │ " << std::left  << std::setw(16) << (r.is_forward ? "Forward (sync)" : "Dispatch (async)")
                  << " │ " << std::right << std::setw(14) << total_str
                  << " │ " << std::right << std::setw(16) << format_ns(r.ns_per_emission)
                  << " │ " << std::right << std::setw(23) << format_ns(r.ns_per_slot_invocation)
                  << " │ " << std::right << std::setw(13) << r.callbacks_invoked << " │\n";
    }

    std::cout << "└────────────┴──────────────────┴────────────────┴──────────────────┴─────────────────────────┴───────────────┘\n";

    return 0;
}
