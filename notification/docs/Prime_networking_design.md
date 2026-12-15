# Prime networking: design

Draft for review · Dec 14, 2026

This design meets `Prime_networking_requirements.md` (revision 7). Requirement ids in brackets, such as [N6], point to that document. Section 15 maps every requirement to the part of this design that meets it. `Prime_networking_implementation_plan.md` turns this design into ordered work.

---

## 1. Overview

Sharing lets packages published on chosen carriers appear in the stores of other applications. The design keeps to five ideas.

1. **Pluggable services, registered alike.** Time, transport and authentication are abstract classes in `prime_core`. An application registers its own with a notification instance through matching `*_register` and `*_unregister` calls. Registering a transport is what turns sharing on.
2. **Sharing lives inside `prime_notification`, dormant until used.** An internal network engine is created on the first `transport_register` and destroyed when the last transport is unregistered. Until then, nothing new runs.
3. **Carriers decide what is shared.** `carrier_register` takes options; `shared` is one of them.
4. **Everything on the wire is a `prime::value`.** The frame envelope and Prime's own protocol messages are built as `prime::value` trees and encoded as CBOR or JSON. Application payloads go through per-type codecs.
5. **History is ordered by timestamp.** Every store keeps the same order for the same packages, so current values converge without a coordinator.

```
 Application
   │  bind / forward / dispatch / history_*          transport_register(my_transport)
   ▼                                                  authenticator_register(my_auth)
 ┌──────────────────────── prime_notification ───────────────────────────────┐
 │ notification ── carriers (local | shared) ── topics ── history (by time)   │
 │        │                     ▲ tap (shared carriers)                      │
 │        ▼                     │                                            │
 │ network engine (created on first transport_register)                      │
 │   outbound: package → envelope → encoding → [auth code] → transport.send  │
 │   inbound:  transport.received → limits → [auth] → decode → checks → carrier│
 │   prime.link protocol: discovery, sync, heartbeat, leave                  │
 │   prime.status events (local only)                                        │
 └───────────────────────────────────────────────────────────────────────────┘
 ┌──────────────────────────── prime_core ───────────────────────────────────┐
 │ any · value · json · cbor · codec registry · sha256/hmac/pbkdf2           │
 │ timestamper · transport · authenticator · hmac_authenticator              │
 └───────────────────────────────────────────────────────────────────────────┘
 Application's transport (TLS, WebSocket, relay, broadcast…) — owned by the app
```

## 2. Existing issues to fix first

Reading the current code found problems that sharing would expose. They are fixed before new work (plan phase 0).

| # | Where | Problem | Fix |
| --- | --- | --- | --- |
| E1 | `prime_notification.h` | Includes `<format>`, a C++20 header, though Prime targets C++17. It is unused. | Remove the include. |
| E2 | `notification::thread_entry` | `dispatch_queue.front()` removes the package, but if `try_to_lock` on the carrier mutex fails, the code sleeps and moves on, so the package is **lost**. Any `bind` or `carrier_register` running at the same time can drop dispatched packages. | Take the lock blocking (or retry the same package) so no package is lost. |
| E3 | `topic::notify` | When a receiver throws, `notify` returns, so **later receivers are not called**. The user guide says the next receiver is called normally. | Catch per receiver and continue; report through [N11]. |
| E4 | Template `forward` / `dispatch` | Looks up the carrier without holding `carrier_mtx`, racing with `carrier_unregister`; always returns `true`. | Look up under the lock; return `false` when the carrier is missing, as the non-template overloads do. |
| E5 | `pkg_header::type_` | `std::type_index` needs RTTI and can't be serialized [N8]. | Replace with `prime::type_token`. |
| E6 | `carrier::forward` and dispatch thread | History is appended in arrival order [N6]. | Insert by timestamp order (section 5.4). |
| E7 | `topic::notify` | Holds the topic mutex while calling receivers, so a receiver that unbinds itself on the same topic deadlocks. | Copy the receiver list under the lock, call outside it (same snapshot approach the carrier already uses for history). |

## 3. Pluggable services (`prime_core`)

All service interfaces are in `prime_core`, in `prime_services.h`. Every method is `noexcept` where Prime calls it, and services are held by `std::shared_ptr` [5.1].

### 3.1 Timestamper [N12]

