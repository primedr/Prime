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

//#define PRIME_TP_DEBUG
#include "prime_threadpool.h"

#include <algorithm>
#include <cassert>
#include <utility>

using namespace prime;

thread_local bool threadpool::in_worker_thread = false;

///-----------------------------------------------------------------------------
///
threadpool::threadpool
(
    size_t threads   ///< initial and minimum number of worker threads
)
: initial_size_(threads),
  target_size(threads),
  last_scale_down_(std::chrono::steady_clock::now())
{
    assert(threads > 0 &&
           "threadpool requires at least 1 worker thread; "
           "a 0-thread pool can never execute jobs and will deadlock on wait().");

    shutdown    = false;
    next_job_id = 1;
    // aging_ and scaling_ are default-constructed — both disabled

    // Workers read the list under pool_mutex as soon as they start, so it is
    // built under the same lock (resize and auto-scaling do the same)
    std::unique_lock<std::mutex> lk(pool_mutex);

    for (size_t i = 0; i < threads; ++i)
        workers.emplace_back(&threadpool::thread_entry, this);
}

///-----------------------------------------------------------------------------
///
threadpool::~threadpool
()
{
    wait();
    stop();
}

///-----------------------------------------------------------------------------
///
void threadpool::set_aging
(
    aging_policy policy   ///< new aging policy; pass threadpool::aging_policy::disabled() to turn off
)
{
    std::unique_lock<std::mutex> lk(pool_mutex);
    aging_ = policy;
}

///-----------------------------------------------------------------------------
/// Requires the pool to have been constructed with >= 2 threads.
/// A 0- or 1-thread pool is assumed to be deliberately serialised and asserts.
/// If the new max_threads ceiling is below the current worker count,
/// scale-down begins immediately rather than waiting for the next job to finish.
///
void threadpool::set_scaling
(
    scaling_policy policy   ///< new scaling policy; pass threadpool::scaling_policy::disabled() to turn off
)
{
    assert(initial_size_ >= 2 &&
           "set_scaling() requires a pool constructed with >= 2 threads; "
           "a 0- or 1-thread pool is assumed to be deliberately serialised.");

    // When standard() is used, max_threads is left at 0 and resolved here from
    // the pool's own initial thread count, so the caller never needs to supply it.
    // A fully disabled policy also has max_threads=0 but has zero ratios, so the
    // two cases are distinguishable.
    if (policy.max_threads == 0 && policy.scale_up_ratio > 0)
        policy.max_threads = initial_size_ * 4;

    std::unique_lock<std::mutex> lk(pool_mutex);
    scaling_ = policy;

    if (policy.max_threads > 0 && workers.size() > policy.max_threads)
    {
        target_size = policy.max_threads;
        pool_condition.notify_all();
    }
}

///-----------------------------------------------------------------------------
///
binding_id threadpool::bind
(
    handle<job_signature>&&          h,           ///< job handle
    priority                         pri,         ///< execution priority
    prime::any                         data,        ///< optional user data passed to the job
    std::function<void(binding_id)>  on_complete  ///< optional callback fired after the job finishes
)
{
    return bind_impl(std::move(h), pri, std::move(data), std::move(on_complete), std::nullopt);
}

///-----------------------------------------------------------------------------
/// All public bind variants funnel through here.
/// Returns 0 without enqueuing if the pool has been shut down.
///
binding_id threadpool::bind_impl
(
    handle<job_signature>&&                               h,           ///< job handle
    priority                                              pri,         ///< execution priority
    prime::any                                              data,        ///< optional user data
    std::function<void(binding_id)>                       on_complete, ///< optional completion callback
    std::optional<std::chrono::steady_clock::time_point>  deadline     ///< optional hard-promotion deadline
)
{
    std::unique_lock<std::mutex> lk(pool_mutex);

    if (shutdown)
        return 0;

    binding_id id = next_job_id++;

    job new_job(id, std::move(h.cb_), pri, std::move(data), std::move(on_complete), deadline);

    priority_queues[static_cast<size_t>(pri)].emplace_back(std::move(new_job));

    unfinished_tasks.fetch_add(1, std::memory_order_relaxed);
    PRIME_TP_LOG("bind_impl() enqueued job id=" << id
                 << " pri=" << static_cast<int>(pri)
                 << " deadline=" << deadline.has_value()
                 << " unfinished_tasks=" << unfinished_tasks.load());

    consider_scale_up();
    pool_condition.notify_one();

    return id;
}

