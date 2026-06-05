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
#include <iomanip>
#include <iostream>
#include <mutex>
#include <string>
#include <vector>

using namespace prime;
using namespace std::chrono_literals;

// Single mutex serialising all console output across worker threads.
std::mutex cout_mtx;

/// @brief Convenience RAII guard that locks cout_mtx for the duration of a log statement.
///
struct cout_lock
{
    std::lock_guard<std::mutex> lock_;
    cout_lock() : lock_(cout_mtx) {}
};


// ─────────────────────────────────────────────────────────────────────────────
// Job submitted as a free function.
// Receives a string name from user_data and prints a greeting.
// ─────────────────────────────────────────────────────────────────────────────

void greet_job ( const std::atomic<bool>& /*cancel*/, const prime::any& user_data )
{
    const std::string& name = prime::any_cast<const std::string&>(user_data);
    cout_lock guard;
    std::cout << "  [free fn] Hello, " << name << "!\n";
}


// ─────────────────────────────────────────────────────────────────────────────
// Job submitted as a class method.
// Accumulates results into a shared counter via an atomic member.
// ─────────────────────────────────────────────────────────────────────────────

struct Processor
{
    std::atomic<int> total { 0 };

    /// @brief Receives an int from user_data, squares it, and accumulates.
    ///
    void square_and_add ( const std::atomic<bool>& /*cancel*/, const prime::any& user_data )
    {
        int n   = prime::any_cast<int>(user_data);
        int sq  = n * n;
        total.fetch_add(sq, std::memory_order_relaxed);

        cout_lock guard;
        std::cout << "  [Processor] " << n << "² = " << sq
                  << "  (running total: " << total.load() << ")\n";
    }
};