```cpp
class timestamper
{
public:
    virtual ~timestamper() = default;
    /// Microseconds since the Unix epoch. Any thread; must not throw; called for every package.
    virtual uint64_t now_us() noexcept = 0;
};

class system_timestamper final : public timestamper
{
public:
    uint64_t now_us() noexcept override;   // std::chrono::system_clock, as notification uses today
};
```

`notification` holds a `std::shared_ptr<timestamper>`, read through an atomic shared-pointer load so it can be swapped while running. The string `timestamp` in the header is formatted from `now_us()` with the same `"%Y-%m-%d %H:%M:%S.mmm"` format as today, so existing output is unchanged. The static `notification::timestamp()` keeps its signature and uses the system timestamper.

### 3.2 Transport [T1–T3]

```cpp
class transport
{
public:
    virtual ~transport();

    // ---- Prime calls these ----
    /// Send one whole frame. Must not block; queue internally if needed.
    /// Return false if the frame could not be accepted (Prime keeps it in the offline queue).
    virtual bool   send(const uint8_t* data, size_t len) noexcept = 0;
    /// Largest frame the transport accepts in one send. Bigger payloads are chunked [F2].
    virtual size_t max_frame_size() const noexcept = 0;
    /// Whether frames are encrypted on the wire. Reported in events and metrics only [A3].
    virtual bool   encrypted() const noexcept = 0;
    /// Whether frames from one sender arrive whole and in order [T7]. Default true.
    virtual bool   ordered() const noexcept { return true; }

protected:
    // ---- The application's transport calls these, from any thread ----
    void opened() noexcept;
    void closed() noexcept;
    void received(const uint8_t* data, size_t len) noexcept;
    void error(int code, const std::string& what) noexcept;

private:
    friend class detail::transport_access;
    std::shared_ptr<detail::transport_sink> sink_;   // set by notification on register, cleared on unregister
    std::mutex sink_mutex_;
};
```

`detail::transport_sink` is an internal interface the network engine implements. On `transport_register`, notification gives the transport a sink. The protected calls lock `sink_mutex_`, copy the `shared_ptr`, and forward; if the sink is gone (unregistered, or the notification instance destroyed) they do nothing [I5]. `received` copies the bytes into the engine's bounded inbound queue and returns at once [T3, F1].

### 3.3 Authenticator [A1]

```cpp
class authenticator
{
public:
    virtual ~authenticator() = default;
    /// Bytes appended to every frame.
    virtual size_t code_size() const noexcept = 0;
    /// Write code_size() bytes for the frame into code. Return false to refuse sending.
    virtual bool sign(const uint8_t* frame, size_t len, uint8_t* code) noexcept = 0;
    /// Check the code. frame_time_us is the frame's header timestamp, for freshness checks.
    virtual bool verify(const uint8_t* frame, size_t len, const uint8_t* code,
                        uint64_t frame_time_us) noexcept = 0;
};
```

### 3.4 HMAC authenticator [A2]

```cpp
struct hmac_options
{
    size_t   code_size          = 16;        // truncated HMAC-SHA256, 8..32
    uint32_t pbkdf2_iterations  = 200'000;   // key derivation cost, once at construction
    std::string salt            = "prime.hmac.v1";
    uint64_t freshness_window_us = 0;        // 0 = off; otherwise frames older than this are rejected
    std::string previous_token;              // accepted until previous_until_us
    uint64_t previous_until_us   = 0;
};

class hmac_authenticator final : public authenticator
{
public:
    explicit hmac_authenticator(const std::string& token, hmac_options opt = {},
                                std::shared_ptr<timestamper> clock = nullptr);
    ...
};
```

- The key is `PBKDF2-HMAC-SHA256(token, salt, iterations, 32 bytes)`, computed once. The token string is then wiped from memory.
- `sign` writes the first `code_size` bytes of `HMAC-SHA256(key, frame)`.
- `verify` compares in constant time, tries the previous key during a change-over, and applies the freshness window using the supplied clock.

### 3.5 Hashing [A1, A2]

`prime_crypto.h` / `.cpp` in `prime_core` provide `sha256`, `hmac_sha256` and `pbkdf2_hmac_sha256`, written from FIPS 180-4, RFC 2104 and RFC 8018 with no dependencies. They are only used for authentication; Prime contains no encryption [A3].

## 4. Values and encodings (`prime_core`)

### 4.1 `prime::value` [S2]

