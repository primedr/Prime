# Prime Notification User Guide

## Introduction

The Prime Notification System is a lightweight, thread-safe notification framework in C++ designed for decoupling senders and receivers in applications. It supports multiple communication channels (carriers), topics for categorization, synchronous and asynchronous delivery, history tracking, and logging. The core interface is the `prime::notification` class, which acts as the frontend for binding callbacks, sending notifications, and managing system features.

This guide covers the system's design, usage, and examples. It assumes familiarity with C++17 features like lambdas, smart pointers, and templates.

Stores can also share chosen carriers with other stores, in other processes or on other machines, over a network the application supplies. That is described in `Prime_Networking_User_Guide.md`; this guide notes where it touches the features below.

**Key include:**

```cpp
#include "prime_notification.h"  // The only include required
using namespace prime;
```

---

## Design Overview

The Prime Notification System is a C++-based publish-subscribe framework designed for efficient event notification in multi-threaded applications. It supports both synchronous and asynchronous message delivery, topic-based subscriptions, isolated notification channels (carriers), payload type safety using `std::any`, history tracking, logging, and automatic resource cleanup via RAII patterns.

The system is built to handle high-throughput scenarios while ensuring thread safety and preventing common issues like dangling callbacks or memory leaks. It uses modern C++ features (C++17+) such as `std::any`, `std::optional`, `std::atomic`, and move semantics for performance.

**Key design principles:**

- **Modularity** — Separated into carriers (channels), topics (events), packages (messages), and connections (subscriptions).
- **Thread Safety** — Mutexes, condition variables, and atomics ensure safe concurrent access.
- **Flexibility** — Supports generic payloads, optional history/logging, and both automatic and manual receiver lifetime management.
- **Performance** — Asynchronous dispatching via queues, O(1) unbinding, and configurable history limits.

---

## Core Concepts

- **Carriers** — Independent communication channels (e.g. `"ui"`, `"network"`, `"audio"`). Each carrier has its own background thread, topic map, history store, and optional log.
- **Topics** — String identifiers that categorize notifications within a carrier (e.g. `"status"`, `"error"`, `"data_update"`).
- **Packages** — The unit of communication. A `prime::package` contains a header (`pkg_header`) with metadata (timestamp, carrier, topic, delivery mode, payload size) and an optional typed payload.
- **Delivery Modes**:
  - `delivery::FORWARD` — Synchronous / blocking. Receivers are called immediately in the sending thread before `forward()` returns.
  - `delivery::DISPATCH` — Asynchronous / non-blocking. The package is enqueued and receivers are called from the carrier's background thread.
- **Callbacks** — Any callable accepting `const prime::package&`. Registered using `prime::make_handle`.
- **Tracked vs Untracked Receivers** — This is a deliberate design choice, not a limitation:
  - **Untracked** — Any ordinary object. You are responsible for calling `unbind()` or `unbind_all()` before the object is destroyed. This gives precise, explicit control over binding lifetimes.
  - **Tracked** — Classes that inherit from `prime::receiver`. Bindings are automatically removed when the object is destroyed, with zero additional code at the call site. The only difference is the base class — the binding API is identical.
- **Shared carriers** — A carrier registered with `carrier_options{true}` is shared with other stores when a remote transport is registered (see the networking guide). Without one, it behaves as any other carrier.
- **History** — Optional per-carrier, per-topic storage of recent packages. Enables `prime::notification` to act as a thread-safe data store: any thread can fetch the current value of any topic at any time with no binding required, completely independently of the notification delivery cycle.
- **Logging** — Optional per-carrier CSV logging of all notifications to a file.
- **Heterogeneous Payloads** — Use `std::any` or `std::map<std::string, std::any>` to bundle mixed types into a single notification.

---

## Key Components

### Notification (`prime_notification.h/cpp`)

The central facade. Manages all carriers and is the only class users need to interact with directly.

### Carrier (`prime_carrier.h/cpp`)

An isolated named channel with its own background thread. Each carrier independently manages topics, a dispatch queue, history, and logging.

### Topic (`prime_topic.h/cpp`)

Holds the list of callbacks for one event name within one carrier. Uses O(1) swap-and-pop removal so unbinding is fast regardless of observer count.

### Package (`prime_package.h`)

The immutable message container. `pkg_header` carries metadata; the payload is stored as `std::any` and accessed through the typed `content<T>()` method.

