# Prime networking: design

Draft for review · Revision 3 · Dec 14, 2026

This design meets `Prime_networking_requirements.md` (revision 9). Requirement ids are in brackets. `Prime_networking_implementation_plan.md` orders the work.

---

## 1. What the application sees

```cpp
#include "prime_notification.h"
using namespace prime;

notification& pn = notification::default_instance();

// 1. Choose which carriers go over the network. Carriers are local unless marked shared.
pn.carrier_register("game", { /*shared=*/ true });
pn.carrier_register("ui");                                       // local, as today

// 2. Build the application's transport: its own networking, its settings, an optional authenticator.
auto net = std::make_shared<my_transport>(/* the app's address, TLS, … */);
net->settings().encoding = frame_encoding::CBOR;                  // optional; defaults are sensible
net->authenticator(std::make_shared<hmac_authenticator>("long-random-token"));   // optional

// 3. Register it. Sharing starts in the background.
pn.transport_register(net);

// Publishing and receiving are exactly as today.
pn.dispatch("game", "player/hp", int64_t(17));                   // also reaches other applications
pn.bind("game", "player/hp", make_handle(&Hud::on_hp, hud));     // also hears other applications

// Optional: who else is there, and what is happening.
auto peers = pn.peer_list();
pn.bind("prime.status", "peer_joined", make_handle(&Lobby::on_peer, lobby));

// Stop sharing. Prime carries on locally.
pn.transport_unregister(net);
```

The complete addition to `notification` [§4 of the requirements]:

```cpp
bool carrier_register(const std::string& car, carrier_options opt = {});   // changed
void timestamper_register(std::shared_ptr<timestamper> ts);
void timestamper_unregister();
bool transport_register(std::shared_ptr<transport> t);
bool transport_unregister(const std::shared_ptr<transport>& t);
std::vector<peer_info> peer_list() const;

struct carrier_options { bool shared = false; };
struct peer_info { std::string node; uint64_t start_us = 0; uint64_t last_heard_us = 0; };
```

Everything else in this document is internal.

## 2. Existing issues fixed first

| # | Problem | Fix |
| --- | --- | --- |
| E1 | `prime_notification.h` includes `<format>` (C++20), and `prime_topic.h` and `prime_carrier.h` rely on headers they don't include, so the library doesn't build with GCC. | Remove `<format>`; add the missing `<mutex>`, `<atomic>`, `<fstream>` and `<string>` includes. |
| E2 | `notification::thread_entry` removes a package from the queue and drops it if `try_to_lock` on the carrier mutex fails. | Lock blocking, so no package is lost. |
| E3 | `topic::notify` stops at the first receiver that throws. | Catch per receiver and continue. |
| E4 | Template `forward` always returns `true`, even for a missing carrier. | Return `false` for a missing or inactive carrier, as the non-template overload does. (Both overloads look up the carrier without the lock; fixing that safely needs shared ownership of carriers and is left for later.) |
| E5 | A receiver that unbinds itself during delivery deadlocks, because receivers are called with the carrier and topic locks held. | **Deferred.** Calling receivers outside the locks would let a callback run after its receiver was destroyed, which the locks currently prevent. A safe fix (deferred removal during delivery) is left for later; the guide documents the rule meanwhile. |
| E6 | `notification::thread_shutdown` is a plain `bool` written by the destructor while the notification thread reads it (a data race found with the thread sanitizer). | Fixed in phase 2: `std::atomic<bool>`. |
| E7 | Known, not yet fixed: a carrier thread holds its queue lock while calling receivers, so a receiver that registers or unregisters carriers can deadlock against the notification thread (reported by the thread sanitizer as a lock-order inversion; present before this work). | Deferred with E5: both need receivers to be called without holding carrier locks. |

## 3. Services (`prime_core`, `prime_services.h`)

### 3.1 Timestamper [N6]

```cpp
class timestamper
{
public:
    virtual ~timestamper() = default;
    virtual uint64_t now_us() noexcept = 0;    // µs since the Unix epoch; thread-safe; cheap
};
```

The default uses `std::chrono::system_clock`. The header's string timestamp is formatted from the number in today's format.

### 3.2 Authenticator [T3, T4]

```cpp
class authenticator
{
public:
    virtual ~authenticator() = default;
    virtual size_t code_size() const noexcept = 0;
    virtual bool sign  (const uint8_t* frame, size_t len, uint8_t* code) noexcept = 0;
    virtual bool verify(const uint8_t* frame, size_t len, const uint8_t* code) noexcept = 0;
};

class hmac_authenticator final : public authenticator
{
public:
    explicit hmac_authenticator(const std::string& token);   // key = PBKDF2-HMAC-SHA256(token), once
    size_t code_size() const noexcept override { return 16; }
    bool sign  (const uint8_t*, size_t, uint8_t*) noexcept override;        // HMAC-SHA256, truncated
    bool verify(const uint8_t*, size_t, const uint8_t*) noexcept override;  // constant-time compare
};
```