///-----------------------------------------------------------------------------
///
void threadpool::cancel
(
    binding_id jid   ///< identifier of the job to cancel
)
{
    std::unique_lock<std::mutex> lk(pool_mutex);

    for (auto& q : priority_queues)
    {
        auto it = std::find_if(q.begin(), q.end(),
            [jid](const job& j){ return j.id == jid; });

        if (it != q.end())
        {
            q.erase(it);
            unfinished_tasks.fetch_sub(1, std::memory_order_relaxed);
            idle_condition.notify_all();
            pool_condition.notify_all();
            return;
        }
    }

    for (auto& [tid, jp] : jobs_running)
    {
        if (jp->id == jid)
        {
            jp->cancel.store(true, std::memory_order_relaxed);
            return;
        }
    }
}

///-----------------------------------------------------------------------------
///
void threadpool::cancel
()
{
    std::unique_lock<std::mutex> lk(pool_mutex);

    size_t cleared = 0;

    for (auto& q : priority_queues)
    {
        cleared += q.size();
        q.clear();
    }

    if (cleared > 0)
    {
        unfinished_tasks.fetch_sub(cleared, std::memory_order_relaxed);
        idle_condition.notify_all();
    }

    for (auto& [tid, jp] : jobs_running)
        jp->cancel.store(true, std::memory_order_relaxed);

    pool_condition.notify_all();
}

///-----------------------------------------------------------------------------
/// Drains all queued (not-yet-started) jobs, then wakes all workers and waits
/// for them to observe the shutdown flag and exit.
///
void threadpool::stop
()
{
    {
        std::unique_lock<std::mutex> lk(pool_mutex);
        shutdown = true;

        size_t drained = 0;

        for (auto& q : priority_queues)
        {
            drained += q.size();
            q.clear();
        }

        if (drained > 0)
            unfinished_tasks.fetch_sub(drained, std::memory_order_relaxed);

        PRIME_TP_LOG("stop() drained " << drained << " queued jobs");

        pool_condition.notify_all();
        idle_condition.notify_all();
    }

    for (auto& t : workers)
        if (t.joinable())
            t.join();

    workers.clear();
}

///-----------------------------------------------------------------------------
///
size_t threadpool::count
()
{
    std::unique_lock<std::mutex> lk(pool_mutex);

    size_t total = jobs_running.size();

    for (const auto& q : priority_queues)
        total += q.size();

    return total;
}

///-----------------------------------------------------------------------------
///
size_t threadpool::count
(
    priority pri   ///< priority level to count
)
{
    std::unique_lock<std::mutex> lk(pool_mutex);

    size_t cnt = priority_queues[static_cast<size_t>(pri)].size();

    for (const auto& [tid, jp] : jobs_running)
        if (jp->effective_pri == pri)
            ++cnt;

    return cnt;
}

///-----------------------------------------------------------------------------
///
bool threadpool::queued
(
    binding_id jid   ///< job identifier to check
)
{
    std::unique_lock<std::mutex> lk(pool_mutex);

    for (const auto& q : priority_queues)
        if (std::any_of(q.begin(), q.end(), [jid](const job& j){ return j.id == jid; }))
            return true;

    return false;
}

///-----------------------------------------------------------------------------
///
bool threadpool::working
(
    binding_id jid   ///< job identifier to check
)
{
    std::unique_lock<std::mutex> lk(pool_mutex);

    for (const auto& [tid, jp] : jobs_running)
        if (jp->id == jid)
            return true;

    return false;
}

///-----------------------------------------------------------------------------
///
size_t threadpool::size
()
{
    std::unique_lock<std::mutex> lk(pool_mutex);
    return workers.size();
}

///-----------------------------------------------------------------------------
/// Growing the pool above initial_size_ also raises the scale-down floor so
/// that auto-scaling can never retire threads below the explicitly requested count.
/// Shrinking blocks until excess workers have self-retired under pool_mutex.
///
void threadpool::resize
(
    size_t threads   ///< desired number of worker threads
)
{
    assert(threads > 0 &&
           "resize() requires at least 1 worker thread; "
           "a 0-thread pool can never execute jobs and will deadlock on wait().");

    std::unique_lock<std::mutex> lk(pool_mutex);

    if (shutdown)
        return;

    const size_t current = workers.size();

    if (threads == current)
        return;

    if (threads > current)
    {
        target_size = threads;

        if (threads > initial_size_)
            initial_size_ = threads;

        for (size_t i = current; i < threads; ++i)
            workers.emplace_back(&threadpool::thread_entry, this);
    }
    else
    {
        target_size = threads;
        pool_condition.notify_all();

        pool_condition.wait(lk, [this, threads]
        {
            return workers.size() <= threads || shutdown;
        });
    }
}

