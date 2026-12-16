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
#include <thread>
#include <chrono>
#include <atomic>
#include <random>
#include <algorithm>
#include <unordered_map>
#include <numeric>  // for std::iota
#include <mutex>
#include <iomanip>  // for std::fixed, std::setprecision, std::setw, std::left, std::right

std::atomic<long long> total_processed{0};
std::unordered_map<std::string, std::atomic<long long>> carrier_processed;

std::chrono::steady_clock::time_point last_progress_time = std::chrono::steady_clock::now();
long long last_total = 0;

const std::vector<std::string> carriers = {"busA", "busB", "busC", "busD", "busE", "busF"};

const std::vector<std::string> test_topics = {
    "int_val", "float_val", "string_val", "list_val", "map_val", "mixed_val",
    "double_val", "bool_val", "vec_val", "pair_val", "large_vec", "recurse_chain",
    "set_val", "deque_val", "tuple_val", "optional_val", "variant_val",
    "array_val", "bitset_val", "unordered_map_val", "forward_list_val",
    "custom_struct_val", "big_mixed", "nested_list", "deep_map"
};

// CONTROL TEST INTENSITY HERE
const size_t NOTIFICATION_ROUNDS = 10000;  // 20=fast, 80=balanced, 300=stress

// CONTROL RECURSION DEPTH HERE (for recurse_chain)
const int MAX_RECURSION_DEPTH = 100;  // Change this to adjust max recursion depth (e.g., 5 for deeper)

thread_local std::mt19937 rng(std::random_device{}());   // one per thread: receivers call it from carrier threads

std::string random_carrier() {
    return carriers[rng() % carriers.size()];
}

bool random_sync() {
    return (rng() % 2) == 0;
}

// Guard against runaway callback → dispatch chains
std::atomic<long long> total_dispatched_from_callbacks{0};
const long long MAX_CALLBACK_DISPATCHES = 20000;

// Track deepest recursion level actually reached
std::atomic<int> max_recursion_depth_reached{0};

// Performance metrics: time per topic
std::unordered_map<std::string, double> topic_total_time_ms;  // total processing time in ms per topic
std::unordered_map<std::string, long long> topic_count;       // count of callbacks per topic
std::mutex metrics_mutex;

struct Ping : public prime::receiver {
    Ping() {
        auto& pn = prime::notification::default_instance();
        for (const auto& c : carriers)
            for (const auto& t : test_topics)
                pn.bind(c, t, prime::make_handle(&Ping::on_response, *this));
    }

    void on_response(const prime::package& pkg) {
        auto start = std::chrono::steady_clock::now();

        ++total_processed;
        carrier_processed[pkg.header().carrier]++;

        // Very light work
        volatile double sum = 0;
        for (int i = 0; i < 4000; ++i) sum += std::sin(i * 0.01);

        auto end = std::chrono::steady_clock::now();
        double duration_ms = std::chrono::duration<double, std::milli>(end - start).count();

        std::lock_guard<std::mutex> lock(metrics_mutex);
        topic_total_time_ms[pkg.header().topic] += duration_ms;
        topic_count[pkg.header().topic]++;
    }
};

struct Pong : public prime::receiver {
    Pong() {
        auto& pn = prime::notification::default_instance();
        for (const auto& c : carriers)
            for (const auto& t : test_topics)
                pn.bind(c, t, prime::make_handle(&Pong::on_request, *this));
    }

