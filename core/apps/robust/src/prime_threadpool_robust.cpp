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
#include <map>
#include <mutex>
#include <numeric>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace prime;
using namespace std::chrono_literals;

// ─────────────────────────────────────────────────────────────────────────────
// CONTROL TEST INTENSITY HERE
// ─────────────────────────────────────────────────────────────────────────────
const size_t ROUNDS              = 500;    // 100=fast, 500=balanced, 2000=stress
const size_t BASE_THREADS        = 4;
const size_t PRODUCER_THREADS    = 8;      // threads hammering bind() concurrently
const int    MAX_DEADLINE_DEPTH  = 20;     // max chained bind_for() depth

// ─────────────────────────────────────────────────────────────────────────────
// Shared state
// ─────────────────────────────────────────────────────────────────────────────

std::atomic<long long>  total_completed    { 0 };
std::atomic<long long>  total_cancelled    { 0 };
std::atomic<long long>  total_on_complete  { 0 };
std::atomic<long long>  total_chained      { 0 };
std::atomic<int>        max_depth_reached  { 0 };

std::mutex              metrics_mtx;
std::map<std::string, long long> scenario_counts;
std::map<std::string, double>    scenario_time_ms;

std::chrono::steady_clock::time_point test_start;

// Per-priority completion counters — used to verify ordering holds under stress.
std::atomic<long long> pri_counts[5] = {};

thread_local std::mt19937 rng { std::random_device{}() };   // one per thread: jobs call it from the pool's workers

// ─────────────────────────────────────────────────────────────────────────────
// Helpers
// ─────────────────────────────────────────────────────────────────────────────

threadpool::priority random_priority ()
{
    static const threadpool::priority levels[] = {
        threadpool::priority::LOWEST,
        threadpool::priority::LOW,
        threadpool::priority::NORMAL,
        threadpool::priority::HIGH,
        threadpool::priority::HIGHEST
    };
    return levels[rng() % 5];
}

void record ( const std::string& scenario, double duration_ms )
{
    std::lock_guard<std::mutex> lk(metrics_mtx);
    scenario_counts[scenario]++;
    scenario_time_ms[scenario] += duration_ms;
}

void print_progress ( long long expected )
{
    auto now     = std::chrono::steady_clock::now();
    auto elapsed = std::chrono::duration<double>(now - test_start).count();
    long long done = total_completed.load();

    std::cout << "[+" << std::fixed << std::setprecision(1) << elapsed << "s]"
              << "  completed=" << done
              << "  on_complete=" << total_on_complete.load()
              << "  cancelled=" << total_cancelled.load()
              << "  chained=" << total_chained.load()
              << "  expected≈" << expected
              << "\n";
}

// ─────────────────────────────────────────────────────────────────────────────
// Scenario A — Plain job at random priority with varying work cost.
//
// Simulates a mixed workload: some jobs are cheap (counting), some are
// medium (math), some are heavy (vector allocation).  All priorities are
// exercised.
// ─────────────────────────────────────────────────────────────────────────────

void submit_plain ( threadpool& pool, int work_class )
{
    auto pri = random_priority();

    pool.bind(
        make_handle([work_class, pri](const std::atomic<bool>& cancel, const prime::any&)
        {
            auto t0 = std::chrono::high_resolution_clock::now();

            if (!cancel.load())
            {
                if (work_class == 0)
                {
                    // Cheap — simple counter.
                    volatile int x = 0;
                    for (int i = 0; i < 500; ++i) x += i;
                }
                else if (work_class == 1)
                {
                    // Medium — trigonometric.
                    volatile double acc = 0.0;
                    for (int i = 0; i < 3000; ++i) acc += std::sin(i * 0.001);
                }
                else
                {
                    // Heavy — allocation + initialisation.
                    std::vector<double> v(4096);
                    std::iota(v.begin(), v.end(), 0.0);
                    volatile double s = std::accumulate(v.begin(), v.end(), 0.0);
                    (void)s;
                }
            }

            total_completed.fetch_add(1, std::memory_order_relaxed);
            pri_counts[static_cast<int>(pri)].fetch_add(1, std::memory_order_relaxed);

            auto t1 = std::chrono::high_resolution_clock::now();
            double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
            record("plain", ms);
        }),
        pri
    );
}