///-----------------------------------------------------------------------------
/// Processes LOWEST through HIGH (HIGHEST is never promoted further).
/// Deadline-expired jobs are hard-promoted directly to HIGHEST.
/// Bypass-threshold jobs are promoted one level at a time, resetting their counter.
/// Scans backwards within each deque so erase-by-index does not skip elements.
///
void threadpool::apply_aging
()
{
    const bool aging_enabled = aging_.thresholds[0] || aging_.thresholds[1] ||
                               aging_.thresholds[2] || aging_.thresholds[3];

    const auto now = std::chrono::steady_clock::now();

    for (int level = static_cast<int>(priority::LOWEST);
             level  < static_cast<int>(priority::HIGHEST);
             ++level)
    {
        auto& q = priority_queues[static_cast<size_t>(level)];

        if (q.empty())
            continue;

        for (int i = static_cast<int>(q.size()) - 1; i >= 0; --i)
        {
            job& j          = q[static_cast<size_t>(i)];
            bool promote    = false;
            int  target_lvl = level + 1;

            if (j.deadline.has_value() && now >= *j.deadline)
            {
                target_lvl = static_cast<int>(priority::HIGHEST);
                promote    = true;
                PRIME_TP_LOG("job id=" << j.id << " deadline expired, hard-promoting to HIGHEST");
            }
            else if (aging_enabled)
            {
                const uint32_t threshold = aging_.thresholds[static_cast<size_t>(level)];

                if (threshold > 0 && j.bypass_count >= threshold)
                {
                    promote = true;
                    // Cascade: skip over any intermediate levels whose threshold is 0
                    // (threshold=0 means "disabled — don't hold at this level").
                    while (target_lvl < static_cast<int>(priority::HIGHEST) &&
                           aging_.thresholds[static_cast<size_t>(target_lvl)] == 0)
                    {
                        ++target_lvl;
                    }
                    PRIME_TP_LOG("job id=" << j.id << " bypass_count=" << j.bypass_count
                                 << " threshold=" << threshold
                                 << ", promoting level " << level << " → " << target_lvl);
                }
            }

            if (promote)
            {
                j.effective_pri = static_cast<priority>(target_lvl);
                j.bypass_count  = 0;
                priority_queues[static_cast<size_t>(target_lvl)].push_front(std::move(j));
                q.erase(q.begin() + i);
            }
        }
    }
}

///-----------------------------------------------------------------------------
/// Only active when scaling_.max_threads > 0 and the pool has >= 2 threads.
/// Adds one thread when queued jobs exceed scale_up_ratio * current workers.
///
void threadpool::consider_scale_up
()
{
    if (scaling_.max_threads == 0 || initial_size_ < 2)
        return;

    const size_t current = workers.size();

    if (current >= scaling_.max_threads)
        return;

    size_t queued_total = 0;

    for (const auto& q : priority_queues)
        queued_total += q.size();

    if (queued_total > scaling_.scale_up_ratio * current)
    {
        PRIME_TP_LOG("auto scale-up: queued=" << queued_total
                     << " workers=" << current << ", adding thread");
        target_size = current + 1;
        workers.emplace_back(&threadpool::thread_entry, this);
    }
}

///-----------------------------------------------------------------------------
/// Only active when scaling_.max_threads > 0 and the pool has >= 2 threads.
/// Retires one thread when queued jobs fall below scale_down_ratio * current workers,
/// but never below initial_size_ and never sooner than cooldown_seconds after the last retirement.
///
void threadpool::consider_scale_down
()
{
    if (scaling_.max_threads == 0 || initial_size_ < 2)
        return;

    const size_t current = workers.size();

    if (current <= initial_size_)
        return;

    const auto     now     = std::chrono::steady_clock::now();
    const uint32_t elapsed = static_cast<uint32_t>(
        std::chrono::duration_cast<std::chrono::seconds>(now - last_scale_down_).count());

    if (elapsed < scaling_.cooldown_seconds)
        return;

    size_t queued_total = 0;

    for (const auto& q : priority_queues)
        queued_total += q.size();

    if (queued_total < scaling_.scale_down_ratio * current)
    {
        PRIME_TP_LOG("auto scale-down: queued=" << queued_total
                     << " workers=" << current << ", retiring one thread");
        target_size      = current - 1;
        last_scale_down_ = now;
        pool_condition.notify_all();
    }
}