SHA-256, HMAC and PBKDF2 are in `prime_crypto.h/.cpp`, written from FIPS 180-4, RFC 2104 and RFC 8018. `hmac_authenticator` uses 200,000 PBKDF2 iterations with a fixed salt and wipes its copy of the token after deriving the key.

### 3.3 Transport [T1, T2, T3, T5, T6]

```cpp
enum class frame_encoding : uint8_t { CBOR = 1, JSON = 2 };

struct transport_settings
{
    std::string    node_id;                        // empty = random each start
    frame_encoding encoding            = frame_encoding::CBOR;
    size_t         queue_size          = 10'000;   // inbound, outbound and offline, each
    decode_limits  limits;                         // depth, string length, items, total size
    uint64_t       discovery_window_us = 2'000'000;  // initial phase only; discovery continues afterwards
    uint64_t       heartbeat_us        = 1'000'000;
    uint64_t       peer_timeout_us     = 5'000'000;
    uint64_t       sync_timeout_us     = 5'000'000;
    uint64_t       dedupe_us           = 600'000'000;
};

class transport
{
public:
    virtual ~transport();

    // Configuration, read when the transport is registered
    transport_settings&       settings() noexcept;
    const transport_settings& settings() const noexcept;
    void authenticator(std::shared_ptr<prime::authenticator> a) noexcept;   // optional
    std::shared_ptr<prime::authenticator> authenticator() const noexcept;

    // The application implements these; Prime calls them
    virtual bool   send(const uint8_t* data, size_t len) noexcept = 0;   // one whole frame; must not block
    virtual size_t max_frame_size() const noexcept = 0;
    virtual bool   encrypted() const noexcept = 0;
    virtual bool   ordered() const noexcept { return true; }

protected:
    // The application's transport calls these, from any thread
    void opened() noexcept;
    void closed() noexcept;
    void received(const uint8_t* data, size_t len) noexcept;
    void error(int code, const std::string& what) noexcept;

private:
    transport_settings                     settings_;
    std::shared_ptr<prime::authenticator>  auth_;
    std::shared_ptr<detail::transport_sink> sink_;   // set by transport_register, cleared on unregister
    std::mutex                             sink_mutex_;
};
```

- `transport_register` checks the settings (for example `peer_timeout_us > heartbeat_us`) and returns `false` if they are invalid or a transport is already registered.
- The protected calls forward to an internal sink. Once unregistered, or once the store is destroyed, they do nothing [T5].
- `received` copies the bytes into a bounded queue and returns at once.
- If `send` returns `false`, the frame goes back to the offline queue.

## 4. Notification changes

### 4.1 Header [N1, N2]

```cpp
struct pkg_header
{
    // unchanged: empty, orig_del, dest_del, timestamp (string), topic, carrier, packet_size
    type_token  type = 0;          // replaces std::type_index type_
    uint64_t    timestamp_us = 0;
    std::string origin;            // node id when sharing; empty otherwise
    uint64_t    run = 0;           // random per process start
    uint64_t    id  = 0;           // counter; (origin, run, id) is unique
    uint8_t     flags = 0;         // pkg_flag::LATE, pkg_flag::SYNC_REPLY
};
```

`pkg_header::precedes(other)` compares by the ordering key and `has(flag)` tests a flag. Within one notification instance, timestamps strictly increase: each is the timestamper's time, but never earlier than the previous timestamp plus 1 µs, so a clock that jumps backwards can't reorder local packages. Stamping is lock-free (an atomic compare-and-swap for the time and an atomic counter for `id`).

### 4.2 History in timestamp order [N4, N5]

Each topic's history stays a `std::list<package>`, sorted by `(timestamp_us, origin, run, id)`. Insertion searches from the back, so the newest package costs nothing extra.

- `history_last` returns the newest.
- A package that sorts before the newest is late: inserted in place, flagged `late`, and delivered to receivers.
- `history_limit` trims from the oldest end.
- Clearing a topic's history also forgets its newest package, so the next package is current.
- Ordering is only tracked on carriers that keep history or are shared. A plain carrier without history delivers exactly as before, with no extra work and no `late` flags.

Locally published packages are always the newest when they're stamped, so local behaviour doesn't change.

### 4.3 Delivery order [N7]

On one carrier, packages are delivered in the order they reach it. `forward` reaches it at once; `dispatch` reaches it when the notification thread hands it over. So a `forward` can overtake earlier `dispatch` calls. Packages from the network always arrive by dispatch. History order is timestamp order regardless. This rule goes in the guide and a test.

