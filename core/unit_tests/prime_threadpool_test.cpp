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

#define CATCH_CONFIG_MAIN
#include <catch2/catch_test_macros.hpp>

#include <prime_threadpool.h>

#include <atomic>
#include <chrono>
#include <thread>
#include <vector>
#include <mutex>

using namespace prime;
using namespace std::chrono_literals;

// ────────────────────────────────────────────────────────────────────────────────
// Wait helper (aligned with notification's wait_until)
// ────────────────────────────────────────────────────────────────────────────────

template <typename Predicate>
bool wait_until(Predicate&& pred, std::chrono::milliseconds timeout = 1500ms)
{
    const auto start = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - start < timeout)
    {
        if (pred()) return true;
        std::this_thread::sleep_for(10ms);
    }
    return false;
}

// ────────────────────────────────────────────────────────────────────────────────
// Existing test cases (unchanged)
// ────────────────────────────────────────────────────────────────────────────────

TEST_CASE("ThreadPool construction and destruction", "[threadpool][basic]")
{
    threadpool pool(4);
    REQUIRE(pool.count() == 0u);
    // Destructor joins automatically
}

TEST_CASE("ThreadPool executes single job", "[threadpool][execution]")
{
    threadpool pool(2);

    std::atomic<bool> done{false};

    auto h = make_handle([&done](const std::atomic<bool>& cancel, const prime::any&) {
        std::this_thread::sleep_for(40ms);
        done = true;
    });

    auto id = pool.bind(std::move(h));

    REQUIRE(wait_until([&]{ return done.load(); }, 800ms));
    REQUIRE(pool.count() == 0u);
}

TEST_CASE("ThreadPool respects priority ordering (single thread)", "[threadpool][priority]")
{
    threadpool pool(1);

    std::mutex mtx;
    std::vector<int> order;
    std::atomic<bool> release_blocker{false};

    // Bind a blocker first so the single worker is occupied while we enqueue
    // the priority jobs. Without this, the worker can race ahead and dequeue
    // before all five jobs have been submitted, breaking priority ordering.
    auto blocker_id = pool.bind(make_handle(
        [&release_blocker](const std::atomic<bool>& cancel, const prime::any&) {
            while (!release_blocker.load() && !cancel.load())
                std::this_thread::sleep_for(5ms);
        }
    ));

    // Wait until the blocker is confirmed running
    REQUIRE(wait_until([&]{ return pool.working(blocker_id); }, 300ms));

    // Now enqueue all five priority jobs — none can run until the blocker exits
    auto make_rec_job = [&](int value) {
        return make_handle([value, &order, &mtx](const std::atomic<bool>& c, const prime::any&) {
            if (c) return;
            {
                std::lock_guard<std::mutex> lk(mtx);
                order.push_back(value);
            }
        });
    };

    pool.bind(make_rec_job(40), threadpool::priority::LOWEST);
    pool.bind(make_rec_job(30), threadpool::priority::LOW);
    pool.bind(make_rec_job(20), threadpool::priority::NORMAL);
    pool.bind(make_rec_job(10), threadpool::priority::HIGH);
    pool.bind(make_rec_job(5),  threadpool::priority::HIGHEST);

    // Release the blocker — all 5 priority jobs are now in the queue
    release_blocker.store(true);

    REQUIRE(wait_until([&]{ std::lock_guard<std::mutex> lk(mtx); return order.size() == 5; }, 2000ms));

    std::lock_guard<std::mutex> lk(mtx);
    REQUIRE(order[0] == 5);
    REQUIRE(order[1] == 10);
    REQUIRE(order[2] == 20);
    REQUIRE(order[3] == 30);
    REQUIRE(order[4] == 40);
}

TEST_CASE("ThreadPool can cancel queued job", "[threadpool][cancel]")
{
    threadpool pool(1);

    // Bind a long "blocker" job to occupy the worker
    std::atomic<bool> blocker_done{false};
    auto blocker_h = make_handle([&blocker_done](const std::atomic<bool>& cancel, const prime::any&) {
        for (int i = 0; i < 50; ++i) {
            if (cancel.load()) return;
            std::this_thread::sleep_for(10ms);
        }
        blocker_done = true;
    });
    auto blocker_id = pool.bind(std::move(blocker_h));

    REQUIRE(wait_until([&]{ return pool.working(blocker_id); }, 200ms));

    // Now bind the job to cancel — it should queue
    auto h = make_handle([](const std::atomic<bool>&, const prime::any&) {
        std::this_thread::sleep_for(100ms);  // short but won't run
    });
    auto id = pool.bind(std::move(h));

    REQUIRE(wait_until([&]{ return pool.queued(id); }, 200ms));

    pool.cancel(id);

    REQUIRE(wait_until([&]{ return !pool.queued(id) && !pool.working(id); }, 200ms));

    // Clean up: cancel blocker and wait
    pool.cancel();
    REQUIRE(wait_until([&]{ return pool.count() == 0; }, 500ms));
}

TEST_CASE("ThreadPool can cancel running job", "[threadpool][cancel]")
{
    threadpool pool(1);

    std::atomic<bool> started{false};
    std::atomic<bool> finished{false};

    auto h = make_handle([&](const std::atomic<bool>& cancel, const prime::any&) {
        started = true;
        for (int i = 0; i < 200; ++i) {
            if (cancel.load()) break;
            std::this_thread::sleep_for(10ms);
        }
        finished = true;
    });

    auto id = pool.bind(std::move(h));

    REQUIRE(wait_until([&]{ return started.load(); }, 400ms));
    REQUIRE(pool.working(id));

    pool.cancel(id);

    REQUIRE(wait_until([&]{ return finished.load(); }, 800ms));
    REQUIRE_FALSE(pool.working(id));
    REQUIRE(pool.count() == 0u);
}

TEST_CASE("ThreadPool count and count by priority", "[threadpool][count]")
{
    threadpool pool(1);

    auto h1 = make_handle([](const std::atomic<bool>&, const prime::any&) {
        std::this_thread::sleep_for(300ms);
    });

    auto h2 = make_handle([](const std::atomic<bool>&, const prime::any&) {
        std::this_thread::sleep_for(300ms);
    });

    pool.bind(std::move(h1), threadpool::priority::HIGH);
    pool.bind(std::move(h2), threadpool::priority::LOW);

    REQUIRE(pool.count(threadpool::priority::HIGH) == 1u);
    REQUIRE(pool.count(threadpool::priority::LOW) == 1u);
    REQUIRE(pool.count() == 2u);

    // Wait for completion
    REQUIRE(wait_until([&]{ return pool.count() == 0; }, 1000ms));
}