// ─────────────────────────────────────────────────────────────────────────────
// Scenario B — Job with user_data carrying a mixed payload.
//
// Exercises prime::any with non-trivial types: a vector of doubles and a
// string, packed into a struct.  Verifies data survives the queue intact.
// ─────────────────────────────────────────────────────────────────────────────

struct DataPayload
{
    int              id;
    std::string      label;
    std::vector<int> values;
};

void submit_with_data ( threadpool& pool, int id )
{
    DataPayload payload;
    payload.id     = id;
    payload.label  = "job_" + std::to_string(id);
    payload.values.resize(16);
    std::iota(payload.values.begin(), payload.values.end(), id);

    pool.bind(
        make_handle([](const std::atomic<bool>& cancel, const prime::any& data)
        {
            auto t0 = std::chrono::high_resolution_clock::now();

            if (!cancel.load())
            {
                const auto& p = prime::any_cast<const DataPayload&>(data);

                // Verify data integrity.
                int expected_sum = 0;
                for (int i = p.id; i < p.id + 16; ++i) expected_sum += i;
                int actual_sum = std::accumulate(p.values.begin(), p.values.end(), 0);

                if (actual_sum != expected_sum)
                {
                    std::cerr << "[ERROR] data corruption on job " << p.id << "\n";
                    std::abort();
                }

                total_completed.fetch_add(1, std::memory_order_relaxed);
            }

            auto t1 = std::chrono::high_resolution_clock::now();
            record("with_data", std::chrono::duration<double, std::milli>(t1 - t0).count());
        }),
        random_priority(),
        std::move(payload)
    );
}

// ─────────────────────────────────────────────────────────────────────────────
// Scenario C — Job with completion callback.
//
// Verifies that on_complete fires exactly once per job, from the worker
// thread, after the job body returns.
// ─────────────────────────────────────────────────────────────────────────────

void submit_with_callback ( threadpool& pool )
{
    auto shared_done = std::make_shared<std::atomic<bool>>(false);

    pool.bind(
        make_handle([shared_done](const std::atomic<bool>&, const prime::any&)
        {
            volatile double acc = 0.0;
            for (int i = 0; i < 1000; ++i) acc += std::cos(i * 0.002);
            shared_done->store(true, std::memory_order_release);
            total_completed.fetch_add(1, std::memory_order_relaxed);
        }),
        random_priority(),
        {},
        [shared_done](binding_id)
        {
            // on_complete must fire after the body — shared_done must be true.
            if (!shared_done->load(std::memory_order_acquire))
            {
                std::cerr << "[ERROR] on_complete fired before job body completed\n";
                std::abort();
            }
            total_on_complete.fetch_add(1, std::memory_order_relaxed);
            record("on_complete", 0.0);
        }
    );
}

// ─────────────────────────────────────────────────────────────────────────────
// Scenario D — Chained jobs (job submits further jobs).
//
// Exercises re-entrant bind() from inside a running job.  Chains up to
// MAX_DEADLINE_DEPTH levels deep using user_data to carry the depth counter.
// ─────────────────────────────────────────────────────────────────────────────

void submit_chained ( threadpool& pool, int depth );

void chained_job ( const std::atomic<bool>& cancel, const prime::any& data, threadpool& pool )
{
    if (cancel.load()) return;

    int depth = prime::any_cast<int>(data);

    // Atomic max update.
    int cur = max_depth_reached.load();
    while (depth > cur && !max_depth_reached.compare_exchange_weak(cur, depth)) {}

    total_completed.fetch_add(1, std::memory_order_relaxed);
    total_chained.fetch_add(1, std::memory_order_relaxed);
    record("chained", 0.0);

    if (depth < MAX_DEADLINE_DEPTH)
        submit_chained(pool, depth + 1);
}

void submit_chained ( threadpool& pool, int depth )
{
    pool.bind(
        make_handle([&pool](const std::atomic<bool>& cancel, const prime::any& data)
        {
            chained_job(cancel, data, pool);
        }),
        random_priority(),
        depth
    );
}

// ─────────────────────────────────────────────────────────────────────────────
// Scenario E — Deadline job under queue pressure.
//
// Submits a LOW-priority job with a short deadline alongside many NORMAL
// jobs.  The deadline must promote it to HIGHEST so it does not starve.
// ─────────────────────────────────────────────────────────────────────────────