### Connection & Scoped Connection (`prime_connection.h/cpp`)

RAII wrappers for explicit binding lifetime control. `scoped_connection` automatically calls `disconnect()` on destruction and when move-assigned over an existing connection, preventing binding leaks.

### Handle (`prime_handle.h`)

The internal callable wrapper created by `make_handle`. Carries the callback and an optional owner pointer for lifetime tracking.

### Receiver (`prime_receiver.h`)

Optional base class. Inheriting from `prime::receiver` causes all bindings made via `make_handle(&Method, obj)` to be automatically disconnected when `obj` is destroyed. A receiver that has members its callbacks use should call `unbind_all()` first in its own destructor (see Connection Lifetime Management).

### Transport (`prime_transport.h`, `prime_remote_transport.h`)

How published packages reach their receivers. The default `local_transport` delivers within the store, as always. A `remote_transport`, written by the application and registered with `transport_register`, also shares packages on shared carriers with other stores. See `Prime_Networking_User_Guide.md`.

### Timestamper (`prime_services.h`, in core)

The clock that stamps every package. The system clock by default; an application can register its own with `timestamper_register`.

---

## Getting Started

Use the default singleton (recommended for most applications):

```cpp
notification& pn = notification::default_instance();
```

Or create and assign a custom instance:

```cpp
auto custom = std::make_shared<notification>();
notification::default_instance(custom);
```

Multiple independent instances can be run concurrently if complete isolation between subsystems is required.

---

## Managing Carriers

Carriers must be registered before use. `bind()` will auto-register a carrier if it does not yet exist, but explicit registration makes intent clear.

```cpp
pn.carrier_register("ui");
pn.carrier_register("backend");

if (pn.carrier_available("ui")) {
    // safe to use
}

auto carriers = pn.carrier_list();    // returns std::vector<std::string>
pn.carrier_unregister("ui");          // destroys thread, topics, and history for "ui"
```

A carrier can be registered with options. The only option is whether it is shared with other stores; it is fixed at registration:

```cpp
pn.carrier_register("game", carrier_options{true});   // shared when a remote transport is registered
```

Unregistering a carrier destroys its background thread and removes all callbacks registered to it, regardless of whether those callbacks were tracked or untracked.

---

## Binding Callbacks

### Free functions

```cpp
void on_heartbeat(const package& pkg) {
    std::cout << "heartbeat at " << pkg.header().timestamp << "\n";
}

pn.bind("ui", "heartbeat", make_handle(on_heartbeat));
```

### Lambdas

```cpp
pn.bind("ui", "status", make_handle([](const package& pkg) {
    std::cout << "status: " << pkg.content<std::string>() << "\n";
}));
```

### Class methods — untracked object

With an untracked object you store the returned `binding_id` and call `unbind()` manually when the binding is no longer needed.

```cpp
struct Sensor {
    void on_data(const package& pkg) { /* ... */ }
};

Sensor s;
auto id = pn.bind("sensor", "raw", make_handle(&Sensor::on_data, s));

// When the binding is no longer needed, or before s is destroyed:
pn.unbind("sensor", "raw", id);
```

`unbind()` sets `id` to `invalid_callback_id` after removal, making accidental double-unbind safe.

### Class methods — tracked receiver (recommended for managed objects)

Simply inherit from `prime::receiver`. The binding API is identical — only the base class differs. When the object is destroyed, all its bindings are automatically removed.

```cpp
struct Dashboard : public receiver {
    void on_status(const package& pkg) { /* ... */ }
};

Dashboard dash;
pn.bind("ui", "status", make_handle(&Dashboard::on_status, dash));
// No unbind needed — when dash goes out of scope, all bindings are removed automatically
```

You can still store the returned `binding_id` if you need to remove a specific binding manually before the object is destroyed.

### Unbind all bindings for one object

Works for both tracked and untracked objects:

```cpp
pn.unbind_all(&some_object);
```

Useful when you need to detach a receiver from all topics and carriers at once, for example to reset a component's state.

### Binding validity

```cpp
binding_id id = pn.bind("ui", "t", make_handle(...));

if (pn.bind_valid("ui", "t", id)) {
    // callback is still registered
}
```

---

## Sending Notifications

### Empty (no payload)

Use for events that carry no data — heartbeats, triggers, state transitions:

```cpp
pn.forward("ui", "heartbeat");      // blocks until all receivers finish
pn.dispatch("backend", "ping");     // returns immediately, processed async
```

### With payload

Any copyable or movable type is supported:

```cpp
pn.forward("ui", "temperature", 23.7);
pn.dispatch("game", "score", std::string("Player1: 150"));
pn.forward("network", "users", std::vector<std::string>{"alice", "bob"});
```

### Choosing between forward and dispatch

| | `forward` | `dispatch` |
|---|---|---|
| Thread | Calling thread | Carrier's background thread |
| Blocking | Yes — returns after all callbacks complete | No — returns immediately |
| Ordering | Immediate, in-order | FIFO queue per carrier |
| Use when | Response needed before continuing | Fire-and-forget; high throughput; expensive callbacks |

**Delivery order on one carrier.** Packages are delivered in the order they reach the carrier. `forward()` reaches it at once; `dispatch()` reaches it later, when the notification thread hands it over. So a `forward()` can be delivered before packages from earlier `dispatch()` calls on the same carrier. History is always kept in timestamp order, whatever the delivery order.

`forward()` returns `false` if the carrier doesn't exist or is shutting down. `dispatch()` returns `true` once the package is queued; if the carrier doesn't exist when the package is handed over, it is discarded.

**Important:** Do not call `forward()` on the same carrier from inside a callback that was itself delivered via `forward()`. This causes a deadlock because `forward()` holds the carrier mutex and a re-entrant `forward()` on the same carrier will wait for it. Use `dispatch()` instead if a callback needs to emit further notifications.

---

## Receiving & Unpacking Payloads

Every callback receives `const prime::package& pkg`.

### Reading the header

```cpp
const auto& h = pkg.header();
std::cout << h.timestamp              << "\n";   // "2026-03-01 14:32:01.042"
std::cout << h.carrier                << "\n";   // "ui"
std::cout << h.topic                  << "\n";   // "temperature"
std::cout << h.packet_size            << "\n";   // sizeof(payload type), 0 if empty
bool is_sync = (h.orig_del == delivery::FORWARD);
```

Every header also identifies its package, which orders history and is the same in every store that shares it:

```cpp
h.timestamp_us   // microseconds since the Unix epoch, from the timestamper
h.origin         // node id of the store that published it (empty on local carriers)
h.run            // random number per process run
h.id             // the package's number within the run
h.has(pkg_flag::LATE)        // older than the topic's current value when it was delivered
h.has(pkg_flag::SYNC_REPLY)  // received during start-up synchronisation (shared carriers)
```

### Checking for payload

```cpp
if (!pkg.is_empty()) {
    double temp = pkg.content<double>();
}
```

### Reading a typed payload

```cpp
try {
    const std::string& msg = pkg.content<std::string>();
    std::cout << "Message: " << msg << "\n";
} catch (const std::runtime_error& e) {
    std::cerr << "Wrong type: " << e.what() << "\n";
}
```

`content<T>()` throws `std::runtime_error` if the package is empty or if `T` does not match the stored type.

### Dispatching on topic inside a callback

When a single callback handles multiple topics, branch on the header:

```cpp
void MyReceiver::on_event(const package& pkg) {
    const auto& h = pkg.header();
    if      (h.topic == "temperature") handle_temperature(pkg.content<double>());
    else if (h.topic == "pressure")    handle_pressure(pkg.content<float>());
    else if (h.topic == "alert")       handle_alert();   // empty package
}
```

### Using `std::any` for heterogeneous payloads

When a notification needs to carry multiple values of different types, pack them into a `std::map<std::string, std::any>`:

**Sender:**

```cpp
std::map<std::string, std::any> msg;
msg["id"]    = 1001;
msg["value"] = 42.5f;
msg["tags"]  = std::vector<std::string>{"critical", "sensor"};
pn.forward("sensors", "reading", msg);
```

**Receiver:**

```cpp
const auto& data = pkg.content<std::map<std::string, std::any>>();
int   id   = std::any_cast<int>(data.at("id"));
float val  = std::any_cast<float>(data.at("value"));
auto  tags = std::any_cast<std::vector<std::string>>(data.at("tags"));
```

Use `std::any_cast<const T&>` to avoid copies for large types, and wrap in try/catch to handle missing keys or type mismatches:

```cpp
try {
    const auto& tags = std::any_cast<const std::vector<std::string>&>(data.at("tags"));
} catch (const std::bad_any_cast& e) {
    std::cerr << "Type mismatch: " << e.what() << "\n";
} catch (const std::out_of_range&) {
    std::cerr << "Key not found\n";
}
```

---

## Connection Lifetime Management

Three patterns are available, from least to most automatic.

### Manual management with `binding_id`

The simplest model for untracked objects. You own the id and are responsible for calling `unbind()`:

```cpp
auto id = pn.bind("ui", "event", make_handle(&MyClass::on_event, obj));

// ... later, before obj is destroyed or when binding is no longer needed ...
pn.unbind("ui", "event", id);   // id is reset to invalid_callback_id
```

### Automatic management with `prime::receiver`

Inherit from `prime::receiver` and the system handles cleanup with no extra code:

```cpp
struct MyComponent : public prime::receiver {
    MyComponent() {
        auto& pn = notification::default_instance();
        pn.bind("ui", "event", make_handle(&MyComponent::on_event, *this));
    }
    void on_event(const package& pkg) { /* ... */ }
    // Destructor automatically removes all bindings
};
```

**Members used by callbacks.** C++ destroys a class's own members before it runs the base class destructor, so `~receiver()` removes the bindings only after `MyComponent`'s members are gone. A callback arriving on another thread in that moment would use destroyed members. If callbacks use members, unbind first:

```cpp
struct Scoreboard : public prime::receiver {
    ~Scoreboard() { unbind_all(); }     // before scores_ is destroyed
    void on_score(const package& pkg) { scores_.push_back(pkg.content<int>()); }
    std::vector<int> scores_;
};
```

### RAII management with `scoped_connection`

For temporary or scope-local bindings, particularly with lambdas or free functions where there is no natural owner object:

```cpp
{
    scoped_connection sc(
        connection(&pn, "ui", "temp_event",
            pn.bind("ui", "temp_event", make_handle(my_lambda))));

    // binding is live here

}   // sc destroyed → binding automatically removed
```

`scoped_connection` is movable but not copyable. Move-assigning a new value into an existing `scoped_connection` disconnects the old binding before taking ownership of the new one, preventing leaks:

```cpp
scoped_connection sc;
sc = scoped_connection(...);   // old connection (if any) is disconnected first
```

---

## History

History transforms `prime::notification` from a pure publish-subscribe system into something significantly more powerful: a **thread-safe, always-current data store**. Understanding this dual role is key to getting the most out of the system.

### History as a Data Store

In a conventional pub-sub system, if you are not bound when a notification fires, you miss it. You must be subscribed in advance, maintain your own copy of the last known value, and keep it synchronised. This creates coupling between producers and consumers that the notification pattern is supposed to eliminate.

With history enabled, `prime::notification` eliminates this problem entirely. Every notification is automatically retained. Any part of your application — any class, any thread, at any time — can fetch the most recent value of any topic with a single call, with no binding required and no shared state to manage manually:

```cpp
// No binding. No callback. No setup beyond history_active.
// Just fetch the current value whenever you need it.
auto last = pn.history_last("sensors", "temperature");
if (last) {
    double temp = last->content<double>();
}
```

This is a fundamentally different usage model. The producer publishes data as notifications. Consumers that need to react immediately bind as normal receivers. Consumers that only need the current value on demand — a UI render loop, a status query, a diagnostic tool — simply read from history at their own pace, completely independently of the notification timing.

### Key properties of history as a data store

**No binding required.** Any thread can call `history_last()` or `history_list()` at any time without ever having called `bind()`. The caller does not need to be a `receiver`, does not need to register with the system, and does not affect the notification delivery to other subscribers in any way.

**Thread safe.** `history_last()` and `history_list()` are safe to call from any thread concurrently with `forward()`, `dispatch()`, and other history queries. `history_list()` returns a value copy — the returned list is a snapshot that is safe to iterate after the call returns without holding any locks.

**Recorded regardless of subscribers.** History is written for every notification, even if there are zero receivers bound to that topic. A producer can publish data continuously and consumers can read it purely on demand — the two are entirely decoupled.

**Always up to date.** Because history is written as part of every `forward()` and `dispatch()` call, `history_last()` always returns the most recently published value. There is no polling delay, no cache invalidation problem, and no race between the last write and the next read.

