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

///-----------------------------------------------------------------------------
///
inline bool threadpool::is_idle
()
const
{
    return unfinished_tasks.load(std::memory_order_acquire) == 0;
}

///-----------------------------------------------------------------------------
///
inline bool threadpool::idle_or_shutdown
()
const
{
    return unfinished_tasks.load(std::memory_order_relaxed) == 0 || shutdown;
}

///-----------------------------------------------------------------------------
/// Blocks indefinitely until the pool is idle or has been shut down.
/// Returns REENTRANT immediately if called from inside a worker thread.
///
inline threadpool::wait_result threadpool::wait
()
{
    if (in_worker_thread) return wait_result::REENTRANT;
    std::unique_lock<std::mutex> lk(pool_mutex);
    PRIME_TP_LOG("wait() entered, unfinished_tasks=" << unfinished_tasks.load());
    idle_condition.wait(lk, [this]{ return idle_or_shutdown(); });
    PRIME_TP_LOG("wait() exited");
    return wait_result::IDLE;
}

///-----------------------------------------------------------------------------
/// Blocks until the pool is idle or rel_time has elapsed.
/// Returns REENTRANT immediately if called from inside a worker thread.
///
template <class Rep, class Period>
threadpool::wait_result threadpool::wait_for
(
    const std::chrono::duration<Rep, Period>& rel_time   ///< maximum duration to wait before returning TIMEOUT
)
{
    if (in_worker_thread) return wait_result::REENTRANT;
    std::unique_lock<std::mutex> lk(pool_mutex);
    bool idle = idle_condition.wait_for(lk, rel_time, [this]{ return idle_or_shutdown(); });
    return idle ? wait_result::IDLE : wait_result::TIMEOUT;
}

///-----------------------------------------------------------------------------
/// Blocks until the pool is idle or abs_time has been reached.
/// Returns REENTRANT immediately if called from inside a worker thread.
///
template <class Clock, class Duration>
threadpool::wait_result threadpool::wait_until
(
    const std::chrono::time_point<Clock, Duration>& abs_time   ///< absolute time after which TIMEOUT is returned
)
{
    if (in_worker_thread) return wait_result::REENTRANT;
    std::unique_lock<std::mutex> lk(pool_mutex);
    bool idle = idle_condition.wait_until(lk, abs_time, [this]{ return idle_or_shutdown(); });
    return idle ? wait_result::IDLE : wait_result::TIMEOUT;
}

///-----------------------------------------------------------------------------
/// Converts the relative time_limit to a steady_clock deadline and calls bind_impl.
///
template <class Rep, class Period>
binding_id threadpool::bind_for
(
    handle<job_signature>&&             h,           ///< job handle
    std::chrono::duration<Rep, Period>   time_limit,  ///< maximum time to wait before hard-promotion to HIGHEST
    priority                             pri,         ///< execution priority
    prime::any                             data,        ///< optional user data passed to the job
    std::function<void(binding_id)>      on_complete  ///< optional callback fired after the job finishes
)
{
    auto dl = std::chrono::steady_clock::now() +
              std::chrono::duration_cast<std::chrono::steady_clock::duration>(time_limit);
    return bind_impl(std::move(h), pri, std::move(data), std::move(on_complete), dl);
}

///-----------------------------------------------------------------------------
/// Converts the caller's clock deadline to steady_clock and calls bind_impl.
/// The conversion is performed at call time to avoid clock-skew during queuing.
///
template <class Clock, class Duration>
binding_id threadpool::bind_until
(
    handle<job_signature>&&                   h,          ///< job handle
    std::chrono::time_point<Clock, Duration>   deadline,   ///< absolute time after which the job is hard-promoted to HIGHEST
    priority                                   pri,        ///< execution priority
    prime::any                                   data,       ///< optional user data passed to the job
    std::function<void(binding_id)>             on_complete ///< optional callback fired after the job finishes
)
{
    auto now_steady = std::chrono::steady_clock::now();
    auto now_other  = Clock::now();
    auto offset     = std::chrono::duration_cast<std::chrono::steady_clock::duration>(deadline - now_other);
    auto dl_steady  = now_steady + offset;
    return bind_impl(std::move(h), pri, std::move(data), std::move(on_complete), dl_steady);
}
