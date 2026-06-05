# Prime Threadpool User Guide

## Introduction

The Prime Threadpool is a lightweight, thread-safe job execution framework in C++ designed for dispatching work across a fixed or dynamically scaled pool of worker threads. It supports priority-based scheduling, starvation prevention via aging, per-job deadlines, cancellation, completion callbacks, and optional auto-scaling. The core interface is the `prime::threadpool` class, which acts as the frontend for submitting jobs, waiting for completion, and managing pool behaviour.

This guide covers the system's design, usage, and examples. It assumes familiarity with C++17 features like lambdas, smart pointers, and templates.

**Key include:**

```cpp
#include "prime_threadpool.h"  // The only include required
using namespace prime;
```

---

## Design Overview

The Prime Threadpool is a C++-based worker pool designed for priority-ordered asynchronous job execution. Jobs are submitted with a priority level and dispatched to the next available worker thread. Optional features — starvation prevention via aging, per-job deadlines, completion callbacks, and auto-scaling — can be layered on top without changing the basic submission API.

The pool is built to handle concurrent workloads while ensuring thread safety and predictable priority ordering. It uses modern C++ features (C++17+) such as `std::atomic`, `std::condition_variable`, `std::chrono`, and move semantics throughout.

**Key design principles:**

- **Priority ordering** — Five priority levels with separate deques ensure higher-priority work always runs first.
- **Starvation prevention** — An aging policy promotes long-waiting jobs through the priority levels so that low-priority work cannot be indefinitely deferred.
- **Thread safety** — A single pool mutex and condition variables protect all shared state; workers coordinate without contention in the common case.
- **Flexibility** — Per-job user data, completion callbacks, and deadlines are all optional and composable.
- **Performance** — Auto-scaling grows and shrinks the worker count in response to queue depth, with configurable thresholds and a cooldown to prevent thrashing.

---

## Core Concepts

- **Jobs** — The unit of work. A job is any callable matching `void(const std::atomic<bool>& cancel, const prime::any& user_data)`, wrapped in a `handle` via `make_handle`. The `cancel` flag is set by the pool if the job is cancelled while running; well-behaved jobs check it periodically.
- **Priority** — Five levels: `LOWEST`, `LOW`, `NORMAL` (default), `HIGH`, `HIGHEST`. Higher-priority jobs always run before lower-priority ones. Within a level, jobs are dispatched FIFO.
- **Binding ID** — Every submitted job is assigned a unique `binding_id`. Use it to cancel a specific job, query its status, or receive its completion callback.
- **Aging** — An optional starvation-prevention policy. Each time a lower-priority job is passed over in favour of a higher-priority one, its bypass counter increments. When the counter reaches its level's threshold the job is promoted one level and the counter resets. This continues until the job reaches `HIGHEST`, where it cannot be starved further.
- **Deadlines** — A job submitted via `bind_for` or `bind_until` carries a hard deadline. When that deadline expires the job is immediately promoted to `HIGHEST`, regardless of the aging policy.
- **User data** — An optional `prime::any` value attached to a job at submission time and forwarded to the callback as `user_data`. Useful for passing context without captures.
- **Completion callbacks** — An optional `std::function<void(binding_id)>` called on the worker thread after the job finishes, outside the pool lock. Must be short and must not call `wait()`.
- **Auto-scaling** — An optional policy that adds worker threads when the queue is deep and retires them when it is light, subject to a floor of the constructed thread count and a cooldown between scale-down events.

---

## Key Components

### Threadpool (`prime_threadpool.h/cpp`)

The central class. Manages workers, priority queues, aging, scaling, and all job lifecycle state.

### threadpool::aging_policy (`prime_threadpool.h`)

Controls starvation prevention. Holds a threshold per level (`LOWEST` through `HIGH`). Set a threshold to 0 to disable promotion from that level — jobs at that level pass through immediately to the next enabled level when promoted. Default construction disables aging entirely. `threadpool::aging_policy::standard()` provides sensible defaults. Custom policies can be constructed inline by passing the four thresholds directly: `aging_policy(lowest_to_low, low_to_normal, normal_to_high, high_to_highest)`.

