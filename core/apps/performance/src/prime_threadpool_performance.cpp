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

#include "prime_threadpool.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <sstream>
#include <string>
#include <vector>

using namespace prime;
using namespace std::chrono_literals;

// ─────────────────────────────────────────────────────────────────────────────
// CONTROL TEST INTENSITY HERE
// ─────────────────────────────────────────────────────────────────────────────
const size_t JOB_ROUNDS       = 100'000;    // total jobs per throughput test
const size_t LATENCY_ROUNDS   = 10'000;     // jobs per latency sample
const size_t PRIORITY_ROUNDS  = 5'000;      // jobs for priority overhead test — single-threaded,
                                             // so keep lower than JOB_ROUNDS to avoid mutex contention
const std::vector<size_t> THREAD_COUNTS = { 1, 2, 4, 8 };

// ─────────────────────────────────────────────────────────────────────────────
// Helpers
// ─────────────────────────────────────────────────────────────────────────────

std::string fmt_ns ( double ns )
{
    std::ostringstream ss;
    if (ns < 1000.0)
        ss << std::fixed << std::setprecision(0) << ns << " ns";
    else if (ns < 1e6)
        ss << std::fixed << std::setprecision(1) << ns / 1000.0 << " µs";
    else
        ss << std::fixed << std::setprecision(1) << ns / 1e6 << " ms";
    return ss.str();
}

std::string fmt_throughput ( double jobs_per_sec )
{
    std::ostringstream ss;
    if (jobs_per_sec >= 1e6)
        ss << std::fixed << std::setprecision(2) << jobs_per_sec / 1e6 << "M jobs/s";
    else if (jobs_per_sec >= 1e3)
        ss << std::fixed << std::setprecision(1) << jobs_per_sec / 1e3 << "K jobs/s";
    else
        ss << std::fixed << std::setprecision(0) << jobs_per_sec << " jobs/s";
    return ss.str();
}

// ─────────────────────────────────────────────────────────────────────────────
// Test 1 — Throughput: empty jobs (measures pool overhead)
//
// Submits JOB_ROUNDS jobs that do no work.  Measures how fast the pool can
// dispatch, execute, and retire work items.
// ─────────────────────────────────────────────────────────────────────────────

struct ThroughputResult
{
    size_t  threads;
    size_t  jobs;
    double  total_ms;
    double  jobs_per_sec;
    double  ns_per_job;
};

ThroughputResult run_throughput ( size_t num_threads, size_t num_jobs )
{
    threadpool pool(num_threads);
    std::atomic<size_t> completed { 0 };

    auto start = std::chrono::high_resolution_clock::now();

    for (size_t i = 0; i < num_jobs; ++i)
    {
        pool.bind(make_handle([&completed](const std::atomic<bool>&, const prime::any&)
        {
            completed.fetch_add(1, std::memory_order_relaxed);
        }));
    }

    pool.wait();
    auto end = std::chrono::high_resolution_clock::now();

    double ms         = std::chrono::duration<double, std::milli>(end - start).count();
    double per_sec    = num_jobs / (ms / 1000.0);
    double ns_per_job = ms * 1e6 / num_jobs;

    return { num_threads, num_jobs, ms, per_sec, ns_per_job };
}

// ─────────────────────────────────────────────────────────────────────────────
// Test 2 — Throughput: CPU-bound jobs
//
// Jobs perform a small fixed-cost computation (sum of sines) to simulate
// real work.  Measures how well the pool utilises multiple cores.
// ─────────────────────────────────────────────────────────────────────────────

ThroughputResult run_cpu_throughput ( size_t num_threads, size_t num_jobs )
{
    threadpool pool(num_threads);
    std::atomic<size_t> completed { 0 };

    auto start = std::chrono::high_resolution_clock::now();

    for (size_t i = 0; i < num_jobs; ++i)
    {
        pool.bind(make_handle([&completed](const std::atomic<bool>&, const prime::any&)
        {
            // Small but non-trivial computation to prevent optimisation.
            volatile double acc = 0.0;
            for (int k = 0; k < 2000; ++k)
                acc += std::sin(static_cast<double>(k) * 0.001);
            (void)acc;
            completed.fetch_add(1, std::memory_order_relaxed);
        }));
    }

    pool.wait();
    auto end = std::chrono::high_resolution_clock::now();

    double ms         = std::chrono::duration<double, std::milli>(end - start).count();
    double per_sec    = num_jobs / (ms / 1000.0);
    double ns_per_job = ms * 1e6 / num_jobs;

    return { num_threads, num_jobs, ms, per_sec, ns_per_job };
}