```cpp
class value
{
public:
    enum class kind : uint8_t { null, boolean, integer, real, string, bytes, array, map };
    using array_t = std::vector<value>;
    using map_t   = std::map<std::string, value>;          // sorted keys → deterministic encoding [S7]
    using bytes_t = std::vector<uint8_t>;

    value();                                                // null
    value(bool); value(int64_t); value(int); value(uint32_t); value(double);
    value(std::string); value(const char*); value(bytes_t); value(array_t); value(map_t);

    kind type() const noexcept;
    bool is_null() const noexcept; ...                      // is_bool, is_int, ...

    // throwing accessors
    bool as_bool() const; int64_t as_int() const; double as_real() const;
    const std::string& as_string() const; const bytes_t& as_bytes() const;
    const array_t& as_array() const; const map_t& as_map() const;

    // non-throwing accessors
    std::optional<int64_t> get_int() const noexcept; ...    // one per kind
    const value* find(const std::string& key) const noexcept;
    value& operator[](const std::string& key);              // creates map entry
    value& operator[](size_t index);

    bool operator==(const value&) const noexcept;
private:
    std::variant<std::monostate, bool, int64_t, double, std::string, bytes_t, array_t, map_t> v_;
};
```

Unsigned 64-bit numbers that don't fit `int64_t` (package ids, run ids) are stored in the envelope as 8-byte big-endian `bytes` so nothing is lost in JSON or CBOR.

### 4.2 JSON and CBOR [S6, S10]

```cpp
namespace json { std::string encode(const value&); std::optional<value> decode(std::string_view, const limits&, std::string* err = nullptr); }
namespace cbor { void encode(const value&, std::vector<uint8_t>& out); std::optional<value> decode(const uint8_t*, size_t, const limits&, std::string* err = nullptr); }

struct limits                               // [S5]
{
    size_t max_depth      = 32;
    size_t max_string     = 1 << 20;
    size_t max_items      = 1 << 16;        // per array or map
    size_t max_total      = 16 << 20;       // whole input
};
```

- **CBOR** uses RFC 8949 core deterministic encoding: shortest integer forms, definite lengths, map keys in bytewise order of their encoded form. Doubles are written as float64 (shortest-float reduction is not needed for determinism within Prime).
- **JSON** follows the lossless rules of [S10]: integers outside ±2^53 are written as strings with a `"#i:"` prefix; bytes as `{"$b":"<base64>"}`; reals always contain `.` or an exponent so `17.0` stays a real; keys are written sorted.
- Decoders never throw; they return `std::nullopt` and an error string when input is malformed or breaks a limit.

### 4.3 Frame encodings [S10]

```cpp
class frame_encoding
{
public:
    virtual ~frame_encoding() = default;
    virtual uint8_t id() const noexcept = 0;               // 1 = CBOR, 2 = JSON, 128–255 = application
    virtual bool encode(const value& envelope, std::vector<uint8_t>& out) noexcept = 0;
    virtual std::optional<value> decode(const uint8_t*, size_t, const limits&) noexcept = 0;
};
```

CBOR (id 1) and JSON (id 2) are built in. Applications add their own with `notification::encoding_register(std::shared_ptr<frame_encoding>)`. The sending encoding is chosen in `network_config` (default CBOR). Receivers decode any registered encoding [S10].

### 4.4 Payload codec registry [S1, S4, S8]

```cpp
struct codec
{
    std::string wire_name;      // stable across builds, e.g. "prime.string", "game.move"
    uint32_t    version = 1;
    std::function<bool(const prime::any&, value& out)>                 encode;
    std::function<bool(const value& in, uint32_t version, prime::any& out)> decode;
};

class codec_registry
{
public:
    static codec_registry& instance();
    template <typename T> bool add(std::string wire_name, uint32_t version,
                                   std::function<value(const T&)> enc,
                                   std::function<std::optional<T>(const value&, uint32_t)> dec);
    const codec* find(type_token) const noexcept;
    const codec* find(const std::string& wire_name) const noexcept;
};
```

- Keyed both ways: by `type_token` for sending, and by `wire_name` for receiving, because `type_token` is not stable across builds or compilers (noted in `prime_any.h`).
- Duplicate type or wire name: `add` returns `false` and nothing changes.
- Codecs encode to a `prime::value`, which the frame encoding then serializes, so one codec works for CBOR and JSON alike.
- Built-ins: empty, `bool`, `int8_t`…`uint64_t`, `float`, `double`, `std::string`, `std::vector<uint8_t>` ("prime.bytes") and `prime::value` ("prime.value").
- Registration is thread-safe; lookups take a shared lock.

