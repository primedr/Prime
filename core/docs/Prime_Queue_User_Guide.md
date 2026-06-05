# Prime Queue User Guide

## Introduction

`prime::queue<Type>` is a thread-safe, blocking FIFO queue with shutdown support. It wraps `std::queue` with a mutex and condition variable to provide safe concurrent access from multiple producer and consumer threads. Consumers can block until an item becomes available or until the queue is shut down, making it well suited for producer-consumer pipelines, work queues, and inter-thread message passing.

This guide covers the design, usage, and examples. It assumes familiarity with C++17 features like templates, mutexes, and condition variables.

**Key include:**

```cpp
#include "prime_queue.h"  // The only include required
using namespace prime;
```

---

## Design Overview

`prime::queue<Type>` is a single-mutex, condition-variable-based blocking queue. All operations acquire an internal `std::mutex` for their duration. A `std::condition_variable` is used to wake blocked consumers when items arrive and to unblock all waiters when `shutdown()` is called.

The queue has a shutdown flag that, once set, causes all current and future `wait()` calls to return immediately regardless of whether items are present. This allows a clean, unblocked teardown of consumer threads without requiring sentinel values to be pushed into the queue.

**Key design principles:**

- **Thread safety** — All public methods are safe to call concurrently from any number of threads.
- **Blocking consumer** — `wait()` suspends the calling thread until an item is available or the queue is shut down, avoiding busy-waiting.
- **Shutdown support** — `shutdown()` unblocks all waiting consumers immediately and is called automatically by the destructor.
- **Move semantics** — `front()` moves the front item out of the queue, avoiding unnecessary copies for move-only or expensive-to-copy types.

---

## Core Concepts

- **FIFO ordering** — Items are dequeued in the order they were enqueued. There is no priority mechanism; all items are treated equally.
- **Blocking wait** — `wait()` blocks until the queue is non-empty or shut down. It does not dequeue — it only waits. Call `front()` after `wait()` to retrieve the item.
- **Shutdown** — Once `shutdown()` is called, `wait()` returns immediately for all current and future callers. Items already in the queue can still be retrieved via `front()` after shutdown, but `wait()` will no longer block. The destructor calls `shutdown()` automatically.
- **Empty queue** — Calling `front()` on an empty queue throws `std::runtime_error`. Always call `wait()` or check `empty()` first.

---

## Key Components

### prime::queue<Type> (`prime_queue.h`)

The thread-safe blocking queue. Parameterised on the stored type. All methods are thread-safe.

---

## Basic Usage

### Construction

```cpp
prime::queue<int>         work_queue;
prime::queue<std::string> message_queue;
```

The queue starts empty and active (not shut down).

### Pushing items

```cpp
work_queue.push(42);
work_queue.push(100);
```

`push()` has two overloads: one that accepts a `const Type&` (copies the item in) and one that accepts a `Type&&` (moves the item in). After the push, any thread blocked in `wait()` is notified. Prefer the move overload when the caller no longer needs the value:

```cpp
work_queue.push(42);                  // copy
work_queue.push(std::move(my_item));  // move — avoids a copy for large types
```

### Emplacing items

```cpp
prime::queue<std::pair<int, std::string>> q;
q.emplace(1, "hello");   // constructs the pair directly in-place
```

`emplace()` forwards its arguments to the `Type` constructor, avoiding an intermediate object. It notifies all waiting consumers after insertion.

### Retrieving items

```cpp
int val = work_queue.front();   // removes and returns the front item
```

`front()` moves the front item out of the queue and removes it in a single locked operation. It throws `std::runtime_error` if the queue is empty — always guard with `wait()` or `empty()`.

---

## Producer-Consumer Pattern

The typical usage is one or more producer threads calling `push()` and one or more consumer threads calling `wait()` then `front()` in a loop:

```cpp
prime::queue<int> q;

// Consumer thread
std::thread consumer([&q]()
{
    while (true)
    {
        q.wait();   // blocks until item available or shutdown

        if (q.empty())
            break;   // shutdown() was called and queue is empty — exit

        int item = q.front();
        process(item);
    }
});

// Producer thread
for (int i = 0; i < 100; ++i)
    q.push(i);

q.shutdown();     // unblocks the consumer after all items are pushed
consumer.join();
```