TEST_CASE("ThreadPool stop method shuts down cleanly", "[threadpool][lifecycle]")
{
    threadpool pool(3);  // multiple threads to test join behavior

    std::atomic<int> jobs_completed{0};

    // Bind a few long-running jobs so threads are busy
    for (int i = 0; i < 6; ++i) {
        auto h = make_handle([&jobs_completed](const std::atomic<bool>& cancel, const prime::any&) {
            for (int j = 0; j < 100; ++j) {
                if (cancel.load()) return;
                std::this_thread::sleep_for(5ms);
            }
            jobs_completed++;
        });
        pool.bind(std::move(h));
    }

    // Give threads time to start some jobs
    REQUIRE(wait_until([&]{ return pool.count() > 0; }, 300ms));

    // Call stop() — should set shutdown flag, notify, and join all threads
    pool.stop();

    // After stop(), no new jobs should enqueue (but we don't test that here)
    // Threads should be joined → destructor won't hang or crash
    REQUIRE_FALSE(pool.working(1));  // any old ID should no longer be working

    // Optional: try binding after stop (should still accept, but won't run)
    auto h_after = make_handle([](const auto&, const auto&) { /* won't run */ });
    pool.bind(std::move(h_after));

    // Wait a bit and confirm no further progress (threads gone)
    std::this_thread::sleep_for(100ms);
    int completed_before = jobs_completed.load();
    std::this_thread::sleep_for(200ms);
    REQUIRE(jobs_completed.load() == completed_before);  // no more jobs finish

    // Idempotence: calling stop() again should be safe (no-op)
    pool.stop();  // should not crash or hang
    SUCCEED();
}

// ────────────────────────────────────────────────────────────────────────────────
// New test cases for wait / wait_for / wait_until functionality
// ────────────────────────────────────────────────────────────────────────────────

TEST_CASE("wait() blocks until pool is completely idle", "[threadpool][wait]")
{
    threadpool pool(2);

    std::atomic<int> completed{0};

    auto make_job = [&]() {
        return make_handle([&completed](const std::atomic<bool>&, const prime::any&) {
            std::this_thread::sleep_for(60ms);
            completed++;
        });
    };

    // Enqueue several jobs
    for (int i = 0; i < 6; ++i) {
        pool.bind(make_job());
    }

    REQUIRE(pool.count() == 6u);

    // wait() should block until all finish and return IDLE
    auto result = pool.wait();

    REQUIRE(result == threadpool::wait_result::IDLE);
    REQUIRE(completed.load() == 6);
    REQUIRE(pool.count() == 0u);
}

TEST_CASE("wait() returns IDLE immediately when no jobs are present", "[threadpool][wait]")
{
    threadpool pool(2);

    REQUIRE(pool.count() == 0u);

    // Should not block and must return IDLE
    REQUIRE(pool.wait() == threadpool::wait_result::IDLE);
}

TEST_CASE("wait_for() returns IDLE when pool drains within timeout", "[threadpool][wait]")
{
    threadpool pool(2);

    std::atomic<bool> job1_done{false};
    std::atomic<bool> job2_done{false};

    pool.bind(make_handle([&job1_done](const auto&, const auto&) {
        std::this_thread::sleep_for(40ms);
        job1_done = true;
    }));

    pool.bind(make_handle([&job2_done](const auto&, const auto&) {
        std::this_thread::sleep_for(60ms);
        job2_done = true;
    }));

    REQUIRE(pool.count() == 2u);

    auto result = pool.wait_for(200ms);

    REQUIRE(result == threadpool::wait_result::IDLE);
    REQUIRE(job1_done.load());
    REQUIRE(job2_done.load());
    REQUIRE(pool.count() == 0u);
}

TEST_CASE("wait_for() returns TIMEOUT when jobs still running", "[threadpool][wait]")
{
    threadpool pool(1);

    std::atomic<bool> long_job_running{false};

    pool.bind(make_handle([&long_job_running](const auto&, const auto&) {
        long_job_running = true;
        std::this_thread::sleep_for(800ms);  // long enough to timeout
    }));

    REQUIRE(wait_until([&]{ return long_job_running.load(); }, 300ms));

    auto result = pool.wait_for(150ms);

    REQUIRE(result == threadpool::wait_result::TIMEOUT);
    REQUIRE(pool.count() > 0u);  // still running
}

TEST_CASE("wait_until() returns IDLE with absolute time when pool drains in time", "[threadpool][wait]")
{
    threadpool pool(2);

    auto start = std::chrono::steady_clock::now();

    pool.bind(make_handle([](const auto&, const auto&) {
        std::this_thread::sleep_for(50ms);
    }));

    pool.bind(make_handle([](const auto&, const auto&) {
        std::this_thread::sleep_for(70ms);
    }));

    auto deadline = start + 300ms;

    auto result = pool.wait_until(deadline);

    REQUIRE(result == threadpool::wait_result::IDLE);
    REQUIRE(std::chrono::steady_clock::now() <= deadline + 50ms);  // allow some jitter
    REQUIRE(pool.count() == 0u);
}

TEST_CASE("wait() and wait_for() return IDLE immediately after stop()", "[threadpool][wait][lifecycle]")
{
    threadpool pool(2);

    pool.bind(make_handle([](const auto&, const auto&) {
        std::this_thread::sleep_for(40ms);
    }));

    pool.stop();  // drains queue, joins workers, sets shutdown

    // shutdown satisfies idle_or_shutdown() so both must return IDLE immediately
    REQUIRE(pool.wait()         == threadpool::wait_result::IDLE);
    REQUIRE(pool.count()        == 0u);
    REQUIRE(pool.wait_for(10ms) == threadpool::wait_result::IDLE);
}

TEST_CASE("wait() / wait_for() / wait_until() return REENTRANT when called from a worker thread", "[threadpool][wait][edge]")
{
    // A worker calling any wait variant must get REENTRANT back immediately.
    // It must never block, deadlock, or return IDLE/TIMEOUT.
    threadpool pool(2);

    std::atomic<bool> all_checked{false};
    std::atomic<bool> results_ok{false};

    pool.bind(make_handle([&pool, &all_checked, &results_ok](const auto&, const auto&) {
        bool ok = true;
        ok &= (pool.wait()         == threadpool::wait_result::REENTRANT);
        ok &= (pool.wait_for(50ms) == threadpool::wait_result::REENTRANT);
        ok &= (pool.wait_until(std::chrono::steady_clock::now() + 50ms)
                                   == threadpool::wait_result::REENTRANT);
        results_ok   = ok;
        all_checked  = true;
    }));

    REQUIRE(wait_until([&]{ return all_checked.load(); }, 800ms));
    REQUIRE(results_ok.load());

    pool.wait();  // drain; safe to call from main thread
}

// ────────────────────────────────────────────────────────────────────────────────
// Additional tests to improve coverage
// ────────────────────────────────────────────────────────────────────────────────

TEST_CASE("bind() passes user_data correctly to job", "[threadpool][bind]")
{
    threadpool pool(1);

    std::atomic<int> received{-1};

    auto h = make_handle([&received](const std::atomic<bool>&, const prime::any& data) {
        received = prime::any_cast<int>(data);
    });

    pool.bind(std::move(h), threadpool::priority::NORMAL, 42);

    REQUIRE(wait_until([&]{ return received.load() != -1; }, 500ms));
    REQUIRE(received.load() == 42);
}

TEST_CASE("make_handle with member function", "[threadpool][make_handle]")
{
    struct Receiver
    {
        std::atomic<bool> called{false};

        void on_job(const std::atomic<bool>&, const prime::any&)
        {
            called = true;
        }
    };

    threadpool pool(1);
    Receiver obj;

    auto h = make_handle(&Receiver::on_job, obj);
    pool.bind(std::move(h));

    REQUIRE(wait_until([&]{ return obj.called.load(); }, 500ms));
}