## 5. Notification changes

### 5.1 Package header [N1, N2, N8]

```cpp
struct pkg_header
{
    // existing
    bool        empty = true;
    delivery    orig_del, dest_del;
    std::string timestamp;            // formatted from timestamp_us
    std::string topic, carrier;
    size_t      packet_size = 0;

    // changed
    type_token  type = 0;             // replaces std::type_index type_ [E5]

    // new
    uint64_t    timestamp_us = 0;     // from the timestamper, HLC applied on shared carriers
    std::string origin;               // node id; empty = published in this process
    uint64_t    run = 0;              // random per process start
    uint64_t    id  = 0;              // counter per run; (origin, run, id) is unique [N1]
    std::map<std::string, std::string> meta;   // strings only; "prime." reserved [N2]
    uint8_t     flags = 0;            // pkg_flag::late | removal | ephemeral | sync_reply
};
```

A `header_type_name()` helper is kept for code that printed the old `type_index`. The `id` counter is a process-wide `std::atomic<uint64_t>`; `run` is drawn from `std::random_device` at start-up. Locally published packages get `origin` filled only when sharing is active, so local behaviour and output stay as today.

### 5.2 Carrier options [L2, N5, L6, L7, L12]

```cpp
struct carrier_options
{
    bool   shared        = false;   // send to and accept from the network [L2]
    bool   polled        = false;   // no thread; application calls pump() [N5]
    bool   deliver_late  = true;    // call receivers for packages older than current [L6]
    bool   hlc           = true;    // hybrid logical clock on this carrier when shared [L7]
    std::vector<std::string> ephemeral_prefixes;   // topics shared but never stored [L12]
};

bool carrier_register(const std::string& car);                          // unchanged: local, threaded
bool carrier_register(const std::string& car, const carrier_options&);
size_t pump(const std::string& car, size_t max = SIZE_MAX);             // polled carriers [N5]
```

Options are fixed at registration. A polled carrier has no thread; `dispatch` queues into the carrier and `pump` delivers up to `max` packages on the caller's thread.

### 5.3 Publish with an existing header [N4]

```cpp
bool forward (const package& pkg);    // header used as is: origin, id, timestamp not reassigned
bool dispatch(const package& pkg);
```

### 5.4 History by timestamp [N6, N7, L6, N10]

Each topic's history stays a `std::list<package>`, now kept sorted by the key `(timestamp_us, origin, run, id)`. Insertion walks back from the end, so the common case (newest) is O(1). Then:

- **Current value:** `history_last` returns the back of the list, skipping nothing; if the back is a removal marker, it returns `std::nullopt` [N10].
- **Late arrival:** a package whose key sorts before the current back is late. It is inserted in place and gets `pkg_flag::late`. Receivers are called only if the carrier's `deliver_late` is true [L6].
- **Removal marker:** `topic_remove(car, top)` publishes an empty package with `pkg_flag::removal`. An incoming package older than the newest removal on its topic is stored but treated as late, so it never revives the topic [N10].
- **Trimming:** `history_limit` removes from the front (oldest) [N6].
- **Queries:** `history_since(car, top, us)` and `history_since(car, us)` return copies; the carrier-wide form merges topics by key [N7].

Locally published packages always have the newest timestamp (the HLC guarantees it on shared carriers), so local behaviour is unchanged.

### 5.5 Carrier tap [N3]

```cpp
binding_id tap(const std::string& car, const std::string& prefix, handle<topic_signature>&& h);
void untap(const std::string& car, binding_id& id);
```

Taps are stored per carrier as `(prefix, callback, id)` and are called after topic receivers for every delivered package whose topic starts with `prefix` (empty prefix = all). They take part in `unbind_all` and tracked receivers like bindings. The network engine uses an internal tap on each shared carrier; it only copies the package into the outbound queue, so it never blocks or re-enters the carrier.

### 5.6 Delivery order [N9]

The rule, written into the user guide and tested: on one carrier, packages are delivered in the order they reach the carrier. `forward` reaches the carrier at once; `dispatch` reaches it when the notification thread hands it over. So a `forward` can overtake earlier `dispatch` calls. Packages received from the network always go through `dispatch` (or the polled queue), so they keep their arrival order among themselves. History order is the timestamp order of section 5.4 regardless of delivery order.

### 5.7 Receiver errors [N11]