### Multiple consumers

Multiple consumer threads can all call `wait()` and `front()` safely. `wait()` uses `condition_variable::wait` which is safe for concurrent callers. Note that `emplace()` calls `notify_all()` while `push()` calls `notify_one()` only when the queue was empty before the push — so with multiple consumers, `emplace()` wakes all waiters and `push()` wakes at most one.

```cpp
prime::queue<Task> task_queue;

// Spawn several worker threads
std::vector<std::thread> workers;
for (int i = 0; i < 4; ++i)
{
    workers.emplace_back([&task_queue]()
    {
        while (true)
        {
            task_queue.wait();
            if (task_queue.empty()) break;
            Task t = task_queue.front();
            t.execute();
        }
    });
}

// Feed work from any thread
task_queue.push(Task{...});
task_queue.push(Task{...});

// Shut down when done
task_queue.shutdown();
for (auto& w : workers) w.join();
```

---

## Inspecting State

```cpp
work_queue.empty();   // true if no items are present (acquires lock)
work_queue.size();    // number of items currently in the queue (acquires lock)
```

Both are safe to call from any thread. Note that the result may be stale by the time it is acted upon if other threads are concurrently pushing or popping — always treat these as hints rather than guarantees unless you hold external synchronisation.

---

## Clearing the Queue

```cpp
work_queue.clear();   // removes all items; notifies all waiters
```

`clear()` discards all queued items without processing them and notifies all waiting consumers, which will then observe an empty queue. It does not set the shutdown flag — the queue continues accepting new items after `clear()`.

---

## Shutdown

```cpp
work_queue.shutdown();
```

Sets the internal shutdown flag and notifies all threads currently blocked in `wait()`. After `shutdown()`:

- All current `wait()` callers return immediately.
- Future `wait()` calls return immediately without blocking.
- Items already in the queue can still be retrieved via `front()`.
- New items can still be pushed — there is no guard against pushing after shutdown.

The destructor calls `shutdown()` automatically, so consumer threads will always be unblocked when the queue is destroyed. This prevents hangs if the queue goes out of scope while consumers are still waiting.

```cpp
{
    prime::queue<int> q;
    std::thread t([&q]()
    {
        q.wait();         // blocks
        // ...
    });

    // q's destructor calls shutdown() — the thread is unblocked cleanly
    q.shutdown();         // or let the destructor handle it
    t.join();
}
```

---

## Thread Safety Reference

All public methods acquire the internal mutex for their full duration and are safe to call concurrently from any number of threads:

- Both `push()` overloads and `emplace()` are safe to call from multiple producer threads simultaneously.
- `wait()` and `front()` are safe to call from multiple consumer threads simultaneously.
- `empty()`, `size()`, `clear()`, and `shutdown()` are safe to call from any thread at any time.
- The destructor is safe to call while other threads are blocked in `wait()` — `shutdown()` is called first, which unblocks them.

One subtlety: `wait()` and `front()` are separate operations. Between the two, another consumer thread may have already called `front()` and taken the item. Always check `empty()` after `wait()` returns when using multiple consumers, as shown in the producer-consumer example above.

---

## Error Handling

`front()` throws `std::runtime_error` with the message `"queue::front() called on empty queue"` if called on an empty queue. This should not occur in correctly structured code — always ensure an item is available before calling `front()`.

No other methods throw.

---

## Summary — Typical Workflow

1. Construct a `prime::queue<Type>` — it is immediately ready to use
2. Producer threads call `push()` or `emplace()` to add items
3. Consumer threads call `wait()` then check `empty()` then call `front()` in a loop
4. Call `shutdown()` when no more items will be produced — this unblocks all waiting consumers
5. The destructor handles `shutdown()` automatically if it has not already been called

`prime::queue` is used internally by `prime::notification` to implement each carrier's asynchronous dispatch pipeline — incoming `dispatch()` calls push packages onto the carrier's queue, and the carrier's background thread consumes them via `wait()` and `front()`. It can equally be used directly wherever a thread-safe FIFO with blocking dequeue is needed.
