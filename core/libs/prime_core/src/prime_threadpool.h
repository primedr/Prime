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

#pragma once

#include "prime_handle.h"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <iostream>
#include <list>
#include <map>
#include <mutex>
#include <optional>
#include <thread>

namespace prime
{

/// @brief Optional debug logging for threadpool internals.
///        Define PRIME_TP_DEBUG before including this header to enable.
#ifdef PRIME_TP_DEBUG
  #define PRIME_TP_LOG(msg) \
      do { std::cerr << "[tp:" << std::this_thread::get_id() << "] " << msg << "\n"; } while(0)
#else
  #define PRIME_TP_LOG(msg) do {} while(0)
#endif

using job_signature = void(const std::atomic<bool>& cancel, const prime::any& user_data);  ///< job callback signature
using job_callback  = std::function<job_signature>;                                      ///< job callback function type

///-----------------------------------------------------------------------------
/// @brief   Manages a pool of threads for asynchronous job execution.
///
/// Jobs are placed in a priority queue and dispatched to the next available
/// worker. Three optional features may be enabled after construction:
/// priority aging via set_aging(), auto-scaling via set_scaling(), and per-job
/// deadlines via bind_for() or bind_until().
///
class threadpool
{
    // @brief Not allowed to copy this object.
    threadpool ( const threadpool& ) = delete;
    // @brief Not allowed to copy this object.
    threadpool& operator= ( const threadpool& ) = delete;

    public:
    //-------------------------------------------------------------------------

    /// @brief Available job priorities — higher value means executed sooner
    enum class priority : uint8_t
    {
        LOWEST  = 0,
        LOW     = 1,
        NORMAL  = 2,
        HIGH    = 3,
        HIGHEST = 4
    };

    /// @brief Return value from wait(), wait_for(), and wait_until()
    enum class wait_result
    {
        IDLE,       ///< all jobs completed
        TIMEOUT,    ///< deadline elapsed before the pool became idle
        REENTRANT   ///< called from inside a worker thread — not allowed
    };

    ///-----------------------------------------------------------------------------
    /// @brief   Controls starvation prevention via bypass-count promotion.
    ///
    /// Each time a queued job is passed over in favour of a higher-priority job its
    /// bypass counter increments. When the counter reaches the threshold for its
    /// current level the job is promoted one level and the counter resets. This
    /// continues until the job reaches HIGHEST where it can no longer be starved.
    /// Set a threshold to 0 to disable promotion from that level.
    /// Default construction disables aging entirely.
    ///
    struct aging_policy
    {
        uint32_t thresholds[4] = {0, 0, 0, 0};  ///< bypass counts required to promote from each level [LOWEST, LOW, NORMAL, HIGH]

        /// @brief Default constructor — all aging disabled
        aging_policy () = default;

        /// @brief Constructs a policy with explicit thresholds for each level.
        ///        Pass 0 for any level to disable promotion from that level.
        aging_policy
        (
            uint32_t lowest_to_low,     ///< bypasses before LOWEST  → LOW
            uint32_t low_to_normal,     ///< bypasses before LOW     → NORMAL
            uint32_t normal_to_high,    ///< bypasses before NORMAL  → HIGH
            uint32_t high_to_highest    ///< bypasses before HIGH    → HIGHEST
        )
        {
            thresholds[0] = lowest_to_low;
            thresholds[1] = low_to_normal;
            thresholds[2] = normal_to_high;
            thresholds[3] = high_to_highest;
        }

        /// @brief Returns a policy with all aging disabled
        static aging_policy disabled () { return {}; }

        /// @brief Returns a policy with sensible defaults — patient at low levels, increasingly aggressive higher up
        static aging_policy standard ()
        {
            return { 100, 50, 20, 10 };
        }
    };