`notification::error_reporting(bool)`, off by default. When on, an exception from a receiver is published on the local carrier `prime.status`, topic `receiver_error`, with a `prime::value` map `{carrier, topic, what}`.

### 5.8 Export and import [N13]

```cpp
bool history_export(const std::string& car, std::ostream& out, uint8_t encoding_id = 1);
bool history_import(const std::string& car, std::istream& in);
```

The stream starts with `"PRIMEHX"`, a format version byte and the encoding id, then one length-prefixed envelope per package, oldest first. Import decodes each through the codec registry and inserts with N4 semantics, so origins, ids, timestamps and flags are restored exactly. No authenticator secret is ever written.

## 6. Service registration on `notification` [5.1, L3]

```cpp
// time
void timestamper_register(std::shared_ptr<timestamper>);
void timestamper_unregister();                               // back to system clock

// sharing
net_result transport_register(std::shared_ptr<transport>);   // first one starts sharing
net_result transport_unregister(const std::shared_ptr<transport>&);   // last one stops it
net_result authenticator_register(std::shared_ptr<authenticator>);
void       authenticator_unregister();
net_result encoding_register(std::shared_ptr<frame_encoding>);
net_result network_configure(const network_config&);         // before the first transport
size_t     network_poll(size_t max = SIZE_MAX);              // when network_config.polled
std::vector<peer_info> peer_list() const;
void network_suspend();
void network_resume();
```

`net_result` is an enum (`ok`, `unavailable`, `invalid_config`, `already_registered`, `not_registered`, `busy`); no sharing call throws [I2]. With `PRIME_NETWORKING=OFF`, every sharing call returns `unavailable` [B2].

## 7. Network engine (internal)

`detail::network_engine` is owned by `notification` through a `std::unique_ptr`, created on the first `transport_register` and destroyed after the last `transport_unregister` or in the notification destructor.

### 7.1 Parts

| Part | Contents |
| --- | --- |
| Identity | `node_id` (from config, or 128-bit random as 32 hex chars), `run`, `start_time_us` |
| Transports | registered transports, each with its sink and its state (open / closed) |
| Outbound queue | bounded; packages from shared-carrier taps waiting to be encoded and sent [F1] |
| Offline queue | bounded; frames held while no transport is open, or while their carrier is synchronising; optional merge per topic; drop oldest when full [L9] |
| Inbound queue | bounded; raw frames from `received` [F1] |
| Duplicate set | `(origin, run, id)` → last-seen time; entries older than `dedupe_retention` are pruned [L4, F3] |
| HLC state | per shared carrier: latest timestamp seen [L7] |
| Peer table | node id → start time, last heard, state [D7] |
| Carrier sync table | per shared carrier: state (waiting, syncing, synced), current target peer, newest timestamp held [D6] |
| Reassembly | chunked payloads by `(origin, run, id)`, discarded after `chunk_timeout` [F2] |
| Timers | discovery window, heartbeat, peer timeout, sync timeout — all driven by the timestamper |

### 7.2 Threading [I1, T3]

- **Threaded (default):** one engine thread waits on a condition variable with a timeout equal to the next timer. It drains the inbound and outbound queues and runs timers.
- **Polled (`network_config.polled = true`):** no engine thread. `network_poll()` does one round of the same work on the caller's thread. Combined with polled carriers, all of Prime runs on one application thread.
- Transports may call `received`, `opened`, `closed` and `error` from any thread; these only push to queues and wake the engine.
- The engine calls `transport::send` from its own thread (or the polling thread) only, so a transport sees one sender at a time.

### 7.3 Sending a package (outbound)

1. A package is delivered on a shared carrier. The internal tap copies it to the outbound queue unless it came from the network or is a sync reply for someone else.
2. The engine skips it if no transport is open or the carrier isn't synchronised; it goes to the offline queue instead [L9, D6].
3. It finds the payload codec by `type_token`. No codec: drop, event `send_failed{reason: no_codec}` [S4].
4. It builds the envelope `value` (section 8.2) and encodes it with the configured encoding.
5. If the frame is bigger than the smallest `max_frame_size()` of open transports, it splits it into chunk frames [F2].
6. It appends the authenticator's code, if one is registered [A1].
7. It calls `send` on every open transport. A transport that returns `false` gets the frame put back in the offline queue for that transport.

### 7.4 HLC stamping [L7]

When a package is published locally on a shared carrier with `hlc = true`, notification asks the engine for its timestamp instead of using the timestamper directly:

```
t = timestamper.now_us()
t = max(t, carrier.latest_seen_us + 1)
carrier.latest_seen_us = t
```

On every accepted incoming package: `carrier.latest_seen_us = max(carrier.latest_seen_us, pkg.timestamp_us)`.

### 7.5 Receiving a frame (inbound) [L4]

1. Check the prefix: magic `"PR"`, supported format version, known encoding id. Otherwise drop, event `dropped{reason}`.
2. If an authenticator is registered, split off `code_size()` bytes and verify. Failure: drop, `dropped{auth_failed}`.
3. Decode the envelope under the configured limits [S5].
4. Chunk: add to reassembly; continue only when complete.
5. Origin is this node: drop silently.
6. `(origin, run, id)` already seen: drop, count as duplicate.
7. Carrier `prime.link`: hand to the protocol (section 9).
8. Carrier not registered here as shared: drop, `dropped{not_shared}`.
9. Sync reply addressed to another node: drop silently.
10. Decode the payload through the codec registry by wire name. Unknown: drop, `dropped{no_codec}`.
11. Update HLC state, then `dispatch` (or queue to a polled carrier) with the original header [N4]. Timestamp ordering and the `late` flag are applied by the carrier (section 5.4).

### 7.6 Events on `prime.status` [L10, O1]

`prime.status` is a local carrier registered automatically when sharing starts; it is never shared. Each event is a package whose payload is a `prime::value` map.

| Topic | Payload |
| --- | --- |
| `transport_opened`, `transport_closed`, `transport_error` | `{transport, encrypted, code, what}` |
| `suspended`, `resumed` | `{}` |
| `discovery_started`, `discovery_finished` | `{peers}` |
| `peer_joined`, `peer_left`, `peer_dropped` | `{node, start_time}` |
| `sync_started`, `sync_finished` | `{carrier, from, received}` |
| `dropped` | `{reason, carrier, origin}` — reasons: `bad_prefix`, `auth_failed`, `decode_failed`, `limit_exceeded`, `not_shared`, `no_codec`, `unknown_encoding` |
| `send_failed` | `{reason, carrier, topic}` |
| `offline_queue_full` | `{dropped}` |
| `receiver_error` | `{carrier, topic, what}` (when enabled, N11) |

No event contains an authenticator secret [A2].

### 7.7 Configuration [I4]

```cpp
struct network_config
{
    std::string node_id;                       // empty = random per start [L1]
    uint8_t  encoding_id            = 1;       // CBOR
    bool     polled                 = false;
    limits   decode_limits;                    // [S5]
    size_t   outbound_queue         = 10'000;
    size_t   inbound_queue          = 10'000;
    size_t   offline_queue          = 10'000;
    bool     offline_merge_per_topic = false;
    uint64_t discovery_window_us    = 500'000;
    uint64_t heartbeat_interval_us  = 1'000'000;
    uint64_t peer_timeout_us        = 5'000'000;
    uint64_t sync_timeout_us        = 5'000'000;
    uint64_t dedupe_retention_us    = 600'000'000;
    uint64_t chunk_timeout_us       = 30'000'000;
    size_t   memory_limit_bytes     = 64 << 20;  // across queues and reassembly [F3]
    std::function<void(int level, const std::string& category,
                       const std::string& message)> log;   // optional diagnostic hook [O3]; never given secrets
};
```

`network_configure` validates and returns `invalid_config` without applying anything if, for example, `peer_timeout_us <= heartbeat_interval_us` [I4].

### 7.8 Metrics [O2]

`network_metrics metrics() const;` returns counters per carrier and per transport: packages and bytes sent and received, drops by reason, late arrivals, duplicates, queue depths and memory use. Counters are relaxed atomics.

## 8. Frame format [S3]

### 8.1 Layout

```
offset  size  field
0       2     magic "PR"
2       1     format version (1)
3       1     encoding id (1 = CBOR, 2 = JSON, 128–255 application)
4       n     envelope, encoded by that encoding
4+n     k     authentication code (k = authenticator code_size(), 0 if none)
```

The authentication code covers bytes `0 … 4+n-1`. The receiver knows `k` from its own authenticator, so the code needs no length field.

### 8.2 Envelope

The envelope is a `prime::value` map with short keys. Unknown keys are ignored [S3].

