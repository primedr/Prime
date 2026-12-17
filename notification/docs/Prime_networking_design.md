# Prime networking: design

Draft for review · Revision 7 · Dec 16, 2026

This design meets `Prime_networking_requirements.md` (revision 10). Requirement ids are in brackets. `Prime_networking_implementation_plan.md` orders the work.

---

## 1. What the application sees

```cpp
#include "prime_notification.h"
using namespace prime;

notification& pn = notification::default_instance();

// 1. Choose which carriers go over the network. Carriers are local unless marked shared.
pn.carrier_register("game", { /*shared=*/ true });
pn.carrier_register("ui");                                       // local, as today

// 2. Build the application's remote transport: its own networking, settings, optional authenticator.
auto net = std::make_shared<my_transport>(/* the app's address, TLS, … */);   // derives from remote_transport
net->settings().encoding = frame_encoding::CBOR;                  // optional; defaults are sensible
net->authenticator(std::make_shared<hmac_authenticator>("long-random-token"));   // optional

// 3. Register it in place of the default local transport. Sharing starts in the background.
pn.transport_register(net);

// Publishing and receiving are exactly as today.
pn.dispatch("game", "player/hp", int64_t(17));                   // also reaches other applications
pn.bind("game", "player/hp", make_handle(&Hud::on_hp, hud));     // also hears other applications

// Optional: who else is there, and what is happening.
auto peers = net->peers();
pn.bind("prime.status", "peer_joined", make_handle(&Lobby::on_peer, lobby));

// Back to the local transport. Prime carries on locally.
pn.transport_unregister(net);
```

The complete addition to `notification`:

```cpp
bool carrier_register(const std::string& car, carrier_options opt = {});   // changed
void timestamper_register(std::shared_ptr<timestamper> ts);
void timestamper_unregister();
bool transport_register(std::shared_ptr<transport> t);
bool transport_unregister(const std::shared_ptr<transport>& t);

struct carrier_options { bool shared = false; };
```

**How delivery is structured.** Every package a store publishes goes through the store's current transport:

```
 forward / dispatch ──► notification (stamps the header) ──► transport ─┬─► local delivery (delivery_target)
                                                                         └─► network (remote_transport only)
 network ──► remote_transport ──► local delivery (delivery_target)
```