**Timestamped.** Every stored package carries the timestamp from when it was originally published, accessible via `pkg.header().timestamp` (text) and `pkg.header().timestamp_us` (microseconds). This lets consumers know not just what the current value is, but when it was last updated — useful for detecting stale data.

**Kept in timestamp order.** History is ordered by timestamp, then by publishing store and package number, not by arrival. A package older than the topic's newest entry — possible with `dispatch()`, and with packages from other stores — is inserted in its place, delivered with `pkg_flag::LATE`, and never becomes the current value. `history_last()` therefore always returns the newest package by timestamp.

### Setup

```cpp
pn.history_active("sensors", true);   // start recording all topics on this carrier
pn.history_limit("sensors", 1);       // keep only the most recent value per topic (default)
pn.history_limit("sensors", 10);      // keep a rolling window of the last 10 per topic
pn.history_limit("sensors", 0);       // unlimited — keep everything
```

The default limit is 1, which is the most common setting for a data store: it makes each topic behave like a named variable that always holds the current value. Setting the limit higher gives you a rolling time series for each topic.

Setting `history_limit` on a carrier that already has entries immediately trims any topics that exceed the new limit, keeping the most recent entries.

### Query

```cpp
// Fetch the current value of a topic — no binding needed
auto last = pn.history_last("sensors", "temperature");
if (last) {
    double temp = last->content<double>();
    std::string when = last->header().timestamp;
    std::cout << "Temperature: " << temp << " at " << when << "\n";
}

// Fetch a rolling window of recent values
package_list recent = pn.history_list("sensors", "temperature");
for (const auto& pkg : recent) {
    std::cout << pkg.header().timestamp << ": " << pkg.content<double>() << "\n";
}

// How many entries are stored
size_t cnt = pn.history_count("sensors", "temperature");

// The current value of every topic on a carrier
for (const auto& pkg : pn.history_last("sensors")) {
    std::cout << pkg.header().topic << " updated " << pkg.header().timestamp << "\n";
}
```

`history_last()` returns `std::nullopt` if no notification has been published on that topic yet — always check before use. `history_list()` returns an empty list in the same case.

### Clear

```cpp
pn.history_clear("sensors", "temperature");  // one topic on one carrier
pn.history_clear("sensors");                 // all topics on one carrier
pn.history_clear();                          // all topics on all carriers
```

### On-demand polling pattern

A render loop, status display, or periodic diagnostic that does not need to react to every change can poll history at its own rate with no impact on the notification system:

```cpp
// Runs at the UI frame rate — no callback, no binding, no coupling to the sensor thread
void HUD::update() {
    auto temp = pn.history_last("sensors", "temperature");
    auto pres = pn.history_last("sensors", "pressure");
    auto alt  = pn.history_last("sensors", "altitude");

    if (temp) temperature_display.set(temp->content<double>());
    if (pres) pressure_display.set(pres->content<float>());
    if (alt)  altitude_display.set(alt->content<double>());
}
```

The sensor thread publishes at its own rate. The UI thread reads at the display frame rate. Neither knows about the other.

### Combining pub-sub and data store

The two models compose naturally on the same topic. Some consumers bind for immediate reaction; others poll on demand. Both see the same data and neither interferes with the other:

```cpp
// Safety monitor: reacts immediately to every reading via callback
pn.bind("sensors", "temperature", make_handle(&SafetyMonitor::on_temp, *this));

// Data logger: polls history every second for its own batch write
void DataLogger::tick() {
    auto last = pn.history_last("sensors", "temperature");
    if (last) write_to_db(*last);
}

// Diagnostics panel: reads current value on user request
void DiagnosticsUI::on_refresh_clicked() {
    auto last = pn.history_last("sensors", "temperature");
    display(last ? last->content<double>() : std::numeric_limits<double>::quiet_NaN());
}
```

### Late-joiner pattern

A component that initialises after notifications have already been sent can replay the most recent state before binding for future updates, ensuring it never starts in an uninitialised condition:

```cpp
MyComponent::MyComponent() {
    // Catch up on current state before subscribing — no missed-update window
    auto current = pn.history_last("sensors", "temperature");
    if (current) apply_temperature(*current);

    // Now bind for future updates
    pn.bind("sensors", "temperature", make_handle(&MyComponent::on_temperature, *this));
}
```

