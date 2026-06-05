# Prime Handle User Guide

## Introduction

`prime::handle<Signature>` is a movable, non-copyable wrapper around a callable object with a specified function signature. It is the mechanism through which callbacks and jobs are bound in the Prime framework — used by both `prime::notification` (to bind receiver callbacks) and `prime::threadpool` (to submit jobs). Handles are always constructed via the `prime::make_handle` factory, which provides three overloads covering free functions, class methods, and generic callables such as lambdas and functors.

This guide covers the design, usage, and examples. It assumes familiarity with C++17 features like lambdas, `std::function`, and templates.

**Key include:**

```cpp
#include "prime_handle.h"  // The only include required
using namespace prime;
```

---

## Design Overview

A `prime::handle` wraps a `std::function<Signature>` alongside an optional `prime::any` owner field used for lifetime tracking. The owner field stores a `const void*` to the owning object when a class method is bound — the notification system uses this to identify and remove all bindings belonging to a particular object when it is destroyed.

Handles are **movable but not copyable**. This is intentional: a handle represents a unique binding to a specific callable, and copying one would create ambiguity about which copy owns the binding lifetime. When a handle is moved from, its callable is set to null and `operator bool` returns false.

The `make_handle` factory hides the template machinery needed to adapt free functions, member functions, and lambdas to a uniform `std::function<Signature>`. Users never construct a `handle` directly — they always go through `make_handle`.

**Key design principles:**

- **Uniform callable interface** — Free functions, class methods, and lambdas are all wrapped into the same `handle<Signature>` type, allowing the threadpool and notification system to store and invoke them identically.
- **Move-only** — Prevents accidental duplication of bindings and makes ownership unambiguous.
- **Optional owner tracking** — The `owner_` field enables automatic binding cleanup without requiring any change to the call site.
- **Signature safety** — The `Signature` template parameter enforces that the wrapped callable matches the required function type at compile time.

---

## Core Concepts

- **Signature** — The function type that the handle's callable must match, expressed as a bare function type such as `void(int, float)` or `void(const std::atomic<bool>&, const prime::any&)`. The `prime::threadpool` uses `prime::job_signature` (`void(const std::atomic<bool>&, const prime::any&)`) as its fixed signature for all jobs.
- **Owner** — An optional `prime::any` storing a `const void*` to the object that owns the binding. Used by `prime::notification` to automatically remove callbacks when the owning object is destroyed. The threadpool does not use the owner field.
- **Empty handle** — A default-constructed handle or one that has been moved from. `operator bool` returns false. Invoking an empty handle is a no-op.
- **`make_handle`** — The only intended way to construct a handle. Three overloads: free function, class method, and generic callable.

---

## Key Components

### prime::handle<Signature> (`prime_handle.h`)

The callable wrapper. Stores a `std::function<Signature>` and an optional owner `prime::any`. Movable, not copyable.

### prime::make_handle (`prime_threadpool.h` / `prime_notification.h`)

Factory function for constructing handles. The concrete overloads are defined in the header of whichever system the handle is being constructed for — the threadpool defines overloads for `job_signature`, the notification system defines overloads for its own callback signature.

### prime::binding_id (`prime_handle.h`)

A `size_t` typedef. The unique identifier returned when a handle is bound to a threadpool or notification topic. Used for cancellation, status queries, and explicit unbinding.

---

## Constructing Handles

Handles are always constructed through `make_handle`. The correct overload is selected automatically based on the arguments.

### From a lambda or functor

The most common case. Any callable whose signature is compatible with the required `Signature` is accepted:

```cpp
// Threadpool job signature: void(const std::atomic<bool>& cancel, const prime::any& data)
auto h = make_handle([](const std::atomic<bool>&, const prime::any&)
{
    // job body
});

pool.bind(std::move(h));
```

Or inline:

```cpp
pool.bind(make_handle([](const std::atomic<bool>&, const prime::any&)
{
    // job body
}));
```