// ─────────────────────────────────────────────────────────────────────────────
// Test 3 — Submission latency: time from bind() returning to job starting.
//
// Uses a single-threaded pool and measures the wall-clock time between
// bind() returning and the job's first instruction executing.  Gives a
// lower bound on scheduler latency.
// ─────────────────────────────────────────────────────────────────────────────

struct LatencyResult
{
    double mean_ns;
    double min_ns;
    double max_ns;
    double p99_ns;
};

LatencyResult run_latency ( size_t num_samples )
{
    // Single thread — one job runs at a time, no parallelism noise.
    threadpool pool(1);

    std::vector<double> latencies_ns;
    latencies_ns.reserve(num_samples);
    std::mutex latency_mtx;

    for (size_t i = 0; i < num_samples; ++i)
    {
        auto submit_time = std::chrono::high_resolution_clock::now();

        pool.bind(make_handle(
            [submit_time, &latencies_ns, &latency_mtx]
            (const std::atomic<bool>&, const prime::any&)
            {
                auto start_time = std::chrono::high_resolution_clock::now();
                double ns = std::chrono::duration<double, std::nano>(start_time - submit_time).count();
                std::lock_guard<std::mutex> lk(latency_mtx);
                latencies_ns.push_back(ns);
            }
        ));

        // Wait for each job to start before submitting the next, so we always
        // measure an idle pool (no queue depth artefacts).
        pool.wait();
    }

    std::sort(latencies_ns.begin(), latencies_ns.end());

    double sum  = std::accumulate(latencies_ns.begin(), latencies_ns.end(), 0.0);
    double mean = sum / static_cast<double>(latencies_ns.size());
    double min  = latencies_ns.front();
    double max  = latencies_ns.back();
    double p99  = latencies_ns[static_cast<size_t>(latencies_ns.size() * 0.99)];

    return { mean, min, max, p99 };
}

// ─────────────────────────────────────────────────────────────────────────────
// Test 4 — Priority ordering throughput.
//
// Mixes jobs at all five priority levels and verifies that higher-priority
// work always accounts for a greater share of early completions.  Also
// measures any overhead introduced by the priority queue.
// ─────────────────────────────────────────────────────────────────────────────

struct PriorityResult
{
    double total_ms;
    double ns_per_job;
    bool   ordering_correct;   // HIGHEST finished more than LOWEST in the first half
};

PriorityResult run_priority_throughput ( size_t num_threads, size_t num_jobs )
{
    threadpool pool(1);   // single thread to enforce strict ordering

    std::atomic<bool>    release    { false };
    std::atomic<int>     first_half { 0 };    // completions before half-way mark
    std::atomic<size_t>  completed  { 0 };

    std::atomic<int>  high_early   { 0 };
    std::atomic<int>  low_early    { 0 };

    const size_t half = num_jobs / 2;

    // Blocker holds the worker while we queue everything.
    pool.bind(make_handle([&release](const std::atomic<bool>& cancel, const prime::any&)
    {
        while (!release.load() && !cancel.load())
            std::this_thread::sleep_for(1ms);
    }));
    std::this_thread::sleep_for(10ms);

    for (size_t i = 0; i < num_jobs / 5; ++i)
    {
        pool.bind(make_handle([&](const std::atomic<bool>&, const prime::any&)
        {
            size_t n = completed.fetch_add(1, std::memory_order_relaxed);
            if (n < half) high_early.fetch_add(1, std::memory_order_relaxed);
        }), threadpool::priority::HIGHEST);

        pool.bind(make_handle([&](const std::atomic<bool>&, const prime::any&)
        {
            completed.fetch_add(1, std::memory_order_relaxed);
        }), threadpool::priority::HIGH);

        pool.bind(make_handle([&](const std::atomic<bool>&, const prime::any&)
        {
            completed.fetch_add(1, std::memory_order_relaxed);
        }), threadpool::priority::NORMAL);

        pool.bind(make_handle([&](const std::atomic<bool>&, const prime::any&)
        {
            completed.fetch_add(1, std::memory_order_relaxed);
        }), threadpool::priority::LOW);

        pool.bind(make_handle([&](const std::atomic<bool>&, const prime::any&)
        {
            size_t n = completed.fetch_add(1, std::memory_order_relaxed);
            if (n < half) low_early.fetch_add(1, std::memory_order_relaxed);
        }), threadpool::priority::LOWEST);
    }

    auto start = std::chrono::high_resolution_clock::now();
    release.store(true);
    pool.wait();
    auto end = std::chrono::high_resolution_clock::now();

    double ms         = std::chrono::duration<double, std::milli>(end - start).count();
    double ns_per_job = ms * 1e6 / num_jobs;
    bool   ordering   = high_early.load() > low_early.load();

    return { ms, ns_per_job, ordering };
}