    ///-----------------------------------------------------------------------------
    /// @brief   Controls automatic thread-count scaling in response to workload.
    ///
    /// Auto-scaling is only active when the pool was constructed with >= 2 threads.
    /// Pools of 0 or 1 thread are assumed to be deliberately serialised or used as
    /// deferred-execution queues and are never auto-scaled.
    /// Default construction disables auto-scaling entirely.
    ///
    /// When constructed via standard(), max_threads is derived automatically from
    /// the pool's initial thread count when set_scaling() is called — the caller
    /// does not need to supply it.
    ///
    struct scaling_policy
    {
        size_t   max_threads      = 0;              ///< maximum threads the pool may grow to; 0 = disabled
        size_t   scale_up_ratio   = 4;              ///< add a thread when queued jobs > (ratio * current workers)
        size_t   scale_down_ratio = 1;              ///< consider removing a thread when queued jobs < (ratio * current workers)
        uint32_t cooldown_seconds = 10;             ///< minimum seconds between successive scale-down events

        /// @brief Default constructor — max_threads is 0, which disables scaling.
        ///        Ratios retain their default values but have no effect until max_threads > 0.
        scaling_policy () = default;

        /// @brief Constructs a policy with explicit values for all fields.
        scaling_policy
        (
            size_t   max_threads_,       ///< maximum threads the pool may grow to
            size_t   scale_up_ratio_,    ///< add a thread when queued jobs > (ratio * current workers)
            size_t   scale_down_ratio_,  ///< retire a thread when queued jobs < (ratio * current workers)
            uint32_t cooldown_seconds_   ///< minimum seconds between successive scale-down events
        )
        : max_threads     (max_threads_)
        , scale_up_ratio  (scale_up_ratio_)
        , scale_down_ratio(scale_down_ratio_)
        , cooldown_seconds(cooldown_seconds_)
        {}

        /// @brief Returns a policy with all auto-scaling disabled
        static scaling_policy disabled () { return scaling_policy(0, 0, 0, 0); }

        /// @brief Returns a policy with sensible defaults.
        ///        max_threads is set automatically to 4× the pool's initial thread
        ///        count when the policy is passed to set_scaling().
        static scaling_policy standard ()
        {
            scaling_policy p;
            p.scale_up_ratio   = 4;
            p.scale_down_ratio = 1;
            p.cooldown_seconds = 10;
            // max_threads intentionally left 0 — set_scaling() resolves it
            // from the pool's initial_size_.
            return p;
        }
    };

    //-------------------------------------------------------------------------

    /// @brief Constructs a pool with a fixed number of worker threads
    explicit threadpool ( size_t threads = 1 );

    /// @brief Destructor — waits for all jobs to finish then shuts down
    ~threadpool ();

    /// @brief Returns true if no jobs are queued or currently running
    inline bool is_idle () const;

    /// @brief Enables or replaces the starvation-prevention aging policy
    void set_aging ( aging_policy policy );

    /// @brief Enables or replaces the auto-scaling policy
    void set_scaling ( scaling_policy policy );

    //-------------------------------------------------------------------------
    // Bind variants
    //-------------------------------------------------------------------------

    /// @brief Enqueues a job with no deadline
    binding_id bind ( handle<job_signature>&& h, priority pri = priority::NORMAL, prime::any data = {}, std::function<void(binding_id)> on_complete = nullptr );

    /// @brief Enqueues a job with a relative deadline
    template <class Rep, class Period>
    binding_id bind_for ( handle<job_signature>&& h, std::chrono::duration<Rep, Period> time_limit, priority pri = priority::NORMAL, prime::any data = {}, std::function<void(binding_id)> on_complete = nullptr );

    /// @brief Enqueues a job with an absolute deadline
    template <class Clock, class Duration>
    binding_id bind_until ( handle<job_signature>&& h, std::chrono::time_point<Clock, Duration> deadline, priority pri = priority::NORMAL, prime::any data = {}, std::function<void(binding_id)> on_complete = nullptr );

    //-------------------------------------------------------------------------

    /// @brief Cancels a specific queued or running job
    void cancel ( binding_id jid );
    /// @brief Cancels all queued and running jobs
    void cancel ();
    /// @brief Stops the pool — shuts down and joins all threads; callable multiple times
    void stop ();