### From a free function or static method

The function must exactly match `Signature`:

```cpp
void my_job(const std::atomic<bool>& cancel, const prime::any& data)
{
    // job body
}

pool.bind(make_handle(my_job));
```

### From a class method

Pass the method pointer and the object. The object is captured **by reference** and must outlive all invocations of the handle:

```cpp
struct Worker
{
    void run(const std::atomic<bool>& cancel, const prime::any& data)
    {
        // job body
    }
};

Worker w;
pool.bind(make_handle(&Worker::run, w));
```

The `make_handle` call stores `&w` as the owner in the handle's `owner_` field. The notification system uses this for automatic cleanup; the threadpool ignores it.

---

## Using Handles

### Handles are move-only

```cpp
auto h = make_handle([](const std::atomic<bool>&, const prime::any&){});

auto h2 = std::move(h);    // h2 owns the callable; h is now empty
assert(!h);                // h is empty after the move
assert(h2);                // h2 is valid
```

Attempting to copy a handle is a compile error:

```cpp
auto h3 = h2;   // error: copy constructor is deleted
```

### Checking validity

```cpp
if (h)
{
    // handle is valid — safe to invoke or bind
}
```

### Invoking directly

Handles can be called directly like a function if the arguments match `Signature`:

```cpp
std::atomic<bool> cancel { false };
prime::any data;

auto h = make_handle([](const std::atomic<bool>&, const prime::any&)
{
    std::cout << "invoked\n";
});

h(cancel, data);   // direct invocation
```

Invoking an empty handle is always a no-op — it does not throw or crash.

---

## Owner Tracking

The `owner_` field is used exclusively by `prime::notification` for automatic callback cleanup. When a class method handle is created, `make_handle` stores a `const void*` to the receiver object as `owner_`. When the notification system needs to remove all bindings for a given object — either because the object's destructor fires (for `prime::receiver` subclasses) or because `unbind_all(&obj)` is called — it compares the stored pointer against the owner field of every registered handle.

For `prime::threadpool` use, the owner field has no effect and can be ignored entirely.

```cpp
struct Dashboard : public prime::receiver
{
    void on_update(const prime::package& pkg) { /* ... */ }
};

Dashboard dash;

// make_handle stores &dash in owner_ — the notification system will
// automatically unbind this when dash is destroyed.
pn.bind("ui", "update", prime::make_handle(&Dashboard::on_update, dash));
```

---

## Signature Enforcement

The `Signature` template parameter is enforced at compile time. Passing a callable that does not match will produce a clear compiler error:

```cpp
// Threadpool job_signature is: void(const std::atomic<bool>&, const prime::any&)

// Correct:
auto h = make_handle([](const std::atomic<bool>&, const prime::any&){});

// Wrong signature — compile error:
auto bad = make_handle([](int x){});
```

The concrete `make_handle` overloads in each system's header hard-code the expected `Signature`, so the user never needs to specify it explicitly.

---

## Thread Safety Reference

`prime::handle` is not thread-safe. A single handle instance must not be invoked or moved from multiple threads concurrently. In practice this is not a constraint — once a handle is passed to `pool.bind()` or `pn.bind()`, ownership transfers to the system and the user no longer holds a reference to it.

---

## Summary — Typical Workflow

1. Use `make_handle` to wrap your callable — lambda, free function, or class method
2. Pass the handle directly to `pool.bind()` or `pn.bind()` — ownership transfers on the move
3. The `binding_id` returned by `bind()` is the token for subsequent cancellation or status queries
4. For class methods, ensure the object outlives all invocations — the handle captures it by reference
5. For `prime::notification` with automatic cleanup, inherit from `prime::receiver` — no other changes needed

Handles are intentionally thin. Their job is to adapt heterogeneous callables into a single uniform type that the threadpool and notification system can store, invoke, and manage without knowing anything about the underlying callable's origin.