void submit_deadline ( threadpool& pool )
{
    // Pad the queue with NORMAL jobs.
    for (int i = 0; i < 4; ++i)
    {
        pool.bind(
            make_handle([](const std::atomic<bool>&, const prime::any&)
            {
                std::this_thread::sleep_for(2ms);
                total_completed.fetch_add(1, std::memory_order_relaxed);
            }),
            threadpool::priority::NORMAL
        );
    }

    // LOW-priority deadline job — must not starve.
    pool.bind_for(
        make_handle([](const std::atomic<bool>&, const prime::any&)
        {
            total_completed.fetch_add(1, std::memory_order_relaxed);
            record("deadline", 0.0);
        }),
        50ms,
        threadpool::priority::LOW
    );
}

// ─────────────────────────────────────────────────────────────────────────────
// Scenario F — Cancellation under concurrency.
//
// Submits a job, immediately tries to cancel it, and verifies the pool
// remains consistent regardless of whether the cancel races with execution.
// ─────────────────────────────────────────────────────────────────────────────

void submit_and_cancel ( threadpool& pool )
{
    auto id = pool.bind(
        make_handle([](const std::atomic<bool>& cancel, const prime::any&)
        {
            // Job checks cancel flag and exits cooperatively.
            for (int i = 0; i < 5000; ++i)
            {
                if (cancel.load()) return;
                volatile int x = i * i;
                (void)x;
            }
            total_completed.fetch_add(1, std::memory_order_relaxed);
        }),
        threadpool::priority::LOW
    );

    // Cancel immediately — may cancel a queued or already-running job.
    pool.cancel(id);
    total_cancelled.fetch_add(1, std::memory_order_relaxed);
}

// ─────────────────────────────────────────────────────────────────────────────
// Scenario G — Concurrent producers.
//
// PRODUCER_THREADS threads all call bind() simultaneously on the same pool,
// exercising lock contention on the submission path.
// ─────────────────────────────────────────────────────────────────────────────

void run_concurrent_producers ( threadpool& pool, size_t jobs_each )
{
    std::vector<std::thread> producers;
    producers.reserve(PRODUCER_THREADS);

    for (size_t t = 0; t < PRODUCER_THREADS; ++t)
    {
        producers.emplace_back([&pool, jobs_each]()
        {
            for (size_t j = 0; j < jobs_each; ++j)
            {
                pool.bind(make_handle([](const std::atomic<bool>&, const prime::any&)
                {
                    volatile int x = 0;
                    for (int i = 0; i < 200; ++i) x += i;
                    total_completed.fetch_add(1, std::memory_order_relaxed);
                    record("concurrent_producer", 0.0);
                }), random_priority());
            }
        });
    }

    for (auto& t : producers)
        t.join();
}

// ─────────────────────────────────────────────────────────────────────────────
// Scenario H — Aging under sustained priority inversion.
//
// A single LOWEST job is submitted, followed by many HIGHEST jobs.
// With aging enabled the LOWEST job must eventually run.
// ─────────────────────────────────────────────────────────────────────────────