### threadpool::scaling_policy (`prime_threadpool.h`)

Controls auto-scaling. Holds `max_threads`, `scale_up_ratio`, `scale_down_ratio`, and `cooldown_seconds`. Default construction disables scaling. `threadpool::scaling_policy::standard()` provides sensible defaults — `max_threads` is resolved automatically from the pool's initial thread count when `set_scaling()` is called. Scaling requires a pool of at least 2 threads.

### handle / make_handle (`prime_threadpool.h`, `prime_handle.h`)

`make_handle` wraps any callable into a `handle<job_signature>` ready for submission. Three overloads are provided: free functions, class methods, and generic lambdas or functors.

### prime::any (`prime_any.h`)

An RTTI-independent type-erased value container used for job user data. A drop-in replacement for `std::any` that is stable across shared library boundaries.

---

## Getting Started

Construct a pool with the desired number of worker threads:

```cpp
threadpool pool(4);   // 4 worker threads, running immediately
```

The pool begins dispatching work as soon as it is constructed. The default constructor creates a single-threaded pool:

```cpp
threadpool pool;      // equivalent to threadpool(1)
```

A single-threaded pool serialises all jobs in priority order — useful as a deferred-execution queue with ordering guarantees.

Constructing with 0 threads is a programming error and asserts in debug builds. A pool with no workers can never execute jobs and will deadlock on `wait()`.

---

## Submitting Jobs

### Lambda

```cpp
auto id = pool.bind(make_handle([](const std::atomic<bool>& cancel, const prime::any&) {
    std::cout << "Hello from the pool\n";
}));
```

### Free function or static method

```cpp
void my_job(const std::atomic<bool>& cancel, const prime::any& data) {
    // ...
}

auto id = pool.bind(make_handle(my_job));
```

### Class method

```cpp
struct Worker {
    void run(const std::atomic<bool>& cancel, const prime::any& data) { /* ... */ }
};

Worker w;
auto id = pool.bind(make_handle(&Worker::run, w));
```

The object is captured by reference. It must outlive the job's execution.

### With priority

```cpp
auto id = pool.bind(make_handle(...), threadpool::priority::HIGH);
auto id = pool.bind(make_handle(...), threadpool::priority::LOWEST);
```

`NORMAL` is the default when no priority is specified.

### With user data

Attach any copyable or movable value to a job using `prime::any`. It is forwarded to the callback unchanged:

```cpp
auto id = pool.bind(
    make_handle([](const std::atomic<bool>&, const prime::any& data) {
        int n = prime::any_cast<int>(data);
        std::cout << "processing item " << n << "\n";
    }),
    threadpool::priority::NORMAL,
    42   // stored as prime::any
);
```

### With a completion callback

The completion callback fires on the worker thread after the job finishes, outside the pool lock. It receives the `binding_id` of the completed job:

```cpp
auto id = pool.bind(
    make_handle([](const std::atomic<bool>&, const prime::any&) {
        do_work();
    }),
    threadpool::priority::NORMAL,
    {},   // no user data
    [](binding_id completed) {
        std::cout << "job " << completed << " done\n";
    }
);
```

The completion callback must be short and must not call `wait()` on the pool.

---

## Deadlines

A job submitted with a deadline is hard-promoted to `HIGHEST` if it is still queued when that deadline expires. This guarantees that time-sensitive work eventually runs regardless of queue pressure, even when the aging policy would not have reached it in time.

### Relative deadline

```cpp
// Must start within 500 ms of submission
auto id = pool.bind_for(
    make_handle(...),
    std::chrono::milliseconds(500),
    threadpool::priority::LOW
);
```

### Absolute deadline

```cpp
auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
auto id = pool.bind_until(make_handle(...), deadline, threadpool::priority::LOW);
```

Both variants accept the same optional `data` and `on_complete` arguments as `bind()`.