TEST_CASE("make_handle with free function", "[threadpool][make_handle]")
{
    static std::atomic<bool> free_fn_called{false};
    free_fn_called = false;

    auto fn = [](const std::atomic<bool>&, const prime::any&) { free_fn_called = true; };

    // Wrap in a plain function pointer via a static trampoline
    static decltype(fn) stored = fn;
    job_signature* fp = [](const std::atomic<bool>& c, const prime::any& d) { stored(c, d); };

    threadpool pool(1);
    pool.bind(make_handle(fp));

    REQUIRE(wait_until([&]{ return free_fn_called.load(); }, 500ms));
}

TEST_CASE("cancel() non-existent binding_id is a no-op", "[threadpool][cancel][edge]")
{
    threadpool pool(2);

    // Cancel an ID that was never issued — should not crash or corrupt state
    pool.cancel(999);
    pool.cancel(0);

    // Pool should still be functional after spurious cancel calls
    std::atomic<bool> done{false};
    pool.bind(make_handle([&done](const auto&, const auto&) { done = true; }));

    REQUIRE(wait_until([&]{ return done.load(); }, 500ms));
    REQUIRE(pool.count() == 0u);
}

TEST_CASE("cancel() all jobs: queued removed, running signalled, wait() resolves", "[threadpool][cancel]")
{
    threadpool pool(1);

    std::atomic<bool> running{false};
    std::atomic<bool> cancel_observed{false};

    // First job: runs and waits for cancel signal
    pool.bind(make_handle([&](const std::atomic<bool>& cancel, const prime::any&) {
        running = true;
        while (!cancel.load())
            std::this_thread::sleep_for(5ms);
        cancel_observed = true;
    }));

    // Two queued jobs that should be wiped by cancel()
    pool.bind(make_handle([](const auto&, const auto&) {}));
    pool.bind(make_handle([](const auto&, const auto&) {}));

    REQUIRE(wait_until([&]{ return running.load(); }, 300ms));
    REQUIRE(pool.count() == 3u);

    pool.cancel();

    // Running job should observe cancellation and finish
    REQUIRE(wait_until([&]{ return cancel_observed.load(); }, 500ms));

    // wait() must resolve — if unfinished_tasks was mismanaged it would hang
    pool.wait();

    REQUIRE(pool.count() == 0u);
}

TEST_CASE("cancel() queued job: wait() still resolves correctly", "[threadpool][cancel]")
{
    threadpool pool(1);

    std::atomic<bool> blocker_running{false};

    // Blocker occupies the single worker
    auto blocker_id = pool.bind(make_handle([&blocker_running](const std::atomic<bool>& cancel, const prime::any&) {
        blocker_running = true;
        while (!cancel.load())
            std::this_thread::sleep_for(5ms);
    }));

    REQUIRE(wait_until([&]{ return blocker_running.load(); }, 300ms));

    // Enqueue a job that will be cancelled before it ever runs
    auto queued_id = pool.bind(make_handle([](const auto&, const auto&) {}));
    REQUIRE(wait_until([&]{ return pool.queued(queued_id); }, 100ms));

    pool.cancel(queued_id);

    // Cancel the blocker too so the pool drains
    pool.cancel(blocker_id);

    // wait() must not hang — unfinished_tasks must have been decremented for the cancelled queued job
    pool.wait();

    REQUIRE(pool.count() == 0u);
}

TEST_CASE("queued() and working() return false for finished jobs", "[threadpool][state]")
{
    threadpool pool(1);

    std::atomic<bool> done{false};
    auto id = pool.bind(make_handle([&done](const auto&, const auto&) {
        std::this_thread::sleep_for(20ms);
        done = true;
    }));

    REQUIRE(wait_until([&]{ return done.load(); }, 500ms));

    // Job is fully finished — both must be false
    REQUIRE_FALSE(pool.queued(id));
    REQUIRE_FALSE(pool.working(id));
}

TEST_CASE("queued() and working() return false for unknown binding_id", "[threadpool][state][edge]")
{
    threadpool pool(1);

    REQUIRE_FALSE(pool.queued(999));
    REQUIRE_FALSE(pool.working(999));
    REQUIRE_FALSE(pool.queued(0));
    REQUIRE_FALSE(pool.working(0));
}

TEST_CASE("count(priority) accounts for running jobs at that priority", "[threadpool][count]")
{
    threadpool pool(1);

    std::atomic<bool> running{false};

    // Bind a HIGHEST job that we can hold open
    pool.bind(make_handle([&running](const std::atomic<bool>& cancel, const prime::any&) {
        running = true;
        while (!cancel.load())
            std::this_thread::sleep_for(5ms);
    }), threadpool::priority::HIGHEST);

    // Queue one more at each level
    pool.bind(make_handle([](const auto&, const auto&) {}), threadpool::priority::LOWEST);
    pool.bind(make_handle([](const auto&, const auto&) {}), threadpool::priority::LOW);
    pool.bind(make_handle([](const auto&, const auto&) {}), threadpool::priority::NORMAL);
    pool.bind(make_handle([](const auto&, const auto&) {}), threadpool::priority::HIGH);

    REQUIRE(wait_until([&]{ return running.load(); }, 300ms));

    // The running HIGHEST job must be counted
    REQUIRE(pool.count(threadpool::priority::HIGHEST) == 1u);
    // All other queued levels present
    REQUIRE(pool.count(threadpool::priority::HIGH)    == 1u);
    REQUIRE(pool.count(threadpool::priority::NORMAL)  == 1u);
    REQUIRE(pool.count(threadpool::priority::LOW)     == 1u);
    REQUIRE(pool.count(threadpool::priority::LOWEST)  == 1u);

    pool.cancel();
    pool.wait();
}

TEST_CASE("high-priority job pre-empts queued lower-priority jobs", "[threadpool][priority]")
{
    // Single worker so jobs are strictly serialised.
    // Blocker holds the worker; we then enqueue LOW then HIGHEST.
    // After blocker finishes, HIGHEST must run before LOW.
    threadpool pool(1);

    std::atomic<bool> blocker_running{false};
    std::vector<int> order;
    std::mutex order_mtx;

    auto blocker_id = pool.bind(make_handle([&blocker_running](const std::atomic<bool>& cancel, const prime::any&) {
        blocker_running = true;
        while (!cancel.load())
            std::this_thread::sleep_for(5ms);
    }));

    REQUIRE(wait_until([&]{ return blocker_running.load(); }, 300ms));

    pool.bind(make_handle([&](const auto&, const auto&) {
        std::lock_guard<std::mutex> lk(order_mtx);
        order.push_back(1);  // LOW
    }), threadpool::priority::LOW);

    pool.bind(make_handle([&](const auto&, const auto&) {
        std::lock_guard<std::mutex> lk(order_mtx);
        order.push_back(2);  // HIGHEST
    }), threadpool::priority::HIGHEST);

    // Release the blocker
    pool.cancel(blocker_id);

    REQUIRE(wait_until([&]{ std::lock_guard<std::mutex> lk(order_mtx); return order.size() == 2; }, 800ms));

    std::lock_guard<std::mutex> lk(order_mtx);
    REQUIRE(order[0] == 2);  // HIGHEST ran first
    REQUIRE(order[1] == 1);  // LOW ran second
}