| Key | Type | Meaning |
| --- | --- | --- |
| `o` | string | origin node id |
| `r` | bytes(8) | run |
| `i` | bytes(8) | package id |
| `t` | int | timestamp in µs |
| `c` | string | carrier |
| `p` | string | topic |
| `f` | int | flags |
| `m` | map | metadata (string values) |
| `w` | string | payload wire name (absent = empty payload) |
| `v` | int | codec version |
| `d` | value | payload, as produced by the codec |
| `k` | map | chunk info `{n: index, of: count}`; `d` then holds a bytes slice of the CBOR-encoded payload |
| `to` | string | addressed node, for `prime.link` requests and sync replies |

## 9. The `prime.link` protocol [D1–D11]

`prime.link` is an internal shared carrier. Its packages carry `prime::value` payloads with the codec `prime.value`. Topics:

| Topic | Sent by | Payload |
| --- | --- | --- |
| `discover` | starting store | `{node, start}` |
| `discover_reply` | every store hearing `discover` | `{node, start}`; envelope `to` = requester |
| `heartbeat` | every store, every interval | `{node, start}` |
| `leave` | a store stopping or suspending | `{node}` |
| `sync_request` | a carrier needing values | `{carrier, since}`; `to` = target peer |
| `sync_not_shared` | target that doesn't share the carrier | `{carrier}`; `to` = requester |
| `sync_complete` | target, after its replies | `{carrier, count}`; `to` = requester |

### 9.1 Discovery [D4, D7, D8]

```
on first transport opened (or resume):
    state = discovering; send discover; start discovery_window timer
on discover from X:          add/refresh X in peers; send discover_reply to X
on discover_reply / heartbeat from X: add/refresh X in peers (event peer_joined if new)
on discovery_window expiry:  state = ready; event discovery_finished; start every shared carrier's sync
on heartbeat timer:          send heartbeat; mark peers not heard within peer_timeout as dropped
on leave from X:             remove X; event peer_left
```

Presence is per store only. Carriers are never announced [D3].

### 9.2 Source of truth [D5]

Peers sorted by `(start_time, node_id)`. The source of truth for a carrier is the first peer in that order that hasn't answered `sync_not_shared` for it.

### 9.3 Carrier synchronisation [D6, D9, D10]

```
start_sync(carrier):
    since = newest timestamp_us held on carrier (0 if none)
    candidates = peers in (start_time, node_id) order
    next_candidate()

next_candidate():
    if none left: state = synced; flush carrier's offline queue; event sync_finished
    else target = pop; send sync_request{carrier, since} to target; start sync_timeout

on sync_not_shared from target, on sync_timeout, or target dropped/left:  next_candidate()
on sync_complete from target:  state = synced; flush offline queue; event sync_finished

serving a sync_request{carrier, since} from Y:
    if carrier not shared here: send sync_not_shared to Y
    else for each topic: send history_last (and removal markers) with timestamp_us > since
         as packages on that carrier, flag sync_reply, envelope to = Y, original headers
         then send sync_complete{count} to Y
```

- A carrier registered as shared after discovery starts its own sync straight away [D6].
- On reconnect or resume the store discovers again and every shared carrier syncs again with its newest timestamp as `since` [D9].
- Ephemeral topics are skipped [L12].
- While a carrier is not synced, its own shared publishes are delivered locally and held in the offline queue [D6].
- One-way only; the limit is documented [D11].

### 9.4 Suspend and resume [L11]

`network_suspend()` sends `leave`, stops timers and stops sending (frames go to the offline queue). `network_resume()` restarts discovery as in 9.1.

## 10. Ready-made transports

### 10.1 Loopback with fault injection [T5]

```cpp
class loopback_hub                         // in-process "network"
{
public:
    std::shared_ptr<transport> connect();  // one transport per store
    struct faults { uint64_t latency_us = 0; double drop = 0, duplicate = 0, reorder = 0; };
    void set_faults(faults);
    void disconnect(transport&);  void reconnect(transport&);
    void deliver_all();                    // deterministic mode for tests
};
```

Every frame sent by one connected transport is delivered to all the others. In deterministic mode nothing moves until `deliver_all()`, so tests control timing exactly.

### 10.2 Reference TCP relay [T6]

A separate target, `prime_transport_tcp`, with `tcp_relay_server` (accepts clients and forwards every frame to every other client) and `tcp_client_transport`. Frames are length-prefixed (4 bytes, big-endian). It uses POSIX sockets or Winsock, so it is kept out of the libraries [P6]. It is written exactly as an application would write its own transport.

