# Prime networking: design

Draft for review · Revision 2 · Dec 14, 2026

This design meets `Prime_networking_requirements.md` (revision 8). Requirement ids are in brackets, such as [N6]. `Prime_networking_implementation_plan.md` orders the work.

---

## 1. What the application sees

Sharing is a small addition to the API an application already uses. Everything else happens in the background on Prime's own threads.

```cpp
#include "prime_notification.h"
using namespace prime;

notification& pn = notification::default_instance();

// 1. Choose which carriers go over the network. Carriers are local unless marked shared.
pn.carrier_register("game", carrier_options{ /*shared=*/ true });
pn.carrier_register("ui");                                   // local, as today

// 2. Optionally require frames to prove they come from a trusted sender.
pn.authenticator_register(std::make_shared<hmac_authenticator>("long-random-token"));

// 3. Hand Prime the application's transport. Sharing starts now, in the background.
auto net = std::make_shared<my_transport>(/* the app's own address, TLS, … */);
pn.transport_register(net);

// From here on, publishing and receiving are exactly as today.
pn.dispatch("game", "player/hp", int64_t(17));               // also reaches other applications
pn.bind("game", "player/hp", make_handle(&Hud::on_hp, hud)); // also hears other applications

// Who else is out there, and what is happening (optional).
auto peers = pn.peer_list();
pn.bind("prime.status", "peer_joined", make_handle(&Lobby::on_peer, lobby));

// Stop sharing. Prime carries on locally.
pn.transport_unregister(net);
```

The full set of new calls:

| Call | Purpose | Req |
| --- | --- | --- |
| `carrier_register(name, carrier_options)` | `shared`, plus two ordering options with sensible defaults | L2 |
| `transport_register` / `transport_unregister` | Start and stop sharing over the application's transport | L3, T1 |
| `authenticator_register` / `authenticator_unregister` | Optional frame authentication | A1 |
| `timestamper_register` / `timestamper_unregister` | Optional time source | N12 |
| `network_configure(network_config)` | Optional: node id, encoding, timings, queue sizes | I4 |
| `peer_list()` | Other stores currently present | D7 |
| `network_suspend()` / `network_resume()` | Pause and resume, for example when a mobile app goes to the background | L11 |
| `topic_remove(carrier, topic)` | Remove a topic everywhere | N10 |
| `forward(package)` / `dispatch(package)` | Publish a package with its existing header | N4 |

Receivers run on Prime's threads, as they do today. An application whose UI or engine objects may only be touched on one thread passes packages to that thread itself; the user guide's "Taking delivery on your own thread" section shows how [I1].

## 2. Existing issues fixed first

Reading the code for this design found these problems. They are fixed before new work, each with a test.