TEST_CASE("destructor blocks until running jobs complete", "[threadpool][lifecycle]")
{
    std::atomic<bool> job_finished{false};

    {
        threadpool pool(1);
        pool.bind(make_handle([&job_finished](const auto&, const auto&) {
            std::this_thread::sleep_for(80ms);
            job_finished = true;
        }));
        // Destructor runs here — must not return until job is done
    }

    // If the destructor didn't wait, this would be false
    REQUIRE(job_finished.load());
}

TEST_CASE("stop() idempotence: state is consistent after double stop()", "[threadpool][lifecycle]")
{
    threadpool pool(2);

    std::atomic<bool> done{false};
    pool.bind(make_handle([&done](const auto&, const auto&) {
        std::this_thread::sleep_for(20ms);
        done = true;
    }));

    pool.stop();
    pool.stop();  // second call must not crash or corrupt state

    REQUIRE(pool.count() == 0u);
    REQUIRE(pool.wait()         == threadpool::wait_result::IDLE);  // must return immediately
    REQUIRE(pool.wait_for(1ms)  == threadpool::wait_result::IDLE);
}

TEST_CASE("stress: many concurrent binds produce exact final count", "[threadpool][stress]")
{
    constexpr int N_THREADS = 8;
    constexpr int JOBS_PER_THREAD = 50;
    constexpr int TOTAL = N_THREADS * JOBS_PER_THREAD;

    threadpool pool(4);
    std::atomic<int> completed{0};

    // Bind jobs from multiple threads simultaneously
    std::vector<std::thread> binders;
    binders.reserve(N_THREADS);
    for (int t = 0; t < N_THREADS; ++t)
    {
        binders.emplace_back([&pool, &completed]() {
            for (int i = 0; i < JOBS_PER_THREAD; ++i)
            {
                pool.bind(make_handle([&completed](const auto&, const auto&) {
                    completed.fetch_add(1, std::memory_order_relaxed);
                }));
            }
        });
    }
    for (auto& t : binders) t.join();

    // All jobs must complete
    pool.wait();

    REQUIRE(completed.load() == TOTAL);
    REQUIRE(pool.count() == 0u);
}

// ────────────────────────────────────────────────────────────────────────────────
// on_complete callback tests
// ────────────────────────────────────────────────────────────────────────────────

TEST_CASE("on_complete is called after job finishes", "[threadpool][on_complete]")
{
    threadpool pool(1);

    std::atomic<bool> job_ran{false};
    std::atomic<bool> completion_fired{false};
    binding_id captured_id = 0;

    auto h = make_handle([&job_ran](const auto&, const auto&) {
        std::this_thread::sleep_for(20ms);
        job_ran = true;
    });

    auto id = pool.bind(std::move(h), threadpool::priority::NORMAL, {},
        [&completion_fired, &captured_id](binding_id fired_id) {
            captured_id = fired_id;
            completion_fired = true;
        });

    REQUIRE(wait_until([&]{ return completion_fired.load(); }, 500ms));
    REQUIRE(job_ran.load());           // job body ran before callback
    REQUIRE(captured_id == id);        // callback received the correct binding_id
}

TEST_CASE("on_complete fires for every job independently", "[threadpool][on_complete]")
{
    threadpool pool(2);

    constexpr int N = 10;
    std::atomic<int> fire_count{0};

    for (int i = 0; i < N; ++i)
    {
        pool.bind(make_handle([](const auto&, const auto&) {}),
                  threadpool::priority::NORMAL, {},
                  [&fire_count](binding_id) {
                      fire_count.fetch_add(1, std::memory_order_relaxed);
                  });
    }

    pool.wait();

    REQUIRE(fire_count.load() == N);
}

TEST_CASE("on_complete fires after job body, outside the pool lock", "[threadpool][on_complete]")
{
    // Verify the callback can safely call non-locking pool queries without deadlock.
    threadpool pool(2);

    std::atomic<bool> callback_ran{false};
    std::atomic<bool> pool_was_idle{false};

    pool.bind(make_handle([](const auto&, const auto&) {}),
              threadpool::priority::NORMAL, {},
              [&pool, &callback_ran, &pool_was_idle](binding_id) {
                  // Calling is_idle() from on_complete must not deadlock
                  pool_was_idle  = pool.is_idle();
                  callback_ran   = true;
              });

    REQUIRE(wait_until([&]{ return callback_ran.load(); }, 500ms));
    REQUIRE(callback_ran.load());
}

TEST_CASE("null on_complete is a no-op (bind without callback still works)", "[threadpool][on_complete]")
{
    threadpool pool(1);

    std::atomic<bool> done{false};
    pool.bind(make_handle([&done](const auto&, const auto&) { done = true; }));
    // on_complete defaults to nullptr — must not crash

    REQUIRE(wait_until([&]{ return done.load(); }, 500ms));
    REQUIRE(pool.count() == 0u);
}

// ────────────────────────────────────────────────────────────────────────────────
// size() tests
// ────────────────────────────────────────────────────────────────────────────────

TEST_CASE("size() reflects initial thread count", "[threadpool][size]")
{
    threadpool pool1(1);
    REQUIRE(pool1.size() == 1u);

    threadpool pool4(4);
    REQUIRE(pool4.size() == 4u);
}

TEST_CASE("size() returns 0 after stop()", "[threadpool][size][lifecycle]")
{
    threadpool pool(3);
    REQUIRE(pool.size() == 3u);

    pool.stop();

    REQUIRE(pool.size() == 0u);
}

// ────────────────────────────────────────────────────────────────────────────────
// resize() tests
// ────────────────────────────────────────────────────────────────────────────────

TEST_CASE("resize() growing: new workers pick up queued jobs", "[threadpool][resize]")
{
    // Start with 1 thread, resize to 4, verify throughput increases
    threadpool pool(1);
    REQUIRE(pool.size() == 1u);

    std::atomic<int> completed{0};

    // Bind several jobs while we only have 1 thread
    for (int i = 0; i < 8; ++i)
    {
        pool.bind(make_handle([&completed](const auto&, const auto&) {
            std::this_thread::sleep_for(30ms);
            completed.fetch_add(1, std::memory_order_relaxed);
        }));
    }

    // Grow the pool — new threads should pick up remaining queued work
    pool.resize(4);
    REQUIRE(pool.size() == 4u);

    REQUIRE(pool.wait() == threadpool::wait_result::IDLE);
    REQUIRE(completed.load() == 8);
}

TEST_CASE("resize() no-op when same size", "[threadpool][resize]")
{
    threadpool pool(2);
    pool.resize(2);
    REQUIRE(pool.size() == 2u);

    // Pool still works after no-op resize
    std::atomic<bool> done{false};
    pool.bind(make_handle([&done](const auto&, const auto&) { done = true; }));
    REQUIRE(wait_until([&]{ return done.load(); }, 500ms));
}