---

## Cancellation

### Cancel a specific job

```cpp
pool.cancel(id);
```

If the job is still queued it is removed immediately and its `binding_id` is retired. If it is already running, the job's `cancel` flag is set to `true` — the job itself must check this flag and exit early:

```cpp
pool.bind(make_handle([](const std::atomic<bool>& cancel, const prime::any&) {
    for (int i = 0; i < 1'000'000; ++i) {
        if (cancel.load()) return;   // exit early if cancelled
        do_unit_of_work(i);
    }
}));
```

### Cancel all jobs

```cpp
pool.cancel();   // removes all queued jobs and signals all running jobs to cancel
```

---

## Waiting for Completion

### Block until idle

```cpp
auto result = pool.wait();
```

Blocks until all queued and running jobs have finished. Returns `wait_result::IDLE` when the pool is empty, or `wait_result::REENTRANT` if called from inside a worker thread (which would deadlock — the call returns immediately instead).

### Block with timeout

```cpp
// Relative timeout
auto result = pool.wait_for(std::chrono::seconds(5));

// Absolute deadline
auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
auto result   = pool.wait_until(deadline);
```

Both return one of three values:

| Result | Meaning |
|---|---|
| `wait_result::IDLE` | All jobs completed before the deadline |
| `wait_result::TIMEOUT` | Deadline elapsed with jobs still pending |
| `wait_result::REENTRANT` | Called from inside a worker thread — returned immediately |

### Check without blocking

```cpp
if (pool.is_idle()) {
    // no jobs queued or running
}
```

---

## Querying Job and Pool State

```cpp
pool.count();                                  // total queued + running jobs
pool.count(threadpool::priority::HIGH);        // jobs at effective priority HIGH

pool.queued(id);    // true if the job is in the queue and has not yet started
pool.working(id);   // true if the job is currently executing on a worker thread

pool.size();        // current number of worker threads
```

---

## Aging — Starvation Prevention

Without aging, a continuous stream of `HIGHEST` jobs can prevent `LOWEST` jobs from ever running. The aging policy prevents this by tracking how many times each job has been bypassed and promoting it one priority level at a time until it reaches `HIGHEST`.

### Enabling aging

```cpp
pool.set_aging(threadpool::aging_policy::standard());
```

`standard()` uses patient thresholds at low levels and increasingly aggressive ones higher up: 100 bypasses to leave `LOWEST`, 50 to leave `LOW`, 20 to leave `NORMAL`, 10 to leave `HIGH`.

### Custom policy

Pass the four thresholds directly to the constructor — one per level in ascending order:

```cpp
pool.set_aging(threadpool::aging_policy(50, 20, 10, 5));
// LOWEST→LOW after 50, LOW→NORMAL after 20, NORMAL→HIGH after 10, HIGH→HIGHEST after 5
```

### Threshold of 0 — pass-through

Setting a threshold to 0 disables the hold at that level. A job promoted to a level with threshold 0 cascades immediately upward to the next level with a non-zero threshold (or `HIGHEST`). This lets you configure sparse policies — for example, protecting only `LOWEST` jobs will promote a starved `LOWEST` job directly to `HIGHEST` after 50 bypasses:

```cpp
pool.set_aging(threadpool::aging_policy(50, 0, 0, 0));
// LOWEST → HIGHEST after 50 bypasses (cascades through disabled intermediate levels)
```

### Disabling aging

```cpp
pool.set_aging(threadpool::aging_policy::disabled());   // turns off all aging
```

`set_aging()` is safe to call on a live pool. It takes effect from the next dequeue cycle.

---

## Auto-scaling

Auto-scaling grows the worker count when the queue is deep and retires workers when it is light. It is disabled by default and requires a pool constructed with at least 2 threads.

### Enabling auto-scaling

```cpp
threadpool pool(4);
pool.set_scaling(threadpool::scaling_policy::standard());
```

`standard()` takes no arguments — `max_threads` is derived automatically from the pool's initial thread count when `set_scaling()` is called. For a pool of 4 threads this resolves to a ceiling of 16 (4 × 4).