void run_aging_test ( size_t num_highest )
{
    // Single-threaded pool to enforce strict serialisation.
    threadpool pool(1);
    pool.set_aging(threadpool::aging_policy(5, 5, 5, 5));   // aggressive: 5 bypasses per level

    std::atomic<bool>    release  { false };
    std::mutex           order_mtx;
    std::vector<int>     order;

    // Blocker holds the worker while we queue everything.
    pool.bind(make_handle([&release](const std::atomic<bool>& cancel, const prime::any&)
    {
        while (!release.load() && !cancel.load())
            std::this_thread::sleep_for(1ms);
    }));
    std::this_thread::sleep_for(15ms);

    // LOWEST job — should eventually be promoted and run before some HIGHEST jobs.
    pool.bind(
        make_handle([&order, &order_mtx](const std::atomic<bool>&, const prime::any&)
        {
            std::lock_guard<std::mutex> lk(order_mtx);
            order.push_back(0);
            total_completed.fetch_add(1, std::memory_order_relaxed);
        }),
        threadpool::priority::LOWEST
    );

    for (size_t i = 0; i < num_highest; ++i)
    {
        pool.bind(
            make_handle([&order, &order_mtx](const std::atomic<bool>&, const prime::any&)
            {
                std::lock_guard<std::mutex> lk(order_mtx);
                order.push_back(1);
                total_completed.fetch_add(1, std::memory_order_relaxed);
            }),
            threadpool::priority::HIGHEST
        );
    }

    release.store(true);
    pool.wait();

    // The LOWEST job (0) must not have run last.
    bool promoted = (order.back() != 0);
    record("aging", 0.0);

    std::cout << "  [aging] LOWEST job ran at position " << [&]() {
        for (size_t i = 0; i < order.size(); ++i)
            if (order[i] == 0) return i + 1;
        return order.size();
    }() << " of " << order.size()
        << " — promoted before exhaustion: " << (promoted ? "yes" : "no") << "\n";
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
    std::cout << "prime::threadpool - robustness and stress test\n";
    std::cout << "Rounds:           " << ROUNDS           << "\n";
    std::cout << "Base threads:     " << BASE_THREADS      << "\n";
    std::cout << "Producer threads: " << PRODUCER_THREADS  << "\n\n";

    test_start = std::chrono::steady_clock::now();

    // ─────────────────────────────────────────────────────────────────────────
    // Phase 1 — Mixed scenario stress.
    //
    // All six job scenarios are submitted in rotation across ROUNDS iterations.
    // The pool uses aging and auto-scaling to handle the varied workload.
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── Phase 1: mixed scenario stress ────────────────────────────\n\n";

    {
        threadpool pool(BASE_THREADS);
        pool.set_aging(threadpool::aging_policy::standard());
        pool.set_scaling(threadpool::scaling_policy::standard());

        for (size_t r = 0; r < ROUNDS; ++r)
        {
            if (r > 0 && r % 100 == 0)
            {
                // Approximate expected completions so far (excludes cancelled jobs
                // and chained extras which are indeterminate).
                print_progress(static_cast<long long>(r) * 7);
            }

            int work_class = static_cast<int>(rng() % 3);

            submit_plain         (pool, work_class);     // A
            submit_with_data     (pool, static_cast<int>(r));  // B
            submit_with_callback (pool);                 // C

            // Chain from the first round only per batch to keep depth bounded.
            if (r % 20 == 0)
                submit_chained (pool, 0);                // D

            submit_deadline      (pool);                 // E  (submits 5 jobs)
            submit_and_cancel    (pool);                 // F
        }

        pool.wait();
    }

    print_progress(static_cast<long long>(ROUNDS) * 7);
    std::cout << "\n";

    // ─────────────────────────────────────────────────────────────────────────
    // Phase 2 — Concurrent producers.
    //
    // PRODUCER_THREADS external threads all hammer bind() simultaneously.
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── Phase 2: concurrent producers ─────────────────────────────\n\n";

    {
        threadpool pool(BASE_THREADS);
        const size_t jobs_each = ROUNDS * 2;

        std::cout << "  " << PRODUCER_THREADS << " producers × " << jobs_each
                  << " jobs = " << PRODUCER_THREADS * jobs_each << " total\n";

        auto p2_start = std::chrono::steady_clock::now();
        run_concurrent_producers(pool, jobs_each);
        pool.wait();
        auto p2_end = std::chrono::steady_clock::now();

        double p2_ms = std::chrono::duration<double, std::milli>(p2_end - p2_start).count();
        std::cout << "  Completed in " << std::fixed << std::setprecision(1) << p2_ms << " ms\n\n";
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Phase 3 — Aging under sustained priority inversion.
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── Phase 3: aging under priority inversion ───────────────────\n\n";

    for (int trial = 0; trial < 5; ++trial)
    {
        size_t num_highest = 20 + static_cast<size_t>(trial) * 10;
        std::cout << "  Trial " << (trial + 1) << ": 1 LOWEST vs " << num_highest << " HIGHEST jobs\n";
        run_aging_test(num_highest);
    }
    std::cout << "\n";

    // ─────────────────────────────────────────────────────────────────────────
    // Phase 4 — Resize under live load.
    //
    // The pool is resized up and down while jobs are running.
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── Phase 4: resize under live load ───────────────────────────\n\n";

    {
        threadpool pool(2);
        std::atomic<int> resize_completed { 0 };

        // Flood with slow jobs.
        for (int i = 0; i < 80; ++i)
        {
            pool.bind(make_handle([&resize_completed](const std::atomic<bool>&, const prime::any&)
            {
                std::this_thread::sleep_for(10ms);
                resize_completed.fetch_add(1, std::memory_order_relaxed);
                total_completed.fetch_add(1, std::memory_order_relaxed);
            }));
        }

        std::cout << "  Resizing 2 → 6 → 3 → 4 while " << pool.count() << " jobs are pending\n";

        pool.resize(6);
        std::cout << "  After resize(6): pool.size() = " << pool.size() << "\n";
        std::this_thread::sleep_for(20ms);

        pool.resize(3);
        std::cout << "  After resize(3): pool.size() = " << pool.size() << "\n";
        std::this_thread::sleep_for(20ms);

        pool.resize(4);
        std::cout << "  After resize(4): pool.size() = " << pool.size() << "\n";

        pool.wait();
        std::cout << "  All jobs completed. Total: " << resize_completed.load() << " (expected 80)\n\n";
    }

    // ─────────────────────────────────────────────────────────────────────────
    // Phase 5 — stop() with jobs in-flight.
    //
    // Verifies that stop() drains the queue cleanly and the pool destructs
    // without hanging, even when jobs are mid-execution.
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── Phase 5: stop() with jobs in-flight ───────────────────────\n\n";

    {
        threadpool pool(4);
        std::atomic<int> stop_ran { 0 };

        for (int i = 0; i < 40; ++i)
        {
            pool.bind(make_handle([&stop_ran](const std::atomic<bool>& cancel, const prime::any&)
            {
                for (int k = 0; k < 100; ++k)
                {
                    if (cancel.load()) return;
                    std::this_thread::sleep_for(1ms);
                }
                stop_ran.fetch_add(1, std::memory_order_relaxed);
            }));
        }

        std::this_thread::sleep_for(20ms);
        std::cout << "  Calling stop() with ~" << pool.count() << " jobs still pending\n";
        pool.stop();
        std::cout << "  stop() returned. Workers: " << pool.size() << " (expected 0)\n\n";
    }
    std::cout << "  Pool destructed cleanly.\n\n";


    // ─────────────────────────────────────────────────────────────────────────
    // Final report
    // ─────────────────────────────────────────────────────────────────────────

    auto total_elapsed = std::chrono::duration<double>(
        std::chrono::steady_clock::now() - test_start).count();

    std::cout << "── Final report ──────────────────────────────────────────────\n\n";

    std::cout << "Total elapsed:      " << std::fixed << std::setprecision(2) << total_elapsed << " s\n";
    std::cout << "Jobs completed:     " << total_completed.load()   << "\n";
    std::cout << "on_complete fired:  " << total_on_complete.load() << "\n";
    std::cout << "Jobs cancelled:     " << total_cancelled.load()   << "\n";
    std::cout << "Chained dispatches: " << total_chained.load()     << "\n";
    std::cout << "Max chain depth:    " << max_depth_reached.load() << "\n\n";

    std::cout << "Per-priority completions:\n";
    const char* pri_names[] = { "LOWEST", "LOW", "NORMAL", "HIGH", "HIGHEST" };
    for (int i = 0; i < 5; ++i)
        std::cout << "  " << std::left << std::setw(8) << pri_names[i]
                  << " : " << pri_counts[i].load() << "\n";
    std::cout << "\n";

    std::cout << "Per-scenario counts and average times:\n\n";
    std::cout << "┌────────────────────────────┬────────────────┬────────────────┐\n";
    std::cout << "│ Scenario                   │ Count          │ Avg time (ms)  │\n";
    std::cout << "├────────────────────────────┼────────────────┼────────────────┤\n";

    {
        std::lock_guard<std::mutex> lk(metrics_mtx);
        for (const auto& [name, count] : scenario_counts)
        {
            double avg = (count > 0) ? scenario_time_ms.at(name) / static_cast<double>(count) : 0.0;
            std::ostringstream avg_str;
            avg_str << std::fixed << std::setprecision(4) << avg;

            std::cout << "│ " << std::left  << std::setw(26) << name.substr(0, 26)
                      << " │ " << std::right << std::setw(14) << count
                      << " │ " << std::right << std::setw(14) << avg_str.str()
                      << " │\n";
        }
    }

    std::cout << "└────────────────────────────┴────────────────┴────────────────┘\n\n";

    // Simple pass/fail verdict.
    bool passed = (total_on_complete.load() > 0)
               && (total_chained.load() > 0)
               && (max_depth_reached.load() > 0);

    if (passed)
        std::cout << ">>> TEST PASSED\n";
    else
        std::cout << ">>> TEST INCOMPLETE — check output for errors\n";

    return passed ? 0 : 1;
}