## 11. Build [B1, B2]

- New `prime_core` sources: `prime_services.h/.cpp`, `prime_value.h/.cpp`, `prime_json.h/.cpp`, `prime_cbor.h/.cpp`, `prime_codec.h/.cpp`, `prime_crypto.h/.cpp`, `prime_hmac_authenticator.h/.cpp`.
- New `prime_notification` sources: `prime_network.h` (public types), `prime_network_engine.h/.cpp`, `prime_frame.h/.cpp`, `prime_loopback.h/.cpp`.
- CMake option `PRIME_NETWORKING` (ON by default). When OFF, `prime_network_engine.cpp` is replaced by a stub returning `unavailable`.
- CMake option `PRIME_TRANSPORT_TCP` (OFF by default) builds `prime_transport_tcp` and its example.
- Catch2 test executables per library, as today: `prime_core_unit_tests` gains the new core tests; `prime_notification_unit_tests` gains the new notification and network tests.

## 12. Performance [B3, B4]

- Local paths gain only: one atomic load of the timestamper, an id increment, and sorted insertion (O(1) when newest). No shared carrier means no tap and no engine. B4's 2% budget is checked with the existing performance app.
- Sharing: one `value` build and CBOR encode per package, one HMAC if registered. Expected well under 50 µs per small package on a desktop, against the target of 10,000 a second [B3]. Measured by the new network performance example.

## 13. Error handling [I2, P8]

- Sharing calls return `net_result`; nothing throws across the API.
- Inside the engine, every decode and codec call is guarded; failures become `dropped` or `send_failed` events.
- Existing APIs keep their current behaviour, except the fixes E2–E4 and E7.

## 14. Documentation

- New `Prime_Networking_User_Guide.md`: concepts, shared carriers, registering services, events, peers, start-up, configuration, a basic transport implementation, a basic authenticator implementation, and how to make each more secure.
- Updated `Prime_Notification_User_Guide.md`: carrier options, timestamp-ordered history, late flag, `topic_remove`, taps, `pump`, header fields, timestamper.
- New core guides: `Prime_Value_User_Guide.md` (value, JSON, CBOR, codecs) and `Prime_Services_User_Guide.md` (timestamper, transport, authenticator, hashing).
- README and CHANGELOG updates.

## 15. Requirements traceability

| Requirement | Design |
| --- | --- |
| P1–P10 | §1, §6, §7, §11 |
| 5.1 services | §3, §6 |
| N1, N2, N8 | §5.1 |
| N3 | §5.5 |
| N4 | §5.3 |
| N5 | §5.2 |
| N6, N7 | §5.4 |
| N9 | §5.6 |
| N10 | §5.4 |
| N11 | §5.7, E3 |
| N12 | §3.1 |
| N13 | §5.8 |
| S1, S4, S8 | §4.4 |
| S2 | §4.1 |
| S3 | §8 |
| S5 | §4.2 `limits`, §7.5 |
| S6, S7, S10 | §4.2, §4.3 |
| S9 (Later) | frame layout leaves room: a flag bit and encoding id can add it |
| L1 | §7.1 identity |
| L2 | §5.2 |
| L3 | §6 |
| L4 | §7.5 |
| L5 | §7.5, §5.6 |
| L6 | §5.4 |
| L7 | §7.4 |
| L8 | §9.3 |
| L9 | §7.1, §7.3 |
| L10 | §7.6 |
| L11 | §9.4 |
| L12 | §5.2, §9.3 |
| D1–D11 | §9 |
| A1 | §3.3, §7.3, §7.5 |
| A2 | §3.4, §3.5 |
| A3 | §3.2 `encrypted()` |
| A4 | §14 user guide |
| A5 (May) | `network_config` can take an accept callback; not in phase plan unless asked |
| A6 (May) | application codec, §4.4 |
| F1–F3 | §7.1, §7.7 |
| T1–T4, T7 | §3.2, §6, §7.2 |
| T5 | §10.1 |
| T6 | §10.2 |
| I1 | §7.2 |
| I2 | §6, §13 |
| I3 | §3, §4.1, §7.7 |
| I4 | §7.7 |
| I5 | §3.2 sink, §7 lifetime |
| I6 | §8.1 format version |
| O1–O3 | §7.6, §7.8, §7.7 `log` |
| B1, B2 | §11 |
| B3, B4 | §12 |
| V1–V5 | implementation plan |