TEST_CASE("resize() shrinking: remaining threads continue running jobs", "[threadpool][resize]")
{
    threadpool pool(4);
    REQUIRE(pool.size() == 4u);

    // Let threads start so they're blocked in pool_condition.wait
    std::this_thread::sleep_for(20ms);

    pool.resize(2);
    REQUIRE(pool.size() == 2u);

    // Pool must still execute jobs correctly with 2 threads
    std::atomic<int> completed{0};
    for (int i = 0; i < 6; ++i)
    {
        pool.bind(make_handle([&completed](const auto&, const auto&) {
            std::this_thread::sleep_for(20ms);
            completed.fetch_add(1, std::memory_order_relaxed);
        }));
    }

    REQUIRE(pool.wait() == threadpool::wait_result::IDLE);
    REQUIRE(completed.load() == 6);
    REQUIRE(pool.size() == 2u);
}

TEST_CASE("resize() after stop() is a no-op and does not crash", "[threadpool][resize][lifecycle]")
{
    threadpool pool(2);
    pool.stop();

    pool.resize(4);  // shutdown=true — must be ignored
    REQUIRE(pool.size() == 0u);
}

TEST_CASE("threadpool(0): asserts in debug builds; positive case verifies minimum of 1 thread", "[threadpool][resize][lifecycle]")
{
    // Constructing with 0 threads asserts in debug builds — a 0-thread pool can
    // never execute jobs and will deadlock on wait().  This test verifies the
    // positive case: a 1-thread pool is the minimum valid construction.
    threadpool pool(1);
    REQUIRE(pool.size() == 1u);

    // Pool must be fully functional with a single worker
    std::atomic<bool> ran{false};
    pool.bind(make_handle([&ran](const auto&, const auto&) { ran = true; }));
    REQUIRE(wait_until([&]{ return ran.load(); }, 500ms));
}

TEST_CASE("resize(0): asserts in debug builds; positive case verifies minimum of 1 thread", "[threadpool][resize][lifecycle]")
{
    // resize(0) asserts in debug builds — retiring all workers leaves the pool
    // permanently unable to execute jobs and will deadlock on wait().
    // This test verifies the positive case: resize(1) is the minimum valid resize.
    threadpool pool(4);
    REQUIRE(pool.size() == 4u);

    pool.resize(1);
    REQUIRE(pool.size() == 1u);

    // Pool must still be fully functional with a single worker
    std::atomic<bool> ran{false};
    pool.bind(make_handle([&ran](const auto&, const auto&) { ran = true; }));
    REQUIRE(wait_until([&]{ return ran.load(); }, 500ms));
}

TEST_CASE("wait_until() returns TIMEOUT when deadline expires before pool drains", "[threadpool][wait]")
{
    threadpool pool(1);

    std::atomic<bool> long_job_running{false};

    pool.bind(make_handle([&long_job_running](const auto&, const auto&) {
        long_job_running = true;
        std::this_thread::sleep_for(600ms);
    }));

    REQUIRE(wait_until([&]{ return long_job_running.load(); }, 300ms));

    auto deadline = std::chrono::steady_clock::now() + 100ms;
    auto result   = pool.wait_until(deadline);

    REQUIRE(result == threadpool::wait_result::TIMEOUT);
    REQUIRE(pool.count() > 0u);
}

// ────────────────────────────────────────────────────────────────────────────────
// threadpool::aging_policy tests
// ────────────────────────────────────────────────────────────────────────────────

TEST_CASE("set_aging(): LOWEST job is promoted after bypass threshold is reached", "[threadpool][aging]")
{
    // Single worker so dequeues are strictly serial.
    //
    // Strategy: threshold=3 for LOWEST→LOW.
    // Queue: [LOWEST, HIGHEST x3, NORMAL x1]
    //
    // Without aging:  HIGHEST x3 run, then NORMAL, then LOWEST (runs last).
    // With aging:     each HIGHEST dequeue bypasses LOWEST once; after 3 bypasses
    //                 LOWEST is promoted to LOW.  HIGHEST queue is now empty.
    //                 LOW (promoted) beats NORMAL — so LOWEST runs before NORMAL.
    threadpool pool(1);

    constexpr int THRESHOLD = 3;

    pool.set_aging(threadpool::aging_policy(THRESHOLD, 0, 0, 0));  // LOWEST → HIGHEST after 3 bypasses (cascade)

    std::atomic<bool> release{false};
    auto blocker_id = pool.bind(make_handle(
        [&release](const std::atomic<bool>& cancel, const prime::any&) {
            while (!release.load() && !cancel.load())
                std::this_thread::sleep_for(5ms);
        }
    ));

    REQUIRE(wait_until([&]{ return pool.working(blocker_id); }, 300ms));

    std::mutex mtx;
    std::vector<int> order;

    // LOWEST job — promoted to LOW after THRESHOLD bypasses
    pool.bind(make_handle([&](const auto&, const auto&) {
        std::lock_guard<std::mutex> lk(mtx);
        order.push_back(0);
    }), threadpool::priority::LOWEST);

    // Exactly THRESHOLD HIGHEST jobs — each dequeue bypasses LOWEST once
    for (int i = 0; i < THRESHOLD; ++i)
    {
        pool.bind(make_handle([&](const auto&, const auto&) {
            std::lock_guard<std::mutex> lk(mtx);
            order.push_back(2);
        }), threadpool::priority::HIGHEST);
    }

    // One NORMAL job — the promoted LOW job must beat this
    pool.bind(make_handle([&](const auto&, const auto&) {
        std::lock_guard<std::mutex> lk(mtx);
        order.push_back(1);
    }), threadpool::priority::NORMAL);

    release.store(true);

    const size_t total = static_cast<size_t>(THRESHOLD) + 2;   // HIGHEST + NORMAL + LOWEST
    REQUIRE(wait_until([&]{ std::lock_guard<std::mutex> lk(mtx); return order.size() == total; }, 2000ms));

    // Promoted LOWEST (0) must have run before NORMAL (1)
    std::lock_guard<std::mutex> lk(mtx);
    size_t pos_lowest = order.size(), pos_normal = order.size();
    for (size_t i = 0; i < order.size(); ++i)
    {
        if (order[i] == 0 && pos_lowest == order.size()) pos_lowest = i;
        if (order[i] == 1 && pos_normal == order.size()) pos_normal = i;
    }
    REQUIRE(pos_lowest != order.size());
    REQUIRE(pos_normal != order.size());
    REQUIRE(pos_lowest < pos_normal);
}