// ─────────────────────────────────────────────────────────────────────────────
// Test 5 — user_data passing overhead.
//
// Measures the cost of allocating, passing, and casting user_data through
// prime::any compared with a job that receives no data.
//
// Both variants run in the same pool, interleaved, so they experience
// identical system conditions.  Each job records its own start-to-finish
// wall time; we compare the per-job means.
// ─────────────────────────────────────────────────────────────────────────────

struct DataResult
{
    double no_data_ns;
    double with_data_ns;
    double overhead_ns;
};

DataResult run_data_overhead ( size_t num_threads, size_t num_jobs )
{
    struct Payload { int64_t values[8] = {}; };

    std::atomic<long long> no_data_total_ns   { 0 };
    std::atomic<long long> with_data_total_ns { 0 };

    threadpool pool(num_threads);

    for (size_t i = 0; i < num_jobs; ++i)
    {
        // No-data job.
        pool.bind(make_handle([&no_data_total_ns](const std::atomic<bool>&, const prime::any&)
        {
            auto t0 = std::chrono::high_resolution_clock::now();
            // Identical body to the with-data job minus the cast.
            volatile int64_t x = 0;
            for (int k = 0; k < 8; ++k) x += k;   // same loop count as Payload access
            auto t1 = std::chrono::high_resolution_clock::now();
            no_data_total_ns.fetch_add(
                std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count(),
                std::memory_order_relaxed);
        }));

        // With-data job.
        pool.bind(
            make_handle([&with_data_total_ns](const std::atomic<bool>&, const prime::any& data)
            {
                auto t0 = std::chrono::high_resolution_clock::now();
                const auto& p = prime::any_cast<const Payload&>(data);
                volatile int64_t x = 0;
                for (int k = 0; k < 8; ++k) x += p.values[k];
                auto t1 = std::chrono::high_resolution_clock::now();
                with_data_total_ns.fetch_add(
                    std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count(),
                    std::memory_order_relaxed);
            }),
            threadpool::priority::NORMAL,
            Payload{}
        );
    }

    pool.wait();

    double no_ns   = static_cast<double>(no_data_total_ns.load())   / static_cast<double>(num_jobs);
    double with_ns = static_cast<double>(with_data_total_ns.load()) / static_cast<double>(num_jobs);

    return { no_ns, with_ns, with_ns - no_ns };
}

// ─────────────────────────────────────────────────────────────────────────────
// Test 6 — Auto-scaling under load.
//
// Constructs a 2-thread pool with standard() scaling, floods it with slow
// jobs, and records the peak thread count reached along with throughput.
// ─────────────────────────────────────────────────────────────────────────────

struct ScalingResult
{
    size_t initial_threads;
    size_t peak_threads;
    size_t jobs;
    double total_ms;
};

ScalingResult run_scaling ( size_t base_threads, size_t num_jobs )
{
    threadpool pool(base_threads);
    pool.set_scaling(threadpool::scaling_policy::standard());

    std::atomic<size_t> completed { 0 };
    std::atomic<size_t> peak      { base_threads };

    auto start = std::chrono::high_resolution_clock::now();

    for (size_t i = 0; i < num_jobs; ++i)
    {
        pool.bind(make_handle([&](const std::atomic<bool>&, const prime::any&)
        {
            // Update peak thread count observation.
            size_t cur = pool.size();
            size_t p   = peak.load(std::memory_order_relaxed);
            while (cur > p && !peak.compare_exchange_weak(p, cur)) {}

            std::this_thread::sleep_for(2ms);
            completed.fetch_add(1, std::memory_order_relaxed);
        }));
    }

    pool.wait();
    auto end = std::chrono::high_resolution_clock::now();

    double ms = std::chrono::duration<double, std::milli>(end - start).count();
    return { base_threads, peak.load(), num_jobs, ms };
}