    void on_request(const prime::package& pkg) {
        auto start = std::chrono::steady_clock::now();

        ++total_processed;
        carrier_processed[pkg.header().carrier]++;

        // Very light work
        volatile double sum = 0;
        for (int i = 0; i < 4000; ++i) sum += std::cos(i * 0.01);

        const auto& hdr = pkg.header();
        auto& pn = prime::notification::default_instance();

        if (hdr.topic == "recurse_chain") {
            int depth = pkg.content<int>();

            // Update max depth reached (atomic max)
            int current = max_recursion_depth_reached.load();
            while (depth > current) {
                if (max_recursion_depth_reached.compare_exchange_weak(current, depth)) {
                    break;
                }
            }

            if (depth < MAX_RECURSION_DEPTH && total_dispatched_from_callbacks < MAX_CALLBACK_DISPATCHES) {
                ++total_dispatched_from_callbacks;
                pn.dispatch(hdr.carrier, "recurse_chain", depth + 1);
            }

            // Return to avoid further processing
            auto end = std::chrono::steady_clock::now();
            double duration_ms = std::chrono::duration<double, std::milli>(end - start).count();
            std::lock_guard<std::mutex> lock(metrics_mutex);
            topic_total_time_ms[pkg.header().topic] += duration_ms;
            topic_count[pkg.header().topic]++;
            return;
        }

        if (total_dispatched_from_callbacks >= MAX_CALLBACK_DISPATCHES) {
            auto end = std::chrono::steady_clock::now();
            double duration_ms = std::chrono::duration<double, std::milli>(end - start).count();
            std::lock_guard<std::mutex> lock(metrics_mutex);
            topic_total_time_ms[pkg.header().topic] += duration_ms;
            topic_count[pkg.header().topic]++;
            return;
        }

        std::string reply_c = random_carrier();

        if (hdr.topic == "int_val") {
            int v = pkg.content<int>();
            if (v < 50) {
                ++total_dispatched_from_callbacks;
                pn.dispatch(reply_c, "int_val", v + 1);
            }
        }
        else if (hdr.topic == "large_vec") {
            auto v = pkg.content<std::vector<float>>();
            if (v.size() < 30000) {
                v.resize(v.size() + 1000, -1.0f);
                ++total_dispatched_from_callbacks;
                pn.dispatch(reply_c, "large_vec", std::move(v));
            }
        }

        auto end = std::chrono::steady_clock::now();
        double duration_ms = std::chrono::duration<double, std::milli>(end - start).count();

        std::lock_guard<std::mutex> lock(metrics_mutex);
        topic_total_time_ms[pkg.header().topic] += duration_ms;
        topic_count[pkg.header().topic]++;
    }
};

std::vector<std::unique_ptr<Ping>> pings(1);
std::vector<std::unique_ptr<Pong>> pongs(1);

void print_progress()
{
    auto now = std::chrono::steady_clock::now();
    auto dur = std::chrono::duration_cast<std::chrono::seconds>(now - last_progress_time).count();

    long long cur = total_processed;
    long long delta = cur - last_total;

    std::cout << "[PROGRESS] +" << dur << "s | processed: " << cur << " (+" << delta << ")\n"
              << "  Carriers: ";
    for (const auto& c : carriers) {
        std::cout << c << "=" << carrier_processed[c].load() << " ";
    }
    std::cout << "\n";

    last_progress_time = now;
    last_total = cur;
}