- `local_transport`, the default, only delivers locally, exactly as Prime does today.
- `remote_transport` delivers locally too, and also sends packages on shared carriers, receives other stores' packages, and runs the start-up protocol.
- `notification` gives its transport a `delivery_target` (section 3.4), so the transport needs no friend access to `notification`.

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
| E8 | Found in phase 4: `receiver`'s destructor unbinds, but C++ destroys a derived receiver's own members before the base destructor runs. Between the two, a carrier thread can still call the receiver and touch destroyed members (heap corruption seen in the network tests, confirmed with the thread sanitizer; present before this work). | **Open, for decision.** Meanwhile a derived receiver must call `unbind_all()` first in its own destructor; the tests do, and the guide will say so. A library fix would need receivers to unbind before their members go, which the base class alone can't do. |
| E9 | Found on macOS: a threadpool worker marked a job finished before running its `on_complete`, so `wait()` could return before the last `on_complete` ran (present before this work). | Fixed: `on_complete` runs, still outside the lock, before the job counts as finished. |
| E10 | Found on macOS: `prime_notification.hpp` uses `std::stringstream` without `<sstream>`; it compiled only because `<format>` (removed in E1) or a newer standard library included it. | Fixed: `<sstream>` included. |
| E11 | Found on macOS: libc++ streams refuse subnormal reals (`strtod` reports `ERANGE`), so JSON rejected values such as `1e-310`. | Fixed: JSON reads reals with `strtod`, accepting underflow and refusing overflow. Also checked here with Clang 14 and libc++. |
| E12 | Found in phase 7 (AddressSanitizer): a `connection` kept a raw pointer to its notification instance and called `is_active()` through it to cope with the instance being destroyed first, which read freed memory when it had been. `prime_notification_robust` did this at exit (present before this work). | Fixed: the instance and its connections share a small `detail::lifeline` (a shared mutex and an `alive` flag). Connections check it, never the instance, holding it shared while they unbind; the instance's destructor takes it exclusively to mark itself gone, waiting for unbinds in progress. No API change. |
| E13 | Found in phase 7 (ThreadSanitizer): `threadpool`'s constructor filled its worker list without the pool lock while started workers read it, and workers read `shutdown` outside the lock (present before this work). | Fixed: both under the pool lock. |
| E14 | Found in phase 7 (ThreadSanitizer): `bind` takes the carrier lock then the receiver registry lock, `unbind_all` took them in the other order; concurrent use could deadlock (present before this work). | Fixed: `unbind_all` releases the registry lock before unbinding. |
| E15 | Found in phase 7 (a test failing under load with Clang): the sharing engine ran its timers (discovery window, heartbeats, peer and synchronisation timeouts, duplicate pruning) on the store's timestamper, so a timestamper whose time jumped back stalled start-up until it caught up. | Fixed: timers use the steady clock; the timestamper still gives package timestamps, the store's start time and the times reported by `peers()`. |
| E16 | Found by an integration evaluation: a store dropped every frame carrying its own node id, including synchronisation replies, so a store restarted with a stable node id never got back the values it had published. | Fixed: a store drops only packages it sent itself (their ids are remembered with the duplicates); its own from before a restart are accepted. |
| E17 | Evaluation: a synchronisation reply the transport refused was skipped and `sync_complete` still sent. | Fixed: replies and `sync_complete` go through a queue retried while the transport refuses; all of a request's replies or none are queued. |
| E18 | Evaluation: start-up messages are never resent, so a lost request or slow peer left a carrier synchronised "from no one" until a new peer appeared. | Fixed: after a timeout, synchronisation is retried with backoff (from `sync_timeout_us`, doubling, at most a minute) while peers are known. |
| E19 | Evaluation: two stores with the same node id silently ignored each other. | Fixed: a start-up message with this node id from another run raises `node_conflict` once. |
| E20 | Evaluation: frames of any size were copied before any check, and CBOR/JSON limited entries per container but not in total. | Fixed: frames over `limits.max_total` are refused as `too_large` before copying; `decode_limits::max_total_items` limits values in a whole input. |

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

### 3.3 Transport settings [T2]

`transport_settings` and `frame_encoding` stay in `prime_core` (`prime_services.h`), next to the timestamper and authenticator:

```cpp
enum class frame_encoding : uint8_t { CBOR = 1, JSON = 2 };

struct transport_settings
{
    std::string    node_id;                        // empty = random each start
    frame_encoding encoding            = frame_encoding::CBOR;
    size_t         queue_size          = 10'000;   // inbound, outbound and offline, each
    decode_limits  limits;                         // depth, string length, items, total size
    uint64_t       discovery_window_us = 2'000'000;   // initial phase only; discovery continues afterwards
    uint64_t       heartbeat_us        = 1'000'000;
    uint64_t       peer_timeout_us     = 5'000'000;
    uint64_t       sync_timeout_us     = 5'000'000;
    uint64_t       dedupe_us           = 600'000'000;

    bool valid () const noexcept;                  // e.g. peer_timeout_us must exceed heartbeat_us
};
```

### 3.4 Transports (`prime_notification`) [T1, T1a, T1b, T5, T6]