///-----------------------------------------------------------------------------
/// Main entry point
///
int main
(
    int   /*argc*/,
    char** /*argv*/
)
{
    std::cout << "prime::threadpool example\n\n";

    // ─────────────────────────────────────────────────────────────────────────
    // Construction
    // A pool with 4 worker threads.  Workers start running immediately and wait
    // for jobs to arrive.
    // ─────────────────────────────────────────────────────────────────────────

    threadpool pool(4);
    std::cout << "Pool constructed with " << pool.size() << " worker threads.\n\n";


    // ─────────────────────────────────────────────────────────────────────────
    // Lambda jobs — the simplest submission form.
    // Each lambda captures by reference and writes a message.  All four run in
    // parallel on the pool's workers.
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── lambda jobs ───────────────────────────────────────────────\n\n";

    for (int i = 1; i <= 4; ++i)
    {
        pool.bind(make_handle([i](const std::atomic<bool>& /*cancel*/, const prime::any& /*data*/)
        {
            std::this_thread::sleep_for(20ms);
            cout_lock guard;
            std::cout << "  [lambda] job " << i << " complete\n";
        }));
    }

    pool.wait();
    std::cout << "\n";


    // ─────────────────────────────────────────────────────────────────────────
    // Free function job with user_data.
    // user_data carries a std::string that the job unpacks via any_cast.
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── free function job with user_data ──────────────────────────\n\n";

    const std::vector<std::string> names = { "Alice", "Bob", "Carol", "Dave" };

    for (const auto& name : names)
        pool.bind(make_handle(greet_job), threadpool::priority::NORMAL, std::string(name));

    pool.wait();
    std::cout << "\n";


    // ─────────────────────────────────────────────────────────────────────────
    // Class method job with user_data.
    // Processor::square_and_add receives an int and accumulates into an atomic.
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── class method job with user_data ───────────────────────────\n\n";

    Processor proc;

    for (int n = 1; n <= 5; ++n)
        pool.bind(make_handle(&Processor::square_and_add, proc),
                  threadpool::priority::NORMAL,
                  n);

    pool.wait();

    // Expected: 1+4+9+16+25 = 55
    std::cout << "\n  Final total: " << proc.total.load() << " (expected 55)\n\n";


    // ─────────────────────────────────────────────────────────────────────────
    // Priority ordering on a single-threaded pool.
    // With one worker, jobs are dequeued strictly by priority.
    // We block the worker with a blocker job, enqueue one job at each priority
    // level, then release — recording the execution order.
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── priority ordering (single thread) ─────────────────────────\n\n";

    threadpool serial(1);

    std::atomic<bool>   release  { false };
    std::mutex          order_mtx;
    std::vector<std::string> order;

    // Blocker holds the single worker until we release it.
    serial.bind(make_handle([&release](const std::atomic<bool>& cancel, const prime::any&)
    {
        while (!release.load() && !cancel.load())
            std::this_thread::sleep_for(5ms);
    }));

    // Give the worker time to pick up the blocker before we enqueue the rest.
    std::this_thread::sleep_for(20ms);

    serial.bind(make_handle([&](const std::atomic<bool>&, const prime::any&)
    {
        std::lock_guard<std::mutex> lk(order_mtx);
        order.push_back("LOWEST");
    }), threadpool::priority::LOWEST);

    serial.bind(make_handle([&](const std::atomic<bool>&, const prime::any&)
    {
        std::lock_guard<std::mutex> lk(order_mtx);
        order.push_back("LOW");
    }), threadpool::priority::LOW);

    serial.bind(make_handle([&](const std::atomic<bool>&, const prime::any&)
    {
        std::lock_guard<std::mutex> lk(order_mtx);
        order.push_back("NORMAL");
    }), threadpool::priority::NORMAL);

    serial.bind(make_handle([&](const std::atomic<bool>&, const prime::any&)
    {
        std::lock_guard<std::mutex> lk(order_mtx);
        order.push_back("HIGH");
    }), threadpool::priority::HIGH);

    serial.bind(make_handle([&](const std::atomic<bool>&, const prime::any&)
    {
        std::lock_guard<std::mutex> lk(order_mtx);
        order.push_back("HIGHEST");
    }), threadpool::priority::HIGHEST);

    release.store(true);
    serial.wait();

    std::cout << "  Execution order: ";
    for (const auto& s : order)
        std::cout << s << " ";
    std::cout << "\n  (expected: HIGHEST HIGH NORMAL LOW LOWEST)\n\n";


    // ─────────────────────────────────────────────────────────────────────────
    // Completion callbacks.
    // on_complete fires on the worker thread after the job body returns,
    // outside the pool lock.  It receives the binding_id of the finished job.
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── completion callbacks ──────────────────────────────────────\n\n";

    std::atomic<int> completed { 0 };

    for (int i = 1; i <= 4; ++i)
    {
        pool.bind(
            make_handle([i](const std::atomic<bool>&, const prime::any&)
            {
                std::this_thread::sleep_for(10ms);
                cout_lock guard;
                std::cout << "  [job " << i << "] body done\n";
            }),
            threadpool::priority::NORMAL,
            {},
            [i, &completed](binding_id id)
            {
                completed.fetch_add(1, std::memory_order_relaxed);
                cout_lock guard;
                std::cout << "  [job " << i << "] on_complete fired (id=" << id << ")\n";
            }
        );
    }

    pool.wait();

    // on_complete fires on the worker thread *after* wait() unblocks.
    // Spin briefly until all callbacks have recorded themselves.
    while (completed.load() < 4)
        std::this_thread::sleep_for(1ms);

    std::cout << "\n  Completion callbacks received: " << completed.load() << " (expected 4)\n\n";


    // ─────────────────────────────────────────────────────────────────────────
    // Cancellation.
    // A slow job is queued and then cancelled by id before it runs.
    // cancel() on a running job sets its cancel flag — the job checks it and
    // exits early.
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── cancellation ──────────────────────────────────────────────\n\n";

    // Block the single worker so the queued job never starts.
    threadpool cancel_pool(1);
    std::atomic<bool> block_release { false };

    cancel_pool.bind(make_handle([&block_release](const std::atomic<bool>& cancel, const prime::any&)
    {
        while (!block_release.load() && !cancel.load())
            std::this_thread::sleep_for(5ms);
    }));

    std::this_thread::sleep_for(20ms);

    std::atomic<bool> queued_ran { false };
    binding_id queued_id = cancel_pool.bind(make_handle([&queued_ran](const std::atomic<bool>&, const prime::any&)
    {
        queued_ran = true;
    }));

    std::cout << "  Queued job " << queued_id << " is queued: " << cancel_pool.queued(queued_id) << "\n";

    cancel_pool.cancel(queued_id);

    std::cout << "  After cancel — queued: " << cancel_pool.queued(queued_id) << "\n";

    block_release.store(true);
    cancel_pool.wait();

    std::cout << "  Queued job body ran: " << queued_ran.load()
              << " (expected 0 — job was cancelled before it started)\n\n";

    // Running job with cooperative cancellation.
    threadpool run_pool(1);
    std::atomic<bool> job_started { false };
    std::atomic<bool> job_cancelled_early { false };

    binding_id run_id = run_pool.bind(make_handle(
        [&job_started, &job_cancelled_early](const std::atomic<bool>& cancel, const prime::any&)
        {
            job_started = true;
            for (int i = 0; i < 10000; ++i)
            {
                if (cancel.load())
                {
                    job_cancelled_early = true;
                    return;
                }
                std::this_thread::sleep_for(1ms);
            }
        }
    ));

    // Wait for the job to start, then cancel it.
    while (!job_started.load())
        std::this_thread::sleep_for(1ms);

    run_pool.cancel(run_id);
    run_pool.wait();

    std::cout << "  Running job cancelled early: " << job_cancelled_early.load()
              << " (expected 1)\n\n";


    // ─────────────────────────────────────────────────────────────────────────
    // Deadlines.
    // bind_for() promotes a job to HIGHEST if it is still queued when its
    // relative deadline expires.  Here a LOW-priority deadline job is queued
    // behind several slow NORMAL jobs — the deadline ensures it is not starved.
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── deadline (bind_for) ───────────────────────────────────────\n\n";

    threadpool dl_pool(2);
    std::vector<binding_id> slow_ids;
    std::atomic<bool>       deadline_ran_first { false };
    std::atomic<int>        slow_completed     { 0 };

    // Several slow NORMAL jobs to create queue pressure.
    for (int i = 0; i < 6; ++i)
    {
        slow_ids.push_back(
            dl_pool.bind(
                make_handle([&slow_completed](const std::atomic<bool>&, const prime::any&)
                {
                    std::this_thread::sleep_for(80ms);
                    slow_completed.fetch_add(1, std::memory_order_relaxed);
                }),
                threadpool::priority::NORMAL
            )
        );
    }

    // A LOW-priority job with a 100ms deadline.  It will be promoted to HIGHEST
    // before all the NORMAL jobs complete, so it runs early.
    dl_pool.bind_for(
        make_handle([&deadline_ran_first, &slow_completed](const std::atomic<bool>&, const prime::any&)
        {
            if (slow_completed.load() < 6)
                deadline_ran_first = true;
            cout_lock guard;
            std::cout << "  [deadline job] fired after "
                      << slow_completed.load() << " slow jobs completed\n";
        }),
        100ms,
        threadpool::priority::LOW
    );

    dl_pool.wait();
    std::cout << "  Deadline job pre-empted remaining slow jobs: "
              << deadline_ran_first.load() << " (expected 1)\n\n";


    // ─────────────────────────────────────────────────────────────────────────
    // wait_for() with timeout.
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── wait_for() with timeout ───────────────────────────────────\n\n";

    threadpool wf_pool(1);

    wf_pool.bind(make_handle([](const std::atomic<bool>&, const prime::any&)
    {
        std::this_thread::sleep_for(500ms);
    }));

    auto result = wf_pool.wait_for(100ms);
    std::cout << "  wait_for(100ms) on 500ms job: "
              << (result == threadpool::wait_result::TIMEOUT ? "TIMEOUT" : "IDLE")
              << " (expected TIMEOUT)\n";

    result = wf_pool.wait_for(1000ms);
    std::cout << "  wait_for(1000ms) after job completes: "
              << (result == threadpool::wait_result::IDLE ? "IDLE" : "TIMEOUT")
              << " (expected IDLE)\n\n";


    // ─────────────────────────────────────────────────────────────────────────
    // count() and querying job state.
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── count() and job state queries ─────────────────────────────\n\n";

    threadpool q_pool(1);
    std::atomic<bool> q_release { false };

    binding_id blocker = q_pool.bind(make_handle(
        [&q_release](const std::atomic<bool>& cancel, const prime::any&)
        {
            while (!q_release.load() && !cancel.load())
                std::this_thread::sleep_for(5ms);
        }
    ));

    std::this_thread::sleep_for(20ms);

    binding_id queued_a = q_pool.bind(make_handle([](const std::atomic<bool>&, const prime::any&){}),
                                       threadpool::priority::HIGH);
    binding_id queued_b = q_pool.bind(make_handle([](const std::atomic<bool>&, const prime::any&){}),
                                       threadpool::priority::LOW);

    std::cout << "  total count:   " << q_pool.count()                                  << " (expected 3)\n";
    std::cout << "  HIGH count:    " << q_pool.count(threadpool::priority::HIGH)         << " (expected 1)\n";
    std::cout << "  LOW count:     " << q_pool.count(threadpool::priority::LOW)          << " (expected 1)\n";
    std::cout << "  NORMAL count:  " << q_pool.count(threadpool::priority::NORMAL)       << " (expected 1)\n";
    std::cout << "  blocker queued:  " << q_pool.queued(blocker)                         << " (expected 0)\n";
    std::cout << "  blocker working: " << q_pool.working(blocker)                        << " (expected 1)\n";
    std::cout << "  queued_a queued: " << q_pool.queued(queued_a)                        << " (expected 1)\n";

    q_release.store(true);
    q_pool.wait();
    std::cout << "\n  After wait() — total count: " << q_pool.count()                   << " (expected 0)\n\n";


    // ─────────────────────────────────────────────────────────────────────────
    // stop() — explicit shutdown before destructor.
    // ─────────────────────────────────────────────────────────────────────────

    std::cout << "── stop() ────────────────────────────────────────────────────\n\n";

    {
        threadpool sp(2);
        sp.bind(make_handle([](const std::atomic<bool>&, const prime::any&)
        {
            std::this_thread::sleep_for(200ms);
        }));

        sp.stop();
        std::cout << "  Pool stopped. Workers remaining: " << sp.size() << " (expected 0)\n\n";
        // Destructor is a no-op — pool is already stopped.
    }


    std::cout << "── done ──────────────────────────────────────────────────────\n";

    return 0;
}