    /// @brief Blocks until all queued jobs have executed and all running jobs have completed
    inline wait_result wait ();

    /// @brief Blocks until all jobs are complete or the specified relative timeout expires
    template <class Rep, class Period>
    wait_result wait_for ( const std::chrono::duration<Rep, Period>& rel_time );

    /// @brief Blocks until all jobs are complete or the specified absolute time is reached
    template <class Clock, class Duration>
    wait_result wait_until ( const std::chrono::time_point<Clock, Duration>& abs_time );

    /// @brief Returns total number of jobs currently queued or executing
    size_t count ();
    /// @brief Returns number of jobs at the given effective priority, queued or executing
    size_t count ( priority pri );

    /// @brief Returns true if the given job is still in the queue and has not yet started
    bool queued ( binding_id jid );
    /// @brief Returns true if the given job is currently being executed by a worker
    bool working ( binding_id jid );

    /// @brief Returns the current number of worker threads
    size_t size ();
    /// @brief Resizes the pool to the given number of worker threads
    void resize ( size_t threads );

    private:
    //-------------------------------------------------------------------------

    static constexpr int NUM_PRIORITIES = static_cast<int>(priority::HIGHEST) + 1;  ///< total number of priority levels

    struct job
    {
        job () = default;

        job
        (
            binding_id                                                jid,
            job_callback                                              cb,
            priority                                                  p,
            prime::any                                                  data,
            std::function<void(binding_id)>                           on_done,
            std::optional<std::chrono::steady_clock::time_point>      dl
        )
        : id(jid), callback(std::move(cb)),
          requested_pri(p), effective_pri(p),
          user_data(std::move(data)),
          on_complete(std::move(on_done)),
          deadline(dl),
          enqueue_time(std::chrono::steady_clock::now())
        {}

        job ( job&& o ) noexcept
        : id(o.id),
          callback(std::move(o.callback)),
          requested_pri(o.requested_pri),
          effective_pri(o.effective_pri),
          user_data(std::move(o.user_data)),
          cancel(o.cancel.load(std::memory_order_relaxed)),
          bypass_count(o.bypass_count),
          on_complete(std::move(o.on_complete)),
          deadline(o.deadline),
          enqueue_time(o.enqueue_time)
        { o.id = 0; }

        job& operator= ( job&& o ) noexcept
        {
            if (this != &o)
            {
                id            = o.id;
                callback      = std::move(o.callback);
                requested_pri = o.requested_pri;
                effective_pri = o.effective_pri;
                user_data     = std::move(o.user_data);
                cancel.store(o.cancel.load(std::memory_order_relaxed), std::memory_order_relaxed);
                bypass_count  = o.bypass_count;
                on_complete   = std::move(o.on_complete);
                deadline      = o.deadline;
                enqueue_time  = o.enqueue_time;
                o.id          = 0;
            }
            return *this;
        }

        job ( const job& )            = delete;
        job& operator= ( const job& ) = delete;

        binding_id                              id            = 0;                 ///< unique job identifier
        job_callback                            callback;                          ///< job function to execute
        priority                                requested_pri = priority::NORMAL;  ///< original priority as bound
        priority                                effective_pri = priority::NORMAL;  ///< current queue level — may be promoted
        prime::any                                user_data;                         ///< caller-supplied data forwarded to the job
        std::atomic<bool>                       cancel        {false};             ///< set true to request cancellation
        uint32_t                                bypass_count  = 0;                 ///< times bypassed; drives aging promotion
        std::function<void(binding_id)>         on_complete;                       ///< fired after job finishes, outside the lock
        std::optional<std::chrono::steady_clock::time_point> deadline;             ///< hard-promotion deadline; nullopt = none
        std::chrono::steady_clock::time_point   enqueue_time;                      ///< time the job was queued
    };

    //-------------------------------------------------------------------------

    /// @brief Worker thread entry point
    void thread_entry ();