```cpp
/// What a notification instance offers its transport (implemented by notification)
class delivery_target
{
public:
    virtual bool     deliver_now    ( const package &pkg ) = 0;    // into its carrier, in this thread
    virtual bool     deliver_queued ( const package &pkg ) = 0;    // through the dispatch queue
    virtual bool     carrier_shared ( const std::string &car ) = 0;
    virtual std::vector<std::string> shared_carriers () = 0;       // names of the shared carriers
    virtual package_list history_last ( const std::string &car ) = 0;            // last history entry of every topic
    virtual uint64_t now_us () = 0;                                // the registered timestamper
    virtual void     publish_status ( const std::string &topic, value details ) = 0;   // prime.status
};

/// Every published package goes through the current transport
class transport
{
public:
    virtual ~transport() = default;
    virtual bool attach   ( delivery_target &target ) = 0;   // on registration; false refuses it
    virtual void detach   () = 0;                            // on unregistration
    virtual bool forward  ( const package &pkg ) = 0;        // deliver now, in the caller's thread
    virtual bool dispatch ( const package &pkg ) = 0;        // deliver on the carrier's thread
};

/// The default: what notification has always done
class local_transport final : public transport { /* forward → deliver_now, dispatch → deliver_queued */ };

/// Sharing: local delivery plus the network; the application derives from it
class remote_transport : public transport
{
public:
    transport_settings&                   settings () noexcept;
    void                                  authenticator ( std::shared_ptr<prime::authenticator> a ) noexcept;
    std::shared_ptr<prime::authenticator> authenticator () const noexcept;
    std::vector<peer_info>                peers () const;            // phase 4

    bool attach ( delivery_target &target ) final;     // checks settings, starts the engine
    void detach () final;                              // announces leaving, stops the engine
    bool forward  ( const package &pkg ) final;        // stamp if shared, deliver locally, send if shared
    bool dispatch ( const package &pkg ) final;

protected:
    // The application implements these; the engine calls them from one thread
    virtual bool   send ( const uint8_t *data, size_t len ) noexcept = 0;   // one whole frame; must not block
    virtual size_t max_frame_size () const noexcept = 0;
    virtual bool   encrypted () const noexcept = 0;
    virtual bool   ordered () const noexcept;                               // default true

    // The application's code calls these, from any thread
    void opened () noexcept;
    void closed () noexcept;
    void received ( const uint8_t *data, size_t len ) noexcept;
    void error ( int code, const std::string &what ) noexcept;
};
```

- **Registration.** `transport_register(t)` registers the local `prime.status` carrier, then calls `t->attach(*this)`; if that succeeds, `t` becomes the current transport. Only one registered transport at a time, so registering while one is registered returns `false`. `transport_unregister(t)` puts the local transport back, then calls `t->detach()`.
- **Safe swapping.** `notification` holds the current transport as a `std::shared_ptr`, read and replaced with the atomic `shared_ptr` functions. Each publish takes its own copy for the duration of the call, so a transport swapped out mid-publish stays alive until that publish finishes, and is released afterwards.
- **Remote reports after detaching.** A remote transport's protected calls reach its engine only while it is attached (guarded by the transport's own lock), so a transport outliving its registration, or its store, is never called back.
- **Invalid settings** make `attach` return `false`, so `transport_register` refuses the transport.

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

A remote transport owns an internal engine, created by `attach` and destroyed by `detach`. The engine runs one thread, woken by its queues or its next timer (timers use the timestamper, through `delivery_target::now_us`). The application's `send` is only called from that thread. With `PRIME_NETWORKING=OFF`, `remote_transport::attach` returns `false`, so registering one is refused [B2].

### 5.2 Sending [L1, L4, L5]

`remote_transport::forward` and `dispatch` run on the publishing thread:
1. If the package's carrier is shared, the header gets this node's id as `origin`, and its timestamp is raised if needed by the hybrid clock: `t = max(t, newest_seen + 1)`, where `newest_seen` is the newest timestamp sent or received on that carrier [L4].
2. The package is delivered locally through `delivery_target` (`deliver_now` or `deliver_queued`), exactly as `local_transport` would.
3. If the carrier is shared, the package is handed to the engine's outbound queue.