| # | Problem | Fix |
| --- | --- | --- |
| E1 | `prime_notification.h` includes `<format>`, a C++20 header, though Prime targets C++17. | Remove it (unused). |
| E2 | `notification::thread_entry` removes a package from the queue, then drops it if `try_to_lock` on the carrier mutex fails. | Take the lock blocking, so no dispatched package is lost. |
| E3 | `topic::notify` returns when a receiver throws, so later receivers are skipped (the guide says they are called). | Catch per receiver and continue. |
| E4 | Template `forward`/`dispatch` look up the carrier without `carrier_mtx` and always return `true`. | Look up under the lock; return `false` for a missing carrier. |
| E5 | `pkg_header::type_` is a `std::type_index` (needs RTTI, can't be serialized) [N8]. | Replace with `prime::type_token`. |
| E6 | History is appended in arrival order [N6]. | Insert in timestamp order (section 4.3). |
| E7 | `topic::notify` holds the topic mutex while calling receivers, so a receiver unbinding itself deadlocks. | Copy the receiver list under the lock; call outside it. |

## 3. Services (`prime_core`)

All three follow one pattern: an abstract class in `prime_core`, registered with a notification instance by `*_register` and removed by `*_unregister`, held by `std::shared_ptr` [5.1].

### 3.1 Timestamper [N12]

```cpp
class timestamper
{
public:
    virtual ~timestamper() = default;
    virtual uint64_t now_us() noexcept = 0;   // µs since the Unix epoch; any thread; cheap
};

class system_timestamper final : public timestamper { public: uint64_t now_us() noexcept override; };
```

The default is `system_timestamper`. The header's string timestamp is formatted from `now_us()` in today's format, so existing output is unchanged.

### 3.2 Transport [T1–T3, T7]

```cpp
class transport
{
public:
    virtual ~transport();

    // Prime calls these (from one thread at a time)
    virtual bool   send(const uint8_t* data, size_t len) noexcept = 0;  // one whole frame; must not block
    virtual size_t max_frame_size() const noexcept = 0;
    virtual bool   encrypted() const noexcept = 0;                      // reported in events
    virtual bool   ordered() const noexcept { return true; }            // frames from one sender in order

protected:
    // The application's transport calls these, from any thread
    void opened() noexcept;                                  // network up: discovery and sync start
    void closed() noexcept;                                  // network down: publishes queue
    void received(const uint8_t* data, size_t len) noexcept; // one whole frame arrived
    void error(int code, const std::string& what) noexcept;

private:
    std::shared_ptr<detail::transport_sink> sink_;   // set on register, cleared on unregister
    std::mutex sink_mutex_;
};
```

The protected calls forward to an internal sink. After `transport_unregister`, or if the notification instance is destroyed, the sink is gone and the calls do nothing, so a transport can never call into a dead store [I5]. `received` copies the bytes into a bounded queue and returns at once [F1]. If `send` returns `false`, the frame goes back to the offline queue.

### 3.3 Authenticator [A1, A2]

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
    explicit hmac_authenticator(const std::string& token,
                                size_t code_size = 16,
                                uint32_t pbkdf2_iterations = 200'000);
    ...
};
```

`hmac_authenticator` derives a 32-byte key once with PBKDF2-HMAC-SHA256 (fixed salt `"prime.hmac.v1"`), wipes its copy of the token, signs each frame with HMAC-SHA256 truncated to `code_size`, and compares codes in constant time. SHA-256, HMAC and PBKDF2 are written in `prime_crypto.h/.cpp` from FIPS 180-4, RFC 2104 and RFC 8018, with no dependencies [A2]. There is no encryption in Prime [A3].

## 4. Notification changes

### 4.1 Package header [N1, N2, N8]

```cpp
struct pkg_header
{
    // unchanged: empty, orig_del, dest_del, timestamp (string), topic, carrier, packet_size
    type_token  type = 0;          // replaces std::type_index type_
    uint64_t    timestamp_us = 0;  // from the timestamper; hybrid clock on shared carriers
    std::string origin;            // node id; empty = published here while not sharing
    uint64_t    run = 0;           // random per process start
    uint64_t    id  = 0;           // counter; (origin, run, id) unique across restarts
    std::map<std::string, std::string> meta;   // strings only; "prime." keys reserved
    uint8_t     flags = 0;         // late | removal | sync_reply
};
```

### 4.2 Carrier options [L2, L6, L7]

```cpp
struct carrier_options
{
    bool shared       = false;   // send to and accept from the network
    bool deliver_late = true;    // call receivers for packages older than the current value
    bool hlc          = true;    // hybrid logical clock when shared
};
```

`carrier_register(name)` keeps working and means a local carrier with the defaults.

### 4.3 History in timestamp order [N6, L6, N10]

Each topic's history stays a `std::list<package>`, sorted by `(timestamp_us, origin, run, id)`. Insertion searches from the back, so the usual case (newest) costs nothing extra.

- `history_last` is the newest entry; if that is a removal marker, it returns nothing.
- A package that sorts before the newest is **late**: it is inserted in place, gets the `late` flag, and receivers are called only if `deliver_late` is true.
- `topic_remove` publishes an empty package with the `removal` flag. A package older than the newest removal on its topic is treated as late, so it never brings the topic back.
- `history_limit` trims from the oldest end.

Locally published packages are always the newest, so local behaviour doesn't change.

### 4.4 Other changes

- **Publish with a header** [N4]: `forward(const package&)` and `dispatch(const package&)` use the header as given.
- **Delivery order** [N9]: on one carrier, packages are delivered in the order they reach it. `forward` reaches it at once and `dispatch` when the notification thread hands it over, so a `forward` can overtake earlier `dispatch` calls. Packages from the network always arrive through `dispatch`. History order is timestamp order either way. This rule goes into the guide and a test.

## 5. Inside sharing

### 5.1 Lifetime and threads [L3, I1, I5]

An internal `network_engine` is created on `transport_register` and destroyed on `transport_unregister` or with the notification instance. It runs one background thread, woken by its queues or by its next timer (timers use the registered timestamper). Transport callbacks only push to queues. `send` is called only from the engine thread. With `PRIME_NETWORKING=OFF`, the engine is a stub and `transport_register` returns `unavailable` [B2].

### 5.2 Sending

When a package is delivered on a shared carrier, an internal hook copies it to the outbound queue (skipped if it came from the network). The engine thread then:
1. holds it in the offline queue if the transport is closed or the carrier is still synchronising [L9, D6];
2. encodes it (section 6) — no codec, or too big for `max_frame_size()`: dropped with a `send_failed` event;
3. appends the authenticator's code, if any;
4. calls `send`.

Local publishes on a shared carrier are stamped by the hybrid clock: `t = max(timestamper.now_us(), latest_seen + 1)`, where `latest_seen` is the newest timestamp seen on that carrier, sent or received [L7].

### 5.3 Receiving [L4]

For each frame from `received`:
1. check the prefix (magic, version, encoding);
2. verify the code, if an authenticator is registered;
3. decode within the limits [S5];
4. drop if the origin is this node, or `(origin, run, id)` was already seen;
5. `prime.link` frames go to the protocol (section 7);
6. drop if the carrier isn't registered here as shared, or it is a sync reply for another node;
7. decode the payload by its wire name;
8. update the carrier's `latest_seen`, then `dispatch` the package with its original header.

Every drop raises a `dropped` event with its reason, except a node's own packages coming back, which are ignored silently. Nothing is sent back to the sender [P4].

### 5.4 Offline queue [L9]

Bounded (size in `network_config`). Holds frames while the transport is closed and a carrier's publishes until it is synchronised. Sent in order when possible; when full, the oldest is dropped with an event. Before any transport is registered, nothing is queued.

### 5.5 Events [L10]

`prime.status` is a local carrier registered when sharing starts. Payloads are `prime::value` maps.

| Topic | Payload |
| --- | --- |
| `transport_opened`, `transport_closed`, `transport_error` | `{encrypted, code, what}` |
| `suspended`, `resumed` | `{}` |
| `discovery_started`, `discovery_finished` | `{peers}` |
| `peer_joined`, `peer_left`, `peer_dropped` | `{node, start}` |
| `sync_started`, `sync_finished` | `{carrier, from, received}` |
| `dropped` | `{reason, carrier}`: `bad_prefix`, `auth_failed`, `decode_failed`, `limit_exceeded`, `duplicate`, `not_shared`, `no_codec`, `unknown_encoding` |
| `send_failed` | `{reason, carrier, topic}`: `no_codec`, `too_large` |
| `offline_queue_full` | `{dropped}` |

### 5.6 Configuration [I4]

```cpp
struct network_config
{
    std::string node_id;                   // empty = random each start [L1]
    uint8_t  encoding           = 1;       // 1 = CBOR, 2 = JSON [S10]
    limits   decode_limits;                // [S5]
    size_t   queue_size         = 10'000;  // inbound, outbound and offline, each [F1]
    uint64_t discovery_window_us = 500'000;
    uint64_t heartbeat_us        = 1'000'000;
    uint64_t peer_timeout_us     = 5'000'000;
    uint64_t sync_timeout_us     = 5'000'000;
    uint64_t dedupe_retention_us = 600'000'000;
};
```

`network_configure` is called before `transport_register`; it rejects an invalid configuration (for example `peer_timeout_us <= heartbeat_us`) without applying it. All sharing calls return a `net_result` enum and never throw [I2].

## 6. On the wire

### 6.1 `prime::value` [S2]

A tree value in `prime_core`: null, bool, int64, double, string, bytes, array, or map with sorted string keys. It has throwing and non-throwing accessors and `operator[]` for building maps. It converts to and from CBOR and JSON [S6].

- **CBOR** [S10, S7]: RFC 8949 deterministic encoding (shortest forms, sorted keys, definite lengths).
- **JSON** [S10]: lossless rules: integers beyond ±2^53 as `"#i:<digits>"`, bytes as `{"$b":"<base64>"}`, reals always written with `.` or an exponent, sorted keys.
- Decoders never throw. They enforce `limits` (depth, string length, item count, total size) and return nothing on bad input [S4, S5].

### 6.2 Payload codecs [S1]

A registry in `prime_core` maps each payload type to a stable wire name and back:

```cpp
codec_registry::instance().add<Move>("game.move", /*version*/ 1,
    [](const Move& m) { value v; v["x"] = m.x; v["y"] = m.y; return v; },
    [](const value& v, uint32_t) -> std::optional<Move> { … });
```

It is looked up by `type_token` when sending and by wire name when receiving, because type tokens are not stable between builds. Built-in codecs cover empty payloads, `bool`, the fixed-width integers, `float`, `double`, `std::string`, `std::vector<uint8_t>` and `prime::value`. Registering a type or wire name twice is refused.

### 6.3 Frame [S3]

```
"PR" | version (1 byte) | encoding (1 byte) | envelope | authentication code (if any)
```

The envelope is a `prime::value` map: `o` origin, `r` run, `i` id (8-byte bytes each for run and id), `t` timestamp, `c` carrier, `p` topic, `f` flags, `m` meta, `w` wire name, `v` codec version, `d` payload, and `to` for addressed `prime.link` messages and sync replies. Unknown keys are ignored. The code covers everything before it.

## 7. The `prime.link` protocol [D1–D11]

An internal shared carrier. Payloads are `prime::value` maps.

| Topic | From | Payload |
| --- | --- | --- |
| `discover` | a store starting or reconnecting | `{node, start}` |
| `discover_reply` | every store hearing it | `{node, start}`, addressed to the requester |
| `heartbeat` | every store, every `heartbeat_us` | `{node, start}` |
| `leave` | a store stopping or suspending | `{node}` |
| `sync_request` | a shared carrier needing values | `{carrier, since}`, addressed to a peer |
| `sync_not_shared` | a peer without that carrier | `{carrier}`, addressed to the requester |
| `sync_complete` | the peer, after its replies | `{carrier, count}`, addressed to the requester |

**Discovery and presence** (per store): on `opened()` or resume, send `discover` and wait `discovery_window_us`, collecting peers from replies and heartbeats. Then start every shared carrier's sync. Peers not heard from within `peer_timeout_us` are dropped; `leave` removes a peer at once. Carriers are never announced.

**Synchronisation** (per carrier):

```
since = newest timestamp held on the carrier (0 if none)
for each peer in order of (start time, node id):          // oldest first = source of truth
    send sync_request{carrier, since} to peer
    wait for sync_complete, sync_not_shared, timeout, or the peer leaving
    if sync_complete: done
done (with nothing, if no peer shares the carrier)
then: flush the carrier's queued publishes; event sync_finished
```

A peer serving a request sends, for each topic, its current value and any removal marker newer than `since`, as normal packages on that carrier with their original headers, flagged `sync_reply` and addressed to the requester; then `sync_complete`. A carrier registered as shared later syncs on its own. On reconnect or resume, discovery and sync run again from the newest held timestamps. Sync is one way; the limit is documented [D11].

## 8. Loopback transport [T5]

`loopback_hub` connects any number of stores in one process: every frame one sends reaches all the others. For tests it can add latency, drop, duplicate and reorder frames, disconnect and reconnect a store, and run in a deterministic mode where frames move only when the test calls `deliver_all()`. It is written the way an application would write its own transport.

## 9. Build [B1, B2]

- `prime_core` gains: `prime_services`, `prime_crypto`, `prime_hmac_authenticator`, `prime_value`, `prime_cbor`, `prime_json`, `prime_codec`.
- `prime_notification` gains: `prime_network` (public types), `prime_network_engine`, `prime_frame`, `prime_loopback`.
- CMake option `PRIME_NETWORKING` (ON by default); OFF swaps the engine for a stub.

## 10. Requirements traceability

| Requirements | Design |
| --- | --- |
| P1–P10, 5.1 | §1, §3, §5.1 |
| N1, N2, N8 | §4.1 |
| N4, N9 | §4.4 |
| N6, N10, L6 | §4.3 |
| N12 | §3.1 |
| S1 | §6.2 |
| S2–S7, S10 | §6.1, §6.3 |
| L1, I4 | §5.6 |
| L2, L7 | §4.2, §5.2 |
| L3, L11 | §1, §5.1, §7 |
| L4, L5 | §5.3, §4.4 |
| L8, D1–D11 | §7 |
| L9 | §5.4 |
| L10, O1 | §5.5 |
| A1–A3 | §3.3, §3.2 |
| A4 | user guide (plan phase 7) |
| F1 | §3.2, §5.4, §5.6 |
| T1–T3, T7 | §3.2 |
| T5 | §8 |
| I1, I5 | §5.1, §3.2 |
| I2, I3 | §5.6, §3 |
| I6 | §6.3 (format version) |
| B1–B4, V1, V3, V5 | implementation plan |