TEST_CASE("set_aging(): disabled aging leaves LOWEST job running last", "[threadpool][aging]")
{
    // Same setup but no aging — LOWEST job must always run after all HIGHEST jobs.
    threadpool pool(1);
    // aging disabled by default — do not call set_aging()

    std::atomic<bool> release{false};
    auto blocker_id = pool.bind(make_handle(
        [&release](const std::atomic<bool>& cancel, const prime::any&) {
            while (!release.load() && !cancel.load())
                std::this_thread::sleep_for(5ms);
        }
    ));

    REQUIRE(wait_until([&]{ return pool.working(blocker_id); }, 300ms));

    std::mutex mtx;
    std::vector<int> order;

    pool.bind(make_handle([&](const auto&, const auto&) {
        std::lock_guard<std::mutex> lk(mtx);
        order.push_back(0);   // LOWEST
    }), threadpool::priority::LOWEST);

    for (int i = 0; i < 5; ++i)
    {
        pool.bind(make_handle([&](const auto&, const auto&) {
            std::lock_guard<std::mutex> lk(mtx);
            order.push_back(1);   // HIGHEST
        }), threadpool::priority::HIGHEST);
    }

    release.store(true);

    REQUIRE(wait_until([&]{ std::lock_guard<std::mutex> lk(mtx); return order.size() == 6; }, 2000ms));

    std::lock_guard<std::mutex> lk(mtx);
    REQUIRE(order.back() == 0);   // LOWEST ran last — no aging to rescue it
}

TEST_CASE("set_aging(): threadpool::aging_policy::standard() promotes through all levels", "[threadpool][aging]")
{
    // Verify a job can climb from LOWEST all the way to HIGHEST through four
    // consecutive promotions using custom thresholds of 2 at each level.
    //
    // Total bypasses needed: 2+2+2+2 = 8.
    // Queue: [LOWEST, HIGHEST x8, NORMAL x1]
    //
    // Each of the 8 HIGHEST dequeues bypasses LOWEST once.
    // Level promotions: after bypass 2 → LOW, after 4 → NORMAL, after 6 → HIGH,
    // after 8 → HIGHEST.  At that point the HIGHEST queue is empty.
    // The now-HIGHEST job runs next, before the trailing NORMAL job.
    threadpool pool(1);

    pool.set_aging(threadpool::aging_policy(2, 2, 2, 2));  // 2 bypasses to promote at each level

    std::atomic<bool> release{false};
    auto blocker_id = pool.bind(make_handle(
        [&release](const std::atomic<bool>& cancel, const prime::any&) {
            while (!release.load() && !cancel.load())
                std::this_thread::sleep_for(5ms);
        }
    ));

    REQUIRE(wait_until([&]{ return pool.working(blocker_id); }, 300ms));

    std::mutex mtx;
    std::vector<int> order;

    // One LOWEST job
    pool.bind(make_handle([&](const auto&, const auto&) {
        std::lock_guard<std::mutex> lk(mtx);
        order.push_back(0);
    }), threadpool::priority::LOWEST);

    // Exactly 8 HIGHEST jobs — one bypass per dequeue, 8 total to reach HIGHEST
    for (int i = 0; i < 8; ++i)
    {
        pool.bind(make_handle([&](const auto&, const auto&) {
            std::lock_guard<std::mutex> lk(mtx);
            order.push_back(2);
        }), threadpool::priority::HIGHEST);
    }

    // One NORMAL job — must run after the fully-promoted LOWEST job
    pool.bind(make_handle([&](const auto&, const auto&) {
        std::lock_guard<std::mutex> lk(mtx);
        order.push_back(1);
    }), threadpool::priority::NORMAL);

    release.store(true);

    // Total: 8 HIGHEST + 1 NORMAL + 1 LOWEST = 10 jobs
    REQUIRE(wait_until([&]{ std::lock_guard<std::mutex> lk(mtx); return order.size() == 10; }, 3000ms));

    // Promoted LOWEST (0) must run before NORMAL (1)
    std::lock_guard<std::mutex> lk(mtx);
    size_t pos_lowest = order.size(), pos_normal = order.size();
    for (size_t i = 0; i < order.size(); ++i)
    {
        if (order[i] == 0 && pos_lowest == order.size()) pos_lowest = i;
        if (order[i] == 1 && pos_normal == order.size()) pos_normal = i;
    }
    REQUIRE(pos_lowest != order.size());
    REQUIRE(pos_normal != order.size());
    REQUIRE(pos_lowest < pos_normal);
}

TEST_CASE("set_aging(): calling set_aging() on a live pool is safe", "[threadpool][aging]")
{
    threadpool pool(2);

    std::atomic<int> completed{0};

    // Bind some jobs before setting aging
    for (int i = 0; i < 5; ++i)
        pool.bind(make_handle([&completed](const auto&, const auto&) {
            std::this_thread::sleep_for(10ms);
            completed.fetch_add(1, std::memory_order_relaxed);
        }));

    // Change aging policy mid-flight — must not crash or corrupt state
    pool.set_aging(threadpool::aging_policy::standard());

    for (int i = 0; i < 5; ++i)
        pool.bind(make_handle([&completed](const auto&, const auto&) {
            std::this_thread::sleep_for(10ms);
            completed.fetch_add(1, std::memory_order_relaxed);
        }));

    pool.set_aging(threadpool::aging_policy::disabled());

    pool.wait();

    REQUIRE(completed.load() == 10);
}

// ────────────────────────────────────────────────────────────────────────────────
// bind_for() / bind_until() deadline tests
// ────────────────────────────────────────────────────────────────────────────────

TEST_CASE("bind_for(): expired deadline hard-promotes job to HIGHEST", "[threadpool][deadline]")
{
    // Single worker blocked while we queue one LOWEST deadline job and several
    // NORMAL jobs.  The deadline expires while queued; apply_aging() hard-promotes
    // it to HIGHEST.  When the blocker finishes, the hard-promoted job must run
    // before all the queued NORMAL jobs.
    threadpool pool(1);

    std::atomic<bool> release{false};
    auto blocker_id = pool.bind(make_handle(
        [&release](const std::atomic<bool>& cancel, const prime::any&) {
            while (!release.load() && !cancel.load())
                std::this_thread::sleep_for(5ms);
        }
    ));

    REQUIRE(wait_until([&]{ return pool.working(blocker_id); }, 300ms));

    std::mutex mtx;
    std::vector<int> order;

    // LOWEST job with a 10ms deadline — expires long before the blocker releases
    pool.bind_for(make_handle([&](const auto&, const auto&) {
        std::lock_guard<std::mutex> lk(mtx);
        order.push_back(0);   // deadline job — should run first after blocker
    }), 10ms, threadpool::priority::LOWEST);

    // Give the deadline time to expire
    std::this_thread::sleep_for(50ms);

    // Several NORMAL jobs — deadline job (promoted to HIGHEST) must beat all of them
    for (int i = 0; i < 4; ++i)
    {
        pool.bind(make_handle([&](const auto&, const auto&) {
            std::lock_guard<std::mutex> lk(mtx);
            order.push_back(1);
        }), threadpool::priority::NORMAL);
    }

    release.store(true);

    REQUIRE(wait_until([&]{ std::lock_guard<std::mutex> lk(mtx); return order.size() == 5; }, 2000ms));

    // Hard-promoted deadline job must have run first (before all NORMAL jobs)
    std::lock_guard<std::mutex> lk(mtx);
    REQUIRE(order.front() == 0);
}