Only packages on shared carriers are copied (to stamp them); a package on a local carrier is delivered as it is.

**Cost on local carriers.** While a remote transport is registered, every publish asks `delivery_target::carrier_shared`, which takes the carrier map lock. The performance example measures this at about 5–7% on a local carrier (`forward` on a desktop). With no transport registered there is no cost [B4]. Removing it would need `notification` to pass the carrier's shared option to the transport with the package; **open, for decision**.

Sharing therefore sends a package when it is published, not after local delivery, so carriers need no sharing hook. The engine thread then:
1. keeps the package in the offline queue if the network is closed or the carrier is still synchronising [L5, D4];
2. encodes it (section 6); no codec, or bigger than `max_frame_size()`: dropped with a `send_failed` event;
3. appends the authenticator's code, if there is one;
4. calls `send`; if that returns `false`, the package stays queued and is retried.

### 5.3 Receiving [L2, L3]

For each frame:
1. check the prefix;
2. verify the code, if the transport has an authenticator;
3. decode within the limits;
4. ignore it if the origin is this node, or it is addressed to another node (a sync reply or start-up message for someone else; its sender still counts as heard from);
5. `prime.link` frames go to the start-up protocol (section 7), unless already seen;
6. drop it if the carrier isn't shared here;
7. drop it if `(origin, run, id)` was seen within `dedupe_us`;
8. decode the payload by its wire name;
9. update the carrier's `newest_seen` and dispatch the package with its original header.

The order matters: a package is remembered as seen only once it is accepted, so one refused because its carrier wasn't shared yet is accepted when it comes again as a sync reply, and seeing another node's reply never hides this node's own.

Each drop raises a `dropped` event with its reason. Nothing is sent back to the sender.

### 5.3a Lock order

`notification` holds no lock while calling its transport. The engine's lock is held only while moving items in and out of its queues; the engine calls `delivery_target` only without it. A remote transport's own lock (guarding its engine pointer) is held only to hand a report to the engine, and `detach` takes the engine out under that lock and stops it outside it. None of these is ever held while taking a carrier lock, so sharing can't join the existing lock-order problem (E7).

### 5.4 Offline queue [L5]

Holds shared publishes while the transport is closed or their carrier is synchronising; sends them in order when possible. Bounded by `queue_size`; when full, the oldest is dropped with an event. Nothing is queued before a transport is registered.

### 5.5 Events [L6]

`prime.status` is a local carrier registered when sharing starts. Payloads are `prime::value` maps.

| Topic | Payload |
| --- | --- |
| `transport_opened`, `transport_closed`, `transport_error` | `{encrypted, code, what}` |
| `discovery_started`, `discovery_finished` | `{peers}` |
| `peer_joined` | `{node, start, source}` |
| `peer_left`, `peer_dropped` | `{node, start}` |
| `node_conflict` | `{node}` |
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
| `sync_request` | a shared carrier | `{carrier, held}`, to one peer; `held` maps each topic held to its newest timestamp |
| `sync_unavailable` | a peer with nothing to offer (carrier not shared, no history, or no values yet) | `{carrier}`, to the requester |
| `sync_complete` | the peer, after its replies | `{carrier, count}`, to the requester |

**Discovery:** on `opened()`, send `discover` and collect peers for `discovery_window_us`, then start every shared carrier's synchronisation. Discovery then continues in real time: the store keeps answering `discover`, and adds any peer it hears from later (a late reply, a heartbeat, or a new store's `discover`), with a `peer_joined` event. When a peer is added after the initial window, every shared carrier that synchronised with no one starts synchronisation again with that peer. Peers not heard from within `peer_timeout_us` are dropped; `leave` removes one at once.

**Synchronisation, per carrier:**

```
held = { topic: newest timestamp held } for the carrier
for each peer, oldest first (start time, then node id):
    send sync_request{carrier, held}
    wait for sync_complete, sync_unavailable, sync_timeout_us, or the peer leaving
    stop at sync_complete
mark synchronised; send the carrier's queued publishes; event sync_finished
```