### 4.4 Removing a value [N8]

No new call. The guide recommends publishing an empty package (`pn.dispatch("game", "item/7")`) to mean "gone"; receivers check `pkg.is_empty()`.

## 5. Inside sharing

### 5.1 Lifetime and threads [T5, I1]

`transport_register` creates an internal `network_engine` owned by the notification instance. It has one thread, woken by its queues or its next timer; timers use the timestamper. `send` is only called from that thread. `transport_unregister` sends `leave`, detaches the sink, stops the thread and destroys the engine. With `PRIME_NETWORKING=OFF`, `transport_register` returns `false` [B2].

### 5.2 Sending [L1, L4, L5]

When a package is delivered on a shared carrier, an internal hook copies it to the outbound queue (unless it came from the network). The engine thread then:
1. keeps it in the offline queue if the transport is closed or the carrier is still synchronising;
2. encodes it (section 6); no codec, or bigger than `max_frame_size()`: dropped with a `send_failed` event;
3. appends the authenticator's code, if the transport has one;
4. calls `send`.

On shared carriers, local publishes are stamped `t = max(timestamper.now_us(), newest_seen + 1)`, where `newest_seen` is the newest timestamp sent or received on that carrier [L4].

### 5.3 Receiving [L2, L3]

For each frame:
1. check the prefix;
2. verify the code, if the transport has an authenticator;
3. decode within the limits;
4. ignore it if the origin is this node; drop it if `(origin, run, id)` was seen within `dedupe_us`;
5. `prime.link` frames go to the start-up protocol (section 7);
6. drop it if the carrier isn't shared here, or it is a sync reply for another node;
7. decode the payload by its wire name;
8. update the carrier's `newest_seen` and dispatch the package with its original header.

Each drop raises a `dropped` event with its reason. Nothing is sent back to the sender.

### 5.3a Lock order

The notification instance's network lock is held only for quick operations (stamping, handing a package to the engine, swapping the engine pointer) and never while taking a carrier lock, so sharing can't join the existing lock-order problem (E7). The engine's own lock is held only while moving items in and out of its queues; it calls into the notification instance only without it. `transport_unregister` takes the engine out under the network lock and stops it outside the lock.

### 5.4 Offline queue [L5]

Holds shared publishes while the transport is closed or their carrier is synchronising; sends them in order when possible. Bounded by `queue_size`; when full, the oldest is dropped with an event. Nothing is queued before a transport is registered.

### 5.5 Events [L6]

`prime.status` is a local carrier registered when sharing starts. Payloads are `prime::value` maps.

| Topic | Payload |
| --- | --- |
| `transport_opened`, `transport_closed`, `transport_error` | `{encrypted, code, what}` |
| `discovery_started`, `discovery_finished` | `{peers}` |
| `peer_joined`, `peer_left`, `peer_dropped` | `{node, start}` |
| `sync_started`, `sync_finished` | `{carrier, from, received}` |
| `dropped` | `{reason, carrier}`: `bad_prefix`, `auth_failed`, `decode_failed`, `duplicate`, `not_shared`, `no_codec` |
| `send_failed` | `{reason, carrier, topic}`: `no_codec`, `too_large` |
| `offline_queue_full` | `{dropped}` |

## 6. On the wire

### 6.1 `prime::value` and encodings [S1, S2]

`prime::value` holds null, bool, int64, double, string, bytes, an array, or a map with sorted string keys.

- **CBOR:** RFC 8949 deterministic encoding (shortest forms, sorted keys, definite lengths).
- **JSON:** integers beyond ±2^53 as `{"$i":"<digits>"}`, bytes as `{"$b":"<base64>"}`, infinities and NaN as `{"$f":"inf"}` (`"-inf"`, `"nan"`), reals always with `.` or an exponent, keys sorted. Map keys that really start with `$` are written with one extra `$`, so they never look like these forms.
- Decoders never throw; they enforce `decode_limits` and return nothing on bad input [S5].

### 6.2 Payload codecs [S3]

```cpp
codec_registry::instance().add<Move>("game.move", 1,
    [](const Move& m) { value v; v["x"] = m.x; v["y"] = m.y; return v; },
    [](const value& v, uint32_t) -> std::optional<Move> { /* read x and y */ });
```

Looked up by `type_token` when sending and by wire name when receiving, since type tokens differ between builds. Built-ins cover empty, bool, the fixed-width integers, float, double, `std::string`, bytes and `prime::value`.

### 6.3 Frame [S4]

```
"PR" | version (1 byte) | encoding (1 byte) | envelope | authentication code (if any)
```

The envelope is a `prime::value` map: `o` origin, `r` run, `i` id, `t` timestamp, `c` carrier, `p` topic, `f` flags, `w` wire name, `v` codec version, `d` payload, and `to` for addressed `prime.link` messages and sync replies. Unknown keys are ignored. The code covers everything before it.