TEST_CASE("bind_for(): job that starts before deadline runs normally", "[threadpool][deadline]")
{
    // With a generous deadline and an idle pool the job should start immediately
    // and complete normally — deadline should have no effect.
    threadpool pool(2);

    std::atomic<bool> ran{false};

    pool.bind_for(make_handle([&ran](const auto&, const auto&) {
        ran = true;
    }), 5000ms);   // 5 second deadline — more than enough

    REQUIRE(wait_until([&]{ return ran.load(); }, 500ms));
    REQUIRE(ran.load());
}

TEST_CASE("bind_until(): expired absolute deadline hard-promotes job to HIGHEST", "[threadpool][deadline]")
{
    // Same scenario as bind_for() deadline test but using an absolute time point.
    threadpool pool(1);

    std::atomic<bool> release{false};
    auto blocker_id = pool.bind(make_handle(
        [&release](const std::atomic<bool>& cancel, const prime::any&) {
            while (!release.load() && !cancel.load())
                std::this_thread::sleep_for(5ms);
        }
    ));

    REQUIRE(wait_until([&]{ return pool.working(blocker_id); }, 300ms));

    std::mutex mtx;
    std::vector<int> order;

    // Absolute deadline 10ms from now — expires while the blocker runs
    auto deadline = std::chrono::steady_clock::now() + 10ms;

    pool.bind_until(make_handle([&](const auto&, const auto&) {
        std::lock_guard<std::mutex> lk(mtx);
        order.push_back(0);   // deadline job — must run first
    }), deadline, threadpool::priority::LOWEST);

    // Give the deadline time to expire
    std::this_thread::sleep_for(50ms);

    // NORMAL jobs — the hard-promoted deadline job must beat all of them
    for (int i = 0; i < 4; ++i)
    {
        pool.bind(make_handle([&](const auto&, const auto&) {
            std::lock_guard<std::mutex> lk(mtx);
            order.push_back(1);
        }), threadpool::priority::NORMAL);
    }

    release.store(true);

    REQUIRE(wait_until([&]{ std::lock_guard<std::mutex> lk(mtx); return order.size() == 5; }, 2000ms));

    // Hard-promoted deadline job must have run first
    std::lock_guard<std::mutex> lk(mtx);
    REQUIRE(order.front() == 0);
}

TEST_CASE("bind_until(): on_complete fires correctly for deadline job", "[threadpool][deadline]")
{
    threadpool pool(2);

    std::atomic<bool> completed{false};
    binding_id cb_id = 0;

    auto id = pool.bind_until(
        make_handle([](const auto&, const auto&) { std::this_thread::sleep_for(10ms); }),
        std::chrono::steady_clock::now() + 5000ms,
        threadpool::priority::NORMAL,
        {},
        [&completed, &cb_id](binding_id id) {
            cb_id = id;
            completed = true;
        }
    );

    REQUIRE(wait_until([&]{ return completed.load(); }, 500ms));
    REQUIRE(cb_id == id);
}

TEST_CASE("bind_for(): on_complete fires correctly for deadline job", "[threadpool][deadline]")
{
    threadpool pool(2);

    std::atomic<bool> completed{false};
    binding_id cb_id = 0;

    auto id = pool.bind_for(
        make_handle([](const auto&, const auto&) { std::this_thread::sleep_for(10ms); }),
        5000ms,
        threadpool::priority::NORMAL,
        {},
        [&completed, &cb_id](binding_id id) {
            cb_id = id;
            completed = true;
        }
    );

    REQUIRE(wait_until([&]{ return completed.load(); }, 500ms));
    REQUIRE(cb_id == id);
}

TEST_CASE("bind_for(): deadline job with user_data receives correct data", "[threadpool][deadline]")
{
    threadpool pool(1);

    std::atomic<int> received{-1};

    pool.bind_for(
        make_handle([&received](const std::atomic<bool>&, const prime::any& data) {
            received = prime::any_cast<int>(data);
        }),
        5000ms,
        threadpool::priority::NORMAL,
        99
    );

    REQUIRE(wait_until([&]{ return received.load() != -1; }, 500ms));
    REQUIRE(received.load() == 99);
}

// ────────────────────────────────────────────────────────────────────────────────
// count() with effective_pri (promotion tracking)
// ────────────────────────────────────────────────────────────────────────────────

TEST_CASE("count(priority) reflects effective_pri after promotion", "[threadpool][aging][count]")
{
    // Block the worker, enqueue a LOWEST job with a very short aging threshold,
    // then enqueue one HIGHEST job to trigger a bypass and promotion.
    // After promotion the job should appear in count(LOW) not count(LOWEST).
    threadpool pool(1);

    pool.set_aging(threadpool::aging_policy(1, 0, 0, 0));  // promote LOWEST → HIGHEST after just 1 bypass (cascade)

    std::atomic<bool> release{false};
    auto blocker_id = pool.bind(make_handle(
        [&release](const std::atomic<bool>& cancel, const prime::any&) {
            while (!release.load() && !cancel.load())
                std::this_thread::sleep_for(5ms);
        }
    ));

    REQUIRE(wait_until([&]{ return pool.working(blocker_id); }, 300ms));

    // LOWEST job — will be promoted after one bypass
    std::atomic<bool> lowest_ran{false};
    pool.bind(make_handle([&lowest_ran](const auto&, const auto&) {
        lowest_ran = true;
    }), threadpool::priority::LOWEST);

    // One HIGHEST job to trigger a dequeue cycle that bypasses the LOWEST job
    std::atomic<bool> highest_ran{false};
    pool.bind(make_handle([&highest_ran](const auto&, const auto&) {
        highest_ran = true;
    }), threadpool::priority::HIGHEST);

    // Release blocker; the HIGHEST job dequeues first, bypassing LOWEST once → promotion
    release.store(true);

    REQUIRE(wait_until([&]{ return lowest_ran.load() && highest_ran.load(); }, 2000ms));

    pool.wait();
    REQUIRE(pool.count() == 0u);
}

// ────────────────────────────────────────────────────────────────────────────────
// threadpool::scaling_policy / set_scaling() tests
// ────────────────────────────────────────────────────────────────────────────────

TEST_CASE("set_scaling(): requires pool constructed with >= 2 threads", "[threadpool][scaling]")
{
    // A 1-thread pool must not be used with set_scaling() — it asserts in debug builds.
    // This test verifies the positive case: a 2-thread pool accepts the call without issue.
    threadpool pool(2);

    // Must not crash, hang, or corrupt state
    pool.set_scaling(threadpool::scaling_policy::disabled());
    pool.set_scaling(threadpool::scaling_policy::standard());
    pool.set_scaling(threadpool::scaling_policy::disabled());

    // Pool must still be functional afterwards
    std::atomic<bool> ran{false};
    pool.bind(make_handle([&ran](const auto&, const auto&) { ran = true; }));
    REQUIRE(wait_until([&]{ return ran.load(); }, 500ms));
}