A peer serving a request sends each topic's current value that is newer than the requester holds for that topic, or that it doesn't hold at all, as a normal package on that carrier, with its original header, flagged `sync_reply` and addressed to the requester, then `sync_complete{count}`. A carrier registered as shared later synchronises on its own (the engine checks the list of shared carriers at most every 100 ms). When the transport reopens, discovery and synchronisation run again.

**Why per topic.** A single "newest timestamp held" for the whole carrier loses data: a store that published topic A at t=100 while offline would ask for nothing older than 100, and never receive a topic B the peer holds from t=50.

**Values come from history.** History is kept in timestamp order, so each topic's last entry is its current value; a peer serves `history_last(carrier)`, the last entry of every topic (empty "gone" packages included). A carrier without history is a stream of events with no state, as it is locally: it has nothing to offer, so it answers `sync_unavailable` and the requester asks the next oldest peer. Only a peer holding values can help, so "not shared", "no history" and "nothing yet" are answered the same way. `notification::history_last(carrier)` is also public, alongside `history_last(carrier, topic)`.

**Who serves.** A store answers requests whatever its own state, including while it is still synchronising itself. Its replies and the closing `sync_complete` go through a queue retried while the transport refuses frames, so `sync_complete` always follows every value; if the queue has no room for all of them, none are queued and the requester's timeout and retry take over.

**Source of truth.** `transport_settings::source` marks a store as the session's source of truth. `discover`, `discover_reply` and `heartbeat` carry `{node, start, source}`. Peers are ordered sources first, then by start time and node id. A peer that newly announces itself as a source after the initial window makes every carrier that synchronised from a non-source (or from no one) synchronise again, asking for anything newer.

**Own packages.** A store remembers the ids of packages it sends, with the duplicates, and drops only those if they come back. Packages carrying its node id from another run (before a restart) are accepted. A start-up message carrying its node id from another run means another store uses the same id: `node_conflict` is raised once per run.

**Ordering.** On an ordered transport the values arrive before `sync_complete`. On an unordered one (UDP) some may arrive just after it; they are still delivered and merged by timestamp, only the carrier's held publishes may go out slightly earlier.

**Limits.** A peer that doesn't answer within `sync_timeout_us` is passed over; if every peer is passed over or has nothing to offer, the carrier finishes "from no one" and tries again when a new peer is found, and, if any peer timed out, after a backoff (from `sync_timeout_us`, doubling, at most a minute) while peers are known. The request carries one entry per topic, so a carrier with very many topics can exceed the transport's frame size; that limit is documented.

## 8. Loopback transport [T8]

```cpp
auto hub = loopback_hub::create(/*deterministic=*/false, /*max_frame=*/65536, /*seed=*/1);
auto net = hub->connect();                  // a loopback_transport (a remote_transport), initially closed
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

- `prime_core` gains `prime_services` (timestamper, authenticator, transport settings), `prime_crypto`, `prime_hmac_authenticator`, `prime_value`, `prime_cbor`, `prime_json`, `prime_codec`.
- `prime_notification` gains `prime_transport` (`delivery_target`, `transport`, `local_transport`), `prime_remote_transport`, `prime_network_engine` (internal to the remote transport), `prime_frame`, `prime_loopback`.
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
| T1, T1a, T1b, T5–T7 | §1, §3.4, §5.1 |
| T2 | §3.3 |
| T3, T4 | §3.2 |
| T8 | §8 |
| L1, L4, L5 | §5.2, §5.4 |
| L2, L3 | §5.3 |
| L6 | §5.5 |
| L7 | §3.3 settings |
| D1–D8 | §7 |
| I1, I2 | §5.1, §3.4 |
| I3 | §6.3 |
| B1–B4, V1–V3 | implementation plan |