///-----------------------------------------------------------------------------
///
void threadpool::thread_entry
()
{
    std::thread::id my_id = std::this_thread::get_id();

    in_worker_thread = true;

    while (true)
    {
        job current_job;

        {
            std::unique_lock<std::mutex> lock(pool_mutex);

            pool_condition.wait(lock, [this]
            {
                if (shutdown) return true;
                if (target_size > 0 && workers.size() > target_size) return true;
                return std::any_of(priority_queues.begin(), priority_queues.end(),
                                   [](const auto& q){ return !q.empty(); });
            });

            if (shutdown)
                return;

            // Self-retire if excess — drain any remaining work first
            {
                const bool excess   = target_size > 0 && workers.size() > target_size;
                const bool has_work = std::any_of(priority_queues.begin(), priority_queues.end(),
                                                  [](const auto& q){ return !q.empty(); });

                if (excess && !has_work)
                {
                    auto it = std::find_if(workers.begin(), workers.end(),
                        [&](const std::thread& t){ return t.get_id() == my_id; });

                    if (it != workers.end())
                    {
                        it->detach();
                        workers.erase(it);
                    }

                    pool_condition.notify_all();
                    return;
                }
            }

            apply_aging();

            int dequeue_level = -1;

            for (int p = static_cast<int>(priority::HIGHEST);
                     p >= static_cast<int>(priority::LOWEST); --p)
            {
                if (!priority_queues[static_cast<size_t>(p)].empty())
                {
                    dequeue_level = p;
                    break;
                }
            }

            if (dequeue_level < 0)
                continue;

            // Increment bypass counters only for jobs in the lowest non-empty queue
            // below the winning level — the most-starved tier.  Aging is focused on
            // rescuing the single most-neglected priority band; higher bands that are
            // simply waiting their turn behind genuinely higher-priority work are not
            // artificially accelerated.
            {
                int lowest_occupied = -1;
                for (int p = static_cast<int>(priority::LOWEST); p < dequeue_level; ++p)
                {
                    if (!priority_queues[static_cast<size_t>(p)].empty())
                    {
                        lowest_occupied = p;
                        break;
                    }
                }
                if (lowest_occupied >= 0)
                    for (auto& j : priority_queues[static_cast<size_t>(lowest_occupied)])
                        ++j.bypass_count;
            }

            auto& winning_queue = priority_queues[static_cast<size_t>(dequeue_level)];
            current_job = std::move(winning_queue.front());
            winning_queue.pop_front();

            PRIME_TP_LOG("dequeued job id=" << current_job.id
                         << " requested_pri=" << static_cast<int>(current_job.requested_pri)
                         << " effective_pri=" << static_cast<int>(current_job.effective_pri)
                         << " bypass_count=" << current_job.bypass_count);

            if (!current_job.callback)
                continue;

            jobs_running.emplace(my_id, &current_job);
        }

        // ── Execute job ──────────────────────────────────────────────────────

        const binding_id                      completed_id   = current_job.id;
        std::function<void(binding_id)>        on_complete_cb = std::move(current_job.on_complete);

        // RAII guard fires cleanup on all exit paths including exceptions.
        // on_complete is captured by value above so it survives the job being destroyed.
        struct cleanup_guard
        {
            threadpool&     tp;
            std::thread::id id;
            bool            armed = true;

            ~cleanup_guard ()
            {
                if (!armed) return;
                std::unique_lock<std::mutex> lk(tp.pool_mutex);
                tp.jobs_running.erase(id);
                tp.unfinished_tasks.fetch_sub(1, std::memory_order_relaxed);
                PRIME_TP_LOG("job finished (exception), unfinished_tasks=" << tp.unfinished_tasks.load());
                tp.idle_condition.notify_all();
                tp.pool_condition.notify_all();
            }
        } guard{*this, my_id};

        PRIME_TP_LOG("executing job id=" << current_job.id);
        current_job.callback(current_job.cancel, current_job.user_data);

        // on_complete runs on the worker thread, outside the lock, before the job
        // counts as finished: wait() returns only after it has run. It must be
        // short and must not call wait().
        if (on_complete_cb)
            on_complete_cb(completed_id);

        // Normal completion — disarm the guard and do cleanup manually so that
        // consider_scale_down runs with the lock held once
        guard.armed = false;

        bool stopping = false;

        {
            std::unique_lock<std::mutex> lock(pool_mutex);
            jobs_running.erase(my_id);
            unfinished_tasks.fetch_sub(1, std::memory_order_relaxed);
            PRIME_TP_LOG("job finished, unfinished_tasks=" << unfinished_tasks.load());
            consider_scale_down();
            idle_condition.notify_all();
            pool_condition.notify_all();
            stopping = shutdown;    // read under the lock stop() writes it under
        }

        if (stopping)
            return;
    }
}