int main()
{
    std::cout << "prime::notification - SCALED ROBUSTNESS TEST\n"
              << "Rounds: " << NOTIFICATION_ROUNDS
              << " | Carriers: " << carriers.size()
              << " | Topics: " << test_topics.size()
              << " | Receivers: " << (pings.size() + pongs.size()) << "\n\n";

    auto& pn = prime::notification::default_instance();

    for (const auto& c : carriers) pn.carrier_register(c);

    // History for accurate sent count
    for (const auto& c : carriers)
    {
        pn.history_active(c, true);
        pn.history_limit(c, 0);
    }

    for (auto& p : pings) p = std::make_unique<Ping>();
    for (auto& p : pongs) p = std::make_unique<Pong>();

    for (const auto& c : carriers) carrier_processed[c] = 0;

    std::cout << "Starting...\n\n";
    last_progress_time = std::chrono::steady_clock::now();

    for (size_t r = 0; r < NOTIFICATION_ROUNDS; ++r) {
        if (r % 50 == 0 && r > 0)
            std::cout << "[ROUND " << r << "] Requests so far: " << (r * test_topics.size()) << "\n";

        for (const auto& topic : test_topics) {
            std::string src = random_carrier();
            bool fwd = random_sync();

            if (topic == "large_vec") {
                std::vector<float> data(8000);
                std::iota(data.begin(), data.end(), static_cast<float>(r));
                fwd ? pn.forward(src, topic, std::move(data))
                    : pn.dispatch(src, topic, std::move(data));
            } else if (topic == "recurse_chain" && r % 8 == 0) {
                fwd ? pn.forward(src, topic, 0)
                    : pn.dispatch(src, topic, 0);
            } else if (topic == "int_val") {
                fwd ? pn.forward(src, topic, static_cast<int>(r))
                    : pn.dispatch(src, topic, static_cast<int>(r));
            } else {
                fwd ? pn.forward(src, topic)
                    : pn.dispatch(src, topic);
            }
        }
    }

    std::cout << "\nAll sent. Waiting for delivery...\n";

    // Calculate expected callbacks using history
    long long total_sent = 0;
    for (const auto& t : test_topics) {
        for (const auto& c : carriers) {
            total_sent += pn.history_count(c, t);
        }
    }
    long long expected = total_sent * (pings.size() + pongs.size());

    std::cout << "Expected callbacks (from history): " << expected << "\n";

    // Wait until we reach expected count or timeout
    const int MAX_WAIT_SECONDS = 30;
    int waited = 0;

    while (total_processed < expected && waited < MAX_WAIT_SECONDS) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        print_progress();
        waited++;
    }

    print_progress();

    if (total_processed >= expected) {
        std::cout << "\nAll expected callbacks received.\n";
    } else {
        std::cout << "\nTimeout after " << MAX_WAIT_SECONDS << " seconds.\n"
                  << "Processed: " << total_processed << " / " << expected << " expected\n";
    }

    // Final report using history
    std::unordered_map<std::string, long long> topic_sent, carrier_sent;
    total_sent = 0;

    for (const auto& t : test_topics) {
        long long cnt = 0;
        for (const auto& c : carriers) {
            size_t hc = pn.history_count(c, t);
            cnt += hc;
            carrier_sent[c] += hc;
        }
        topic_sent[t] = cnt;
        total_sent += cnt;
    }

    expected = total_sent * (pings.size() + pongs.size());

    std::cout << "\n=== FINAL REPORT ===\n"
              << "Rounds: " << NOTIFICATION_ROUNDS << "\n"
              << "Base sent (history): " << total_sent << "\n"
              << "Expected callbacks: " << expected << "\n"
              << "Actual processed:   " << total_processed.load() << "\n"
              << "Dispatches from callbacks: " << total_dispatched_from_callbacks.load() << "\n"
              << "Configured max recursion depth: " << MAX_RECURSION_DEPTH << "\n"
              << "Maximum recursion depth actually reached: " << max_recursion_depth_reached.load() << "\n\n"
              << "Per topic sent:\n";
    for (const auto& [t, c] : topic_sent) std::cout << "  " << t << ": " << c << "\n";

    std::cout << "\nPer carrier sent:\n";
    for (const auto& [c, cnt] : carrier_sent) std::cout << "  " << c << ": " << cnt << "\n";

    // Performance table
    std::cout << "\nPerformance Metrics per Topic\n"
              << std::fixed << std::setprecision(3);

    std::cout << "┌────────────────────────────┬────────────────┬────────────────┬────────────────┐\n"
              << "│ Topic                      │ Callback Count │ Average Time   │ Total Time     │\n"
              << "│                            │                │ (ms)           │ (ms)           │\n"
              << "├────────────────────────────┼────────────────┼────────────────┼────────────────┤\n";

    double grand_total_ms = 0.0;

    for (const auto& t : test_topics)
    {
        long long count = topic_count[t];
        if (count > 0)
        {
            double total_ms = topic_total_time_ms[t];
            double avg_ms = total_ms / count;
            grand_total_ms += total_ms;

            std::cout << "│ " << std::left << std::setw(26) << t.substr(0, 26)
                      << " │ " << std::right << std::setw(14) << count
                      << " │ " << std::right << std::setw(14) << std::setprecision(6) << avg_ms
                      << " │ " << std::right << std::setw(14) << std::setprecision(3) << total_ms << " │\n";
        }
        else
        {
            std::cout << "│ " << std::left << std::setw(26) << t.substr(0, 26)
                      << " │ " << std::right << std::setw(14) << "0"
                      << " │ " << std::right << std::setw(14) << "N/A"
                      << " │ " << std::right << std::setw(14) << "0.000" << " │\n";
        }
    }

    std::cout << "├────────────────────────────┼────────────────┼────────────────┼────────────────┤\n"
              << "│ **Grand Total**            │ " << std::right << std::setw(14) << total_processed.load()
              << " │ " << std::right << std::setw(14) << "-"
              << " │ " << std::right << std::setw(14) << grand_total_ms << " │\n"
              << "└────────────────────────────┴────────────────┴────────────────┴────────────────┘\n";

    if (total_processed >= expected * 0.95 && total_processed <= expected * 1.3) {
        std::cout << "\n>>> TEST PASSED (reasonable callback count)\n";
    } else {
        std::cout << "\n>>> TEST FAILED or incomplete\n";
    }

    return 0;
}