### Custom policy

Pass all four values directly to the constructor:

```cpp
// max=16, scale_up_ratio=4, scale_down_ratio=1, cooldown=10s
pool.set_scaling(threadpool::scaling_policy(16, 4, 1, 10));
```

The pool never scales below its constructed thread count regardless of `scale_down_ratio`. `set_scaling()` is safe to call on a live pool. If the new `max_threads` ceiling is below the current worker count, scale-down begins immediately.

### Disabling auto-scaling

```cpp
pool.set_scaling(threadpool::scaling_policy::disabled());
```

### Resizing manually

```cpp
pool.resize(8);   // set worker count directly, bypassing scaling policy
```

Growing via `resize()` also raises the auto-scaling floor — the pool will never subsequently scale below the new size, even if the scaling policy would otherwise permit it. Shrinking blocks until the excess workers have self-retired.

Passing 0 to `resize()` is a programming error and asserts in debug builds, for the same reason as `threadpool(0)` — a pool with no workers will deadlock on `wait()`.

---

## Stopping the Pool

```cpp
pool.stop();
```

Drains all queued jobs (without executing them), signals running jobs to cancel, waits for all workers to finish, and joins all threads. Safe to call multiple times. The destructor calls `wait()` then `stop()` automatically, so explicit `stop()` is only needed when you want to shut down before the pool goes out of scope.

---

## Thread Safety Reference

The pool is designed for concurrent use from multiple threads:

- `bind()`, `bind_for()`, `bind_until()`, `cancel()`, `count()`, `queued()`, `working()`, and `wait()` are all safe to call concurrently from multiple threads.
- `set_aging()` and `set_scaling()` are safe to call on a live pool at any time.
- **Do not call `wait()` from inside a job callback** — the call detects this and returns `wait_result::REENTRANT` immediately rather than deadlocking, but it will not block as intended.
- Objects captured by reference in a job's lambda or passed via `make_handle(&Method, obj)` must outlive the job's execution. The pool has no way to enforce this — it is the caller's responsibility.
- Completion callbacks run on a worker thread, outside the pool lock. They must be short and must not call `wait()`.

---

## Error Handling in Jobs

The pool uses a RAII `cleanup_guard` to ensure that `unfinished_tasks` is decremented and waiters are notified on all exit paths, including exceptions. Pool accounting is therefore always consistent even if a job throws.

However, there is no `try/catch` around the job callback invocation. An uncaught exception propagates off the worker thread's stack and calls `std::terminate`, taking down the process. Jobs that may throw must handle their own exceptions:

```cpp
pool.bind(make_handle([](const std::atomic<bool>&, const prime::any&) {
    try {
        do_risky_work();
    } catch (const std::exception& e) {
        log_error(e.what());   // handle locally — do not let it propagate
    }
}));
```

This is intentional: silently swallowing exceptions would make failures invisible. The pool keeps its accounting intact; the job is responsible for its own error handling.

---

## Summary — Typical Workflow

1. Construct a `threadpool` with the desired number of workers
2. Optionally call `set_aging()` to protect low-priority jobs from starvation
3. Optionally call `set_scaling()` to allow the pool to grow and shrink with workload
4. Submit jobs with `bind()`, optionally specifying priority, user data, and a completion callback
5. Use `bind_for()` or `bind_until()` for jobs that must not wait indefinitely
6. Use `cancel(id)` to remove a specific job or `cancel()` to flush all pending work
7. Call `wait()` or `wait_for()` to synchronise with completion
8. The pool destructor handles shutdown automatically; call `stop()` explicitly only if early teardown is needed

The pool is deliberately simple at the surface yet fully featured underneath — suitable for background processing, parallel asset loading, task graphs, deferred execution queues, and any scenario where work needs to be prioritised and executed off the calling thread.

For deeper insight see the example files:
- `prime_threadpool_test.cpp` — comprehensive unit tests covering all features and edge cases