## 7. Start-up protocol on `prime.link` [D1–D8]

| Topic | From | Payload |
| --- | --- | --- |
| `discover` | a store whose transport opened | `{node, start}` |
| `discover_reply` | every store hearing it | `{node, start}`, to the requester |
| `heartbeat` | every store, every `heartbeat_us` | `{node, start}` |
| `leave` | a store unregistering its transport | `{node}` |
| `sync_request` | a shared carrier | `{carrier, since}`, to one peer |
| `sync_not_shared` | a peer without that carrier | `{carrier}`, to the requester |
| `sync_complete` | the peer, after its replies | `{carrier, count}`, to the requester |

**Discovery:** on `opened()`, send `discover` and collect peers for `discovery_window_us`, then start every shared carrier's synchronisation. Discovery then continues in real time: the store keeps answering `discover`, and adds any peer it hears from later (a late reply, a heartbeat, or a new store's `discover`), with a `peer_joined` event. When a peer is added after the initial window, every shared carrier that synchronised with no one starts synchronisation again with that peer. Peers not heard from within `peer_timeout_us` are dropped; `leave` removes one at once.

**Synchronisation, per carrier:**

```
since = newest timestamp held on the carrier (0 if none)
for each peer, oldest first (start time, then node id):
    send sync_request{carrier, since}
    wait for sync_complete, sync_not_shared, sync_timeout_us, or the peer leaving
    stop at sync_complete
mark synchronised; send the carrier's queued publishes; event sync_finished
```

A peer serving a request sends each topic's current value newer than `since` as a normal package on that carrier, with its original header, flagged `sync_reply` and addressed to the requester, then `sync_complete`. A carrier registered as shared later synchronises on its own. When the transport reopens, discovery and synchronisation run again.

## 8. Loopback transport [T8]

```cpp
auto hub = loopback_hub::create(/*deterministic=*/false, /*max_frame=*/65536, /*seed=*/1);
auto net = hub->connect();                  // a loopback_transport, initially closed
pn.transport_register(net);
net->open();                                // reports opened(); close() reports closed()
hub->set_faults({ /*latency_us*/ 0, /*drop*/ 0.1, /*duplicate*/ 0.0, /*reorder*/ 0.3 });
hub->deliver_all();                         // deterministic mode: move pending frames now
```

`loopback_hub` connects stores in one process: a frame sent by one open transport reaches every other open transport. Tests can add delay, drop, duplicate and reorder frames (with a seeded generator, so faults repeat run to run), close and reopen a store, and use a deterministic mode where frames move only when the test calls `deliver_all()`. It is written the way an application would write its own transport.

It has no buffering of its own: a burst larger than the receiving store's `queue_size` can arrive faster than that store decodes it, and the excess is dropped and reported as `dropped` with reason `queue_full`, exactly as the bounded-queue requirement says. Real networks buffer and slow the sender, so this mostly matters in tests.

## 8a. Verification notes

GCC 11's thread sanitizer doesn't intercept `pthread_cond_clockwait`, which libstdc++ uses for `condition_variable::wait_for` with the steady clock (GCC bug 101978). It then reports hundreds of false races and "double locks" around the engine's and hub's waits. Switching those waits to the system clock for a test build removed every report, confirming they were false; the steady clock stays in the code. Thread-sanitizer runs (plan phase 7) should use GCC 12 or later, or Clang.

## 9. Build [B1, B2]

- `prime_core` gains `prime_services`, `prime_crypto`, `prime_hmac_authenticator`, `prime_value`, `prime_cbor`, `prime_json`, `prime_codec`.
- `prime_notification` gains `prime_network_engine`, `prime_frame`, `prime_loopback`.
- CMake option `PRIME_NETWORKING`, on by default.

## 10. Requirements traceability

| Requirements | Design |
| --- | --- |
| API summary, P1–P9 | §1 |
| N1, N2 | §4.1 |
| N3 | §1 |
| N4, N5 | §4.2 |
| N6 | §3.1 |
| N7 | §4.3 |
| N8 | §4.4 |
| S1, S2, S5 | §6.1 |
| S3 | §6.2 |
| S4 | §6.3 |
| T1–T3, T5–T7 | §3.3, §5.1 |
| T3, T4 | §3.2 |
| T8 | §8 |
| L1, L4, L5 | §5.2, §5.4 |
| L2, L3 | §5.3 |
| L6 | §5.5 |
| L7 | §3.3 settings |
| D1–D8 | §7 |
| I1, I2 | §5.1, §3.3 |
| I3 | §6.3 |
| B1–B4, V1–V3 | implementation plan |