///-----------------------------------------------------------------------------
/// Main entry point
///
int main
(
    int   /*argc*/,
    char** /*argv*/
)
{
    std::cout << "prime::threadpool performance benchmark\n";
    std::cout << "Jobs per throughput test: " << JOB_ROUNDS << "\n";
    std::cout << "Latency samples:          " << LATENCY_ROUNDS << "\n\n";

    // ─────────────────────────────────────────────────────────────────────────
    // Test 1 — Empty job throughput
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── Test 1: empty job throughput ──────────────────────────────\n\n";

    std::vector<ThroughputResult> throughput_results;

    for (size_t t : THREAD_COUNTS)
    {
        std::cout << "  Testing " << t << " thread(s)...\n";
        throughput_results.push_back(run_throughput(t, JOB_ROUNDS));
    }

    std::cout << "\n";
    std::cout << "┌────────────┬────────────────┬────────────────┬────────────────┐\n";
    std::cout << "│ Threads    │ Total time     │ Throughput     │ Per job        │\n";
    std::cout << "├────────────┼────────────────┼────────────────┼────────────────┤\n";

    for (const auto& r : throughput_results)
    {
        std::ostringstream ms_str;
        ms_str << std::fixed << std::setprecision(1) << r.total_ms << " ms";

        std::cout << "│ " << std::right << std::setw(10) << r.threads
                  << " │ " << std::right << std::setw(14) << ms_str.str()
                  << " │ " << std::right << std::setw(14) << fmt_throughput(r.jobs_per_sec)
                  << " │ " << std::right << std::setw(14) << fmt_ns(r.ns_per_job)
                  << " │\n";
    }
    std::cout << "└────────────┴────────────────┴────────────────┴────────────────┘\n";
    std::cout << "  Note: throughput decreasing with more threads is expected for empty jobs.\n";
    std::cout << "  With no real work, threads add lock contention with no parallel benefit.\n";
    std::cout << "  See Test 2 for scaling with real CPU work.\n\n";


    // ─────────────────────────────────────────────────────────────────────────
    // Test 2 — CPU-bound job throughput
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── Test 2: CPU-bound job throughput ──────────────────────────\n\n";

    const size_t cpu_jobs = JOB_ROUNDS / 10;   // fewer because each job costs more
    std::vector<ThroughputResult> cpu_results;

    for (size_t t : THREAD_COUNTS)
    {
        std::cout << "  Testing " << t << " thread(s) (" << cpu_jobs << " jobs)...\n";
        cpu_results.push_back(run_cpu_throughput(t, cpu_jobs));
    }

    std::cout << "\n";
    std::cout << "┌────────────┬────────────────┬────────────────┬────────────────┐\n";
    std::cout << "│ Threads    │ Total time     │ Throughput     │ Per job        │\n";
    std::cout << "├────────────┼────────────────┼────────────────┼────────────────┤\n";

    for (const auto& r : cpu_results)
    {
        std::ostringstream ms_str;
        ms_str << std::fixed << std::setprecision(1) << r.total_ms << " ms";

        std::cout << "│ " << std::right << std::setw(10) << r.threads
                  << " │ " << std::right << std::setw(14) << ms_str.str()
                  << " │ " << std::right << std::setw(14) << fmt_throughput(r.jobs_per_sec)
                  << " │ " << std::right << std::setw(14) << fmt_ns(r.ns_per_job)
                  << " │\n";
    }
    std::cout << "└────────────┴────────────────┴────────────────┴────────────────┘\n\n";


    // ─────────────────────────────────────────────────────────────────────────
    // Test 3 — Submission latency
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── Test 3: submission latency (single-thread pool) ───────────\n\n";
    std::cout << "  Sampling " << LATENCY_ROUNDS << " jobs...\n";

    auto lat = run_latency(LATENCY_ROUNDS);

    std::cout << "\n";
    std::cout << "┌────────────────────┬────────────────┐\n";
    std::cout << "│ Metric             │ Value          │\n";
    std::cout << "├────────────────────┼────────────────┤\n";
    std::cout << "│ Mean latency       │ " << std::right << std::setw(14) << fmt_ns(lat.mean_ns) << " │\n";
    std::cout << "│ Min  latency       │ " << std::right << std::setw(14) << fmt_ns(lat.min_ns)  << " │\n";
    std::cout << "│ Max  latency       │ " << std::right << std::setw(14) << fmt_ns(lat.max_ns)  << " │\n";
    std::cout << "│ p99  latency       │ " << std::right << std::setw(14) << fmt_ns(lat.p99_ns)  << " │\n";
    std::cout << "└────────────────────┴────────────────┘\n\n";


    // ─────────────────────────────────────────────────────────────────────────
    // Test 4 — Priority ordering throughput
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── Test 4: priority queue overhead ───────────────────────────\n\n";
    std::cout << "  Running " << PRIORITY_ROUNDS << " jobs across 5 priority levels (single-threaded)...\n";

    auto pri = run_priority_throughput(1, PRIORITY_ROUNDS);

    std::cout << "\n";
    std::cout << "┌────────────────────┬────────────────┐\n";
    std::cout << "│ Metric             │ Value          │\n";
    std::cout << "├────────────────────┼────────────────┤\n";

    {
        std::ostringstream ms_str;
        ms_str << std::fixed << std::setprecision(1) << pri.total_ms << " ms";
        std::cout << "│ Total time         │ " << std::right << std::setw(14) << ms_str.str()           << " │\n";
    }
    std::cout << "│ Per job            │ " << std::right << std::setw(14) << fmt_ns(pri.ns_per_job)     << " │\n";
    std::cout << "│ Ordering correct   │ " << std::right << std::setw(14) << (pri.ordering_correct ? "yes" : "no") << " │\n";
    std::cout << "└────────────────────┴────────────────┘\n";
    std::cout << "  Note: per-job time reflects mutex contention between the main thread's bind()\n";
    std::cout << "  calls and the single worker — not pure priority queue overhead.\n\n";


    // ─────────────────────────────────────────────────────────────────────────
    // Test 5 — user_data overhead
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── Test 5: user_data (prime::any) overhead ───────────────────\n\n";
    std::cout << "  Running " << JOB_ROUNDS << " interleaved job pairs — both variants in the same pool.\n";

    auto data = run_data_overhead(4, JOB_ROUNDS);

    std::cout << "\n";
    std::cout << "┌────────────────────┬────────────────┐\n";
    std::cout << "│ Metric             │ Value          │\n";
    std::cout << "├────────────────────┼────────────────┤\n";
    std::cout << "│ No data (mean)     │ " << std::right << std::setw(14) << fmt_ns(data.no_data_ns)   << " │\n";
    std::cout << "│ With data (mean)   │ " << std::right << std::setw(14) << fmt_ns(data.with_data_ns) << " │\n";
    std::cout << "│ Overhead per job   │ " << std::right << std::setw(14) << fmt_ns(data.overhead_ns)  << " │\n";
    std::cout << "└────────────────────┴────────────────┘\n\n";


    // ─────────────────────────────────────────────────────────────────────────
    // Test 6 — Auto-scaling under load
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── Test 6: auto-scaling under load ───────────────────────────\n\n";

    const size_t scale_jobs = 200;   // slow jobs — fewer needed
    std::cout << "  Base threads: 2, flooding with " << scale_jobs << " slow (2ms) jobs...\n";

    auto scale = run_scaling(2, scale_jobs);

    std::cout << "\n";
    std::cout << "┌────────────────────┬────────────────┐\n";
    std::cout << "│ Metric             │ Value          │\n";
    std::cout << "├────────────────────┼────────────────┤\n";
    std::cout << "│ Initial threads    │ " << std::right << std::setw(14) << scale.initial_threads << " │\n";
    std::cout << "│ Peak threads       │ " << std::right << std::setw(14) << scale.peak_threads    << " │\n";

    {
        std::ostringstream ms_str;
        ms_str << std::fixed << std::setprecision(1) << scale.total_ms << " ms";
        std::cout << "│ Total time         │ " << std::right << std::setw(14) << ms_str.str() << " │\n";
    }
    std::cout << "│ Jobs completed     │ " << std::right << std::setw(14) << scale.jobs << " │\n";
    std::cout << "└────────────────────┴────────────────┘\n\n";

    if (scale.peak_threads > scale.initial_threads)
        std::cout << "  Pool scaled up to " << scale.peak_threads << " threads under load.\n\n";
    else
        std::cout << "  Pool did not scale up (queue depth may not have exceeded the ratio threshold).\n\n";


    std::cout << "── done ──────────────────────────────────────────────────────\n";

    return 0;
}