Without history this pattern requires either a synchronisation mechanism between producer and consumer, or accepting that the component starts in an unknown state until the next notification arrives. History eliminates both problems.

---

## Logging

Logging writes a CSV entry to a file for every notification delivered on a carrier that has at least one receiver. The format is:

```
carrier,topic,packet_size,observer_count
```

```cpp
pn.log_open("ui", "ui_notifications.log", true);   // open file and enable logging
// ... all notifications on "ui" are now logged ...
pn.log_close();                                    // flush and close the file
```

To temporarily disable logging without closing the file, call `log_open` again with `state=false`. To re-enable, call it again with `state=true` — the file will continue to be appended.

---

## Error Handling in Callbacks

Exceptions thrown inside callbacks are silently caught by the notification system to prevent one receiver's failure from affecting other receivers or crashing the carrier thread. The exception is swallowed and the next receiver is called normally.

This means callbacks must handle their own errors explicitly. Do not rely on exceptions propagating out of a callback to the sender — they will not:

```cpp
void MyReceiver::on_data(const package& pkg) {
    try {
        auto val = pkg.content<double>();
        process(val);
    } catch (const std::runtime_error& e) {
        log_error(e.what());   // handle locally
    }
}
```

---

## Thread Safety Reference

The system is designed for concurrent use from multiple threads:

- `forward()`, `dispatch()`, `bind()`, and `unbind()` are all safe to call concurrently from multiple threads.
- Carriers are independently threaded — notifications on different carriers are processed in parallel.
- **Do not call `forward()` on the same carrier from inside a `forward()` callback on that same carrier** — this deadlocks. Use `dispatch()` to chain notifications from within a callback.
- Untracked receiver objects must outlive any in-flight callbacks. Ensure `unbind()` is called before the object is destroyed.
- Tracked `prime::receiver` objects handle this automatically in their destructor.
- `history_list()` returns a value copy — the returned list is a snapshot and safe to read after the call without holding any locks.

---

## Checking the Timestamp

The static `notification::timestamp()` method returns the current wall-clock time in the same format used by package headers:

```cpp
std::string now = notification::timestamp();
// e.g. "2026-03-01 14:32:01.042"
```

### Using your own clock

Packages are stamped by a **timestamper**, the system clock by default. Register your own to use a different time source, such as a clock corrected against a time server:

```cpp
class my_clock : public prime::timestamper {
public:
    uint64_t now_us() noexcept override { /* microseconds since the Unix epoch */ }
};

pn.timestamper_register(std::make_shared<my_clock>());
pn.timestamper_unregister();    // back to the system clock
```

Timestamps never go backwards within one notification instance, even if the clock does: each is at least one microsecond after the previous one.

---

## Additional Utilities

```cpp
// Enumerate all currently registered carriers
for (const auto& name : pn.carrier_list()) {
    std::cout << name << "\n";
}

// Check if a notification instance is still valid (useful in SIOF-sensitive contexts)
if (pn.is_active()) {
    pn.unbind("ui", "event", id);
}
```

---

## Summary — Typical Workflow

1. Register carriers with `carrier_register`
2. Create receivers — inherit from `prime::receiver` for automatic cleanup, or manage `binding_id` manually for explicit control
3. Bind callbacks using `make_handle`
4. Send with `forward` (sync) or `dispatch` (async)
5. Optionally enable `history_active` and `history_limit` for late-joiners, replay, or debugging
6. Optionally enable `log_open` for per-carrier CSV audit logging
7. Cleanup is automatic for tracked receivers; call `unbind` or `unbind_all` for untracked ones
8. Optionally share carriers with other stores: register them with `carrier_options{true}` and register a transport (see `Prime_Networking_User_Guide.md`)

The system is deliberately simple yet flexible — suitable for UI updates, inter-module messaging, logging hubs, event buses, sensor data distribution, and real-time state management.

For deeper insight see the example files:
- `prime_notification_basic.cpp` — basic binding, forward, and dispatch
- `prime_notification_test.cpp` — comprehensive unit tests covering all features
- `prime_notification_robust.cpp` — stress test with multiple carriers and recursive dispatch
- `prime_notification_network_*.cpp` — sharing between stores (see the networking guide)
- `prime_notification_performance.cpp` — throughput benchmarks for sync vs async delivery