    /// @brief Returns true when callers of wait() should unblock — must be called with pool_mutex held
    inline bool idle_or_shutdown () const;

    /// @brief Internal implementation — all public bind variants funnel here
    binding_id bind_impl ( handle<job_signature>&& h, priority pri, prime::any data, std::function<void(binding_id)> on_complete, std::optional<std::chrono::steady_clock::time_point> deadline );

    /// @brief Promotes starved and deadline-expired jobs before each dequeue — must be called with pool_mutex held
    void apply_aging ();

    /// @brief Spawns an additional worker if the queue is overloaded — must be called with pool_mutex held
    void consider_scale_up ();

    /// @brief Retires a worker if the queue is light and the cooldown has elapsed — must be called with pool_mutex held
    void consider_scale_down ();

    //-------------------------------------------------------------------------

    size_t  next_job_id    {1};       ///< monotonically increasing job ID counter
    bool    shutdown       {false};   ///< true once stop() has been called
    size_t  initial_size_  {0};       ///< constructed thread count — floor for auto scale-down
    size_t  target_size    {0};       ///< desired worker count; workers > target_size self-retire

    aging_policy   aging_;    ///< active starvation-prevention policy
    scaling_policy scaling_;  ///< active auto-scaling policy

    std::chrono::steady_clock::time_point   last_scale_down_ {};  ///< timestamp of the last scale-down event

    std::mutex              pool_mutex;      ///< protects all mutable pool state
    std::condition_variable pool_condition;  ///< wakes workers when new work arrives or pool state changes
    std::condition_variable idle_condition;  ///< wakes callers blocked in wait() when the pool becomes idle

    std::array<std::deque<job>, NUM_PRIORITIES>  priority_queues;   ///< one deque per priority level; index 0 = LOWEST
    std::map<std::thread::id, job*>              jobs_running;       ///< currently executing jobs — thread id to job pointer
    std::atomic<size_t>                          unfinished_tasks    {0};  ///< queued + running job count
    std::list<std::thread>                       workers;            ///< all active worker threads

    static thread_local bool in_worker_thread;  ///< true on any thread owned by this pool — guards against reentrant wait()
};

///-----------------------------------------------------------------------------
/// @brief Helper — binds a class method to a job handle
///
template <typename Method, typename Obj,
          std::enable_if_t<std::is_invocable_v<Method, Obj&, const std::atomic<bool>&, const prime::any&>, int> = 0>
inline handle<job_signature> make_handle
(
    Method&& fn,   ///< member function pointer or callable
    Obj&     obj   ///< receiver object; captured by reference
)
{
    auto cb = [&obj, fn = std::forward<Method>(fn)]
              (const std::atomic<bool>& cancel, const prime::any& user_data) mutable
    { std::invoke(fn, obj, cancel, user_data); };
    return handle<job_signature>(std::move(cb), prime::any{static_cast<const void*>(&obj)});
}

///-----------------------------------------------------------------------------
/// @brief Helper — binds a free function or static method to a job handle
///
inline handle<job_signature> make_handle
(
    job_signature* fn   ///< free function or static method matching job_signature
)
{
    auto cb = [fn](const std::atomic<bool>& cancel, const prime::any& user_data)
    { std::invoke(fn, cancel, user_data); };
    return handle<job_signature>(std::move(cb), nullptr);
}

///-----------------------------------------------------------------------------
/// @brief Helper — binds any callable (lambda, functor, etc.) to a job handle
///
template <typename Callable,
          std::enable_if_t<std::is_invocable_v<Callable, const std::atomic<bool>&, const prime::any&>, int> = 0>
inline handle<job_signature> make_handle
(
    Callable&& callable   ///< callable object matching job_signature
)
{
    auto wrapper = [callable = std::forward<Callable>(callable)]
                   (const std::atomic<bool>& cancel, const prime::any& data) mutable
    { std::invoke(callable, cancel, data); };
    return handle<job_signature>{std::move(wrapper), nullptr};
}

#include "prime_threadpool.hpp"

} // namespace prime