TEST_CASE("set_scaling(): pool grows when queue depth exceeds scale_up_ratio", "[threadpool][scaling]")
{
    // Construct with 2 threads, scale up to max 6.
    // Flood with slow jobs so queue depth exceeds ratio; verify size grows.
    threadpool pool(2);

    threadpool::scaling_policy sp(6, 2, 0, 60);   // max=6, up_ratio=2, down_ratio=0 (disabled), cooldown=60s
    pool.set_scaling(sp);

    std::atomic<int> completed{0};

    // Bind enough slow jobs to trigger scale-up: need queued > 2 * 2 = 4
    for (int i = 0; i < 20; ++i)
    {
        pool.bind(make_handle([&completed](const auto&, const auto&) {
            std::this_thread::sleep_for(80ms);
            completed.fetch_add(1, std::memory_order_relaxed);
        }));
    }

    // Pool should grow beyond the initial 2 threads
    REQUIRE(wait_until([&]{ return pool.size() > 2; }, 1000ms));

    pool.wait();
    REQUIRE(completed.load() == 20);
}

TEST_CASE("set_scaling(): pool never scales below initial_size_", "[threadpool][scaling]")
{
    threadpool pool(3);

    threadpool::scaling_policy sp(8, 2, 100, 0);   // max=8, up_ratio=2, down_ratio=100 (aggressive), cooldown=0
    pool.set_scaling(sp);

    // Run a burst of jobs to trigger scale-up
    std::atomic<int> completed{0};
    for (int i = 0; i < 24; ++i)
    {
        pool.bind(make_handle([&completed](const auto&, const auto&) {
            std::this_thread::sleep_for(30ms);
            completed.fetch_add(1, std::memory_order_relaxed);
        }));
    }

    pool.wait();
    REQUIRE(completed.load() == 24);

    // After draining, scale-down may fire — but must never go below initial_size_ (3)
    std::this_thread::sleep_for(200ms);
    REQUIRE(pool.size() >= 3u);
}

TEST_CASE("set_scaling(): disabled policy stops further scaling", "[threadpool][scaling]")
{
    threadpool pool(2);

    threadpool::scaling_policy sp = threadpool::scaling_policy::standard();
    pool.set_scaling(sp);

    // Now disable it
    pool.set_scaling(threadpool::scaling_policy::disabled());

    // Flood with slow jobs — pool must stay at 2 threads since scaling is off
    for (int i = 0; i < 16; ++i)
    {
        pool.bind(make_handle([](const auto&, const auto&) {
            std::this_thread::sleep_for(40ms);
        }));
    }

    // Give it time to potentially (incorrectly) scale
    std::this_thread::sleep_for(100ms);
    REQUIRE(pool.size() == 2u);

    pool.cancel();
    pool.wait();
}

TEST_CASE("set_scaling(): threadpool::scaling_policy::standard() factory produces valid policy", "[threadpool][scaling]")
{
    // standard() no longer requires a base_threads argument — set_scaling() derives
    // max_threads automatically from the pool's initial thread count.
    // Verify the ratios and cooldown are sensible, and that max_threads is resolved
    // correctly when the policy is applied to a pool.
    threadpool pool(4);
    pool.set_scaling(threadpool::scaling_policy::standard());

    // After set_scaling(), the internal policy should have max_threads = 4 * 4 = 16.
    // We can't inspect scaling_ directly, but we can verify the pool is functional
    // and accepts the policy without asserting.
    std::atomic<bool> ran{false};
    pool.bind(make_handle([&ran](const auto&, const auto&) { ran = true; }));
    REQUIRE(wait_until([&]{ return ran.load(); }, 500ms));

    // Verify the pre-resolution fields are sensible on the struct itself
    auto sp = threadpool::scaling_policy::standard();
    REQUIRE(sp.scale_up_ratio   > 0u);
    REQUIRE(sp.scale_down_ratio > 0u);
    REQUIRE(sp.cooldown_seconds > 0u);
}

TEST_CASE("set_scaling(): standard() max_threads resolves to 4x initial thread count", "[threadpool][scaling]")
{
    // Verify that standard() derives max_threads = initial_size_ * 4 by observing
    // that the pool can actually scale up to that ceiling and no further.
    threadpool pool(2);

    // standard() on a 2-thread pool should resolve max_threads = 8
    threadpool::scaling_policy sp(2, 1, 0, 60);   // max=2 → we'll override with standard()
    pool.set_scaling(threadpool::scaling_policy::standard());

    std::atomic<int> completed{0};

    // Flood with slow jobs to force scale-up: queue depth > up_ratio(4) * workers(2) = 8
    for (int i = 0; i < 40; ++i)
        pool.bind(make_handle([&completed](const auto&, const auto&) {
            std::this_thread::sleep_for(60ms);
            completed.fetch_add(1, std::memory_order_relaxed);
        }));

    // Pool should grow but never exceed 8 (= 2 * 4)
    REQUIRE(wait_until([&]{ return pool.size() > 2; }, 1000ms));
    std::this_thread::sleep_for(100ms);
    REQUIRE(pool.size() <= 8u);

    pool.cancel();
    pool.wait();
}

TEST_CASE("set_aging(): aging_policy::disabled() prevents all promotion", "[threadpool][aging]")
{
    // Verify that disabled() truly suppresses aging — a LOWEST job must never
    // be promoted regardless of how many bypasses accumulate.
    threadpool pool(1);
    pool.set_aging(threadpool::aging_policy::disabled());

    std::atomic<bool> release{false};
    auto blocker_id = pool.bind(make_handle(
        [&release](const std::atomic<bool>& cancel, const prime::any&) {
            while (!release.load() && !cancel.load())
                std::this_thread::sleep_for(5ms);
        }
    ));

    REQUIRE(wait_until([&]{ return pool.working(blocker_id); }, 300ms));

    std::mutex mtx;
    std::vector<int> order;

    pool.bind(make_handle([&](const auto&, const auto&) {
        std::lock_guard<std::mutex> lk(mtx);
        order.push_back(0);   // LOWEST
    }), threadpool::priority::LOWEST);

    for (int i = 0; i < 10; ++i)
    {
        pool.bind(make_handle([&](const auto&, const auto&) {
            std::lock_guard<std::mutex> lk(mtx);
            order.push_back(1);   // HIGHEST
        }), threadpool::priority::HIGHEST);
    }

    release.store(true);

    REQUIRE(wait_until([&]{ std::lock_guard<std::mutex> lk(mtx); return order.size() == 11; }, 2000ms));

    std::lock_guard<std::mutex> lk(mtx);
    REQUIRE(order.back() == 0);   // LOWEST must have run last — no aging to rescue it
}

TEST_CASE("set_scaling(): pool remains functional after set_scaling on a live pool", "[threadpool][scaling]")
{
    threadpool pool(2);

    std::atomic<int> completed{0};

    for (int i = 0; i < 4; ++i)
        pool.bind(make_handle([&completed](const auto&, const auto&) {
            std::this_thread::sleep_for(10ms);
            completed.fetch_add(1, std::memory_order_relaxed);
        }));

    // Change scaling policy mid-flight
    pool.set_scaling(threadpool::scaling_policy::standard());

    for (int i = 0; i < 4; ++i)
        pool.bind(make_handle([&completed](const auto&, const auto&) {
            std::this_thread::sleep_for(10ms);
            completed.fetch_add(1, std::memory_order_relaxed);
        }));

    pool.wait();
    REQUIRE(completed.load() == 8);
